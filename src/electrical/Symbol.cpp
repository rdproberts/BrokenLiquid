#include "electrical/Symbol.h"

#include "electrical/Json.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>

#include <algorithm>
#include <array>
#include <numbers>

namespace bl::electrical {
namespace {

using drawing::Box2;
using drawing::Curve2;
using drawing::Item;
using Text = drawing::Label;
using drawing::Layer;
using drawing::P2;
using drawing::TextAlign;
using std::numbers::pi;

constexpr double kGap = 0.35;     // from a line to the text beside it
constexpr double kBubble = 0.635; // radius of the circle that says "inverted"
constexpr double kWedge = 1.0;    // half the height of a clock's

P2 toMm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

// A pose for what is drawn in millimetres.
struct Placer {
    Pose pose;
    P2 at;

    explicit Placer(const Pose& p) : pose(p), at(toMm(p.at)) { pose.turns &= 3; }
    P2 turned(P2 p) const {
        if (pose.mirrored) {
            p.x = -p.x;
        }
        switch (pose.turns) {
        case 1: return {-p.y, p.x};
        case 2: return {-p.x, -p.y};
        case 3: return {p.y, -p.x};
        default: return p;
        }
    }
    P2 operator()(P2 p) const { return at + turned(p); }
    Curve2 operator()(const Curve2& c) const {
        switch (c.type) {
        case Curve2::Type::Line: return Curve2::line((*this)(c.a), (*this)(c.b));
        case Curve2::Type::Polyline: return Curve2::polyline((*this)(c.points));
        case Curve2::Type::Arc: break;
        }
        if (c.isCircle()) {
            return Curve2::circle((*this)(c.center), c.radius);
        }
        const double start = pose.mirrored ? pi - c.start - c.sweep : c.start;
        return Curve2::arc((*this)(c.center), c.radius, start + 0.5 * pi * pose.turns, c.sweep);
    }
    std::vector<P2> operator()(std::vector<P2> points) const {
        for (P2& p : points) {
            p = (*this)(p);
        }
        return points;
    }
};

TextAlign other(TextAlign a) {
    return a == TextAlign::Left ? TextAlign::Right : a == TextAlign::Right ? TextAlign::Left : a;
}

// The same place on the page for a text that is read from the left or from the right-hand side: its middle line goes
// along with the symbol, its letters stay upright.
Text upright(const Text& l, const Placer& place) {
    const P2 along{std::cos(l.angle), std::sin(l.angle)}, up = sketch::perpendicular(along);
    const P2 middle = place(l.at + up * (0.5 * l.height)), way = place.turned(along);
    const bool level = std::abs(way.x) > std::abs(way.y);
    Text out = l;
    out.angle = level ? 0.0 : 0.5 * pi;
    if ((level ? way.x : way.y) < 0.0) {
        out.align = other(l.align);
    }
    out.at = middle - (level ? P2{0, 1} : P2{-1, 0}) * (0.5 * l.height);
    return out;
}

P2 inward(Side side) {
    switch (side) {
    case Side::Left: return {1, 0};
    case Side::Right: return {-1, 0};
    case Side::Top: return {0, -1};
    case Side::Bottom: break;
    }
    return {0, 1};
}

bool hasBubble(PinShape s) { return s == PinShape::Inverted || s == PinShape::InvertedClock; }
bool hasWedge(PinShape s) { return s == PinShape::Clock || s == PinShape::InvertedClock; }

// Text beside a level or upright line, or going on from its end.
Text beside(P2 at, bool level, const QString& text, TextAlign align) {
    return {at, text, kPinText, level ? 0.0 : 0.5 * pi, align};
}

// Letters only have something below the line when they are of this kind.
Box2 inkOf(const Text& l) {
    static const QString below = QStringLiteral("gjpqyQ,;()[]{}|/_");
    Box2 box = l.box();
    if (std::ranges::none_of(l.text, [](QChar c) { return below.contains(c); })) {
        const double hang = 0.28 * l.height;
        (std::abs(l.angle) < 1e-9 ? box.y0 : box.x1) += std::abs(l.angle) < 1e-9 ? hang : -hang;
    }
    return box;
}

bool crosses(P2 a, P2 b, const Box2& box) { // clipped to the box, side by side
    const P2 d = b - a;
    double t0 = 0.0, t1 = 1.0;
    const auto clip = [&](double from, double by, double low, double high) {
        if (by == 0.0) {
            return from > low && from < high;
        }
        const double one = (low - from) / by, two = (high - from) / by;
        t0 = std::max(t0, std::min(one, two)), t1 = std::min(t1, std::max(one, two));
        return t0 < t1;
    };
    return clip(a.x, d.x, box.x0, box.x1) && clip(a.y, d.y, box.y0, box.y1);
}

bool inside(const std::vector<P2>& ring, P2 p) {
    bool in = false;
    for (std::size_t i = 0, k = ring.size() - 1; i < ring.size(); k = i++) {
        if ((ring[i].y > p.y) != (ring[k].y > p.y) &&
            p.x < ring[i].x + (ring[k].x - ring[i].x) * (p.y - ring[i].y) / (ring[k].y - ring[i].y)) {
            in = !in;
        }
    }
    return in;
}

double distanceTo(const SymbolShape& s, P2 p) {
    if (const auto* c = std::get_if<Curve2>(&s.shape)) {
        return drawing::distanceTo(*c, p);
    }
    double best = 1e9;
    if (const auto* ring = std::get_if<std::vector<P2>>(&s.shape)) {
        for (std::size_t i = 0; i < ring->size(); ++i) {
            best = std::min(best, drawing::segmentDistance(p, (*ring)[i], (*ring)[(i + 1) % ring->size()]));
        }
        if (inside(*ring, p)) {
            best = 0.0;
        }
    }
    return best;
}

// What a text must not touch.
struct Obstacles {
    std::vector<std::pair<P2, P2>> lines;
    std::vector<Box2> texts;
    std::vector<std::vector<P2>> fills;

    explicit Obstacles(const std::vector<Item>& items) {
        for (const Item& item : items) {
            if (const auto* l = std::get_if<Text>(&item.shape)) {
                texts.push_back(inkOf(*l));
                continue;
            }
            const auto* ring = std::get_if<std::vector<P2>>(&item.shape);
            auto points = ring ? *ring : std::get<Curve2>(item.shape).tessellate(0.02);
            if (ring) {
                fills.push_back(points);
                points.push_back(points.front());
            }
            for (std::size_t i = 1; i < points.size(); ++i) {
                lines.push_back({points[i - 1], points[i]});
            }
        }
    }
    bool hasLineIn(const Box2& box) const {
        return std::ranges::any_of(lines, [&](const auto& l) { return crosses(l.first, l.second, box); }) ||
               std::ranges::any_of(fills, [&](const auto& ring) { return inside(ring, box.middle()); });
    }
    bool isFree(const Box2& box) const {
        return !hasLineIn(box) && std::ranges::none_of(texts, [&](const Box2& t) { return t.overlaps(box); });
    }
};

Box2 boxOf(const std::vector<SymbolShape>& shapes) {
    Box2 box;
    for (const SymbolShape& s : shapes) {
        if (const auto* c = std::get_if<Curve2>(&s.shape)) {
            box.add(c->box());
        } else if (const auto* ring = std::get_if<std::vector<P2>>(&s.shape)) {
            for (const P2 p : *ring) {
                box.add(p);
            }
        }
    }
    return box;
}

// The part's texts stay level, one above the other in their order, whatever the symbol does. Where they are drawn is
// where the file says as long as nothing is in the way there. Otherwise they go to the side of the body where they find
// a free place nearest to its middle.
void arrange(std::vector<Text>& fields, const SymbolUnit& unit, const Box2& body, const Placer& place, const std::vector<Item>& drawn) {
    if (fields.empty() || (place.pose.turns == 0 && !place.pose.mirrored)) {
        return;
    }
    Obstacles obstacles(drawn);
    for (const Pin& pin : unit.pins) { // wires go on from there
        const P2 tip = place(toMm(pin.at));
        obstacles.lines.push_back({tip, tip - place.turned(inward(pin.side)) * 2.54});
    }
    const auto areFree = [&](const std::vector<Text>& all) {
        return std::ranges::all_of(all, [&](const Text& l) { return obstacles.isFree(inkOf(l)); });
    };
    if (place.pose.turns % 2 == 0 && areFree(fields)) {
        return;
    }
    const P2 one = place({body.x0, body.y0}), two = place({body.x1, body.y1});
    const Box2 core{std::min(one.x, two.x), std::min(one.y, two.y), std::max(one.x, two.x), std::max(one.y, two.y)};
    double high = 0.0;
    for (const Text& l : fields) {
        high += 1.3 * l.height;
    }
    const auto at = [&](int side, double along) { // right, left, above, below
        std::vector<Text> all = fields;
        double top = side == 2 ? core.y1 + 2 * kGap + high : side == 3 ? core.y0 - 2 * kGap : core.middle().y + 0.5 * high + along;
        for (Text& l : all) {
            top -= 1.3 * l.height;
            l.at = {side == 0 ? core.x1 + 3 * kGap : side == 1 ? core.x0 - 3 * kGap : core.middle().x + along, top + 0.15 * l.height};
            l.align = side == 0 ? TextAlign::Left : side == 1 ? TextAlign::Right : along == 0.0 ? TextAlign::Centre : along > 0.0 ? TextAlign::Left : TextAlign::Right;
        }
        return all;
    };
    const double step = 0.635, most = 0.5 * std::max(core.width(), core.height()) + 5.08;
    for (double along = 0.0; along <= most; along += step) {
        for (int side = 0; side < 4; ++side) {
            for (const double way : {along, -along}) {
                if (auto all = at(side, way); areFree(all)) {
                    fields = std::move(all);
                    return;
                }
            }
        }
    }
    fields = at(0, 0.0);
}

} // namespace

const std::vector<SymbolShape>& SymbolUnit::drawing(SymbolStyle style) const {
    return (style == SymbolStyle::Iec ? iec.empty() : !ansi.empty()) ? ansi : iec;
}

QString unitLetters(int unit) {
    QString out;
    for (; unit > 0; unit = (unit - 1) / 26) {
        out.prepend(QChar(u'A' + (unit - 1) % 26));
    }
    return out;
}

Box2 boxOf(const SymbolUnit& unit, SymbolStyle style) {
    Box2 box = boxOf(unit.drawing(style));
    for (const Pin& pin : unit.pins) {
        const P2 at = toMm(pin.at);
        box.add(at);
        box.add(at + inward(pin.side) * planar::toMm(pin.length));
    }
    return box;
}

QUuid textId(const QUuid& symbol, const QString& field) { return QUuid::createUuidV5(symbol, field); }

MovedText movedText(const SymbolUnit& unit, SymbolStyle style, const Pose& pose, const QString& field, const Text& now) {
    const Placer place(pose);
    const Box2 own = boxOf(unit.drawing(style)), text = now.box();
    Box2 body;
    body.add(place({own.x0, own.y0}));
    body.add(place({own.x1, own.y1}));
    P2 at{text.middle().x, now.at.y + 0.5 * now.height};
    Point way{0, at.y < body.middle().y ? -1 : 1};
    if (constexpr double little = 1e-6; text.x0 >= body.x1 - little) {
        at.x = text.x0, way = {1, 0};
    } else if (text.x1 <= body.x0 + little) {
        at.x = text.x1, way = {-1, 0};
    }
    way = Pose{{}, pose.turns, pose.mirrored}.back(way);
    return {field, pose.back({planar::fromMm(at.x), planar::fromMm(at.y)}),
            way.x > 0 ? Side::Right : way.x < 0 ? Side::Left : way.y > 0 ? Side::Top : Side::Bottom};
}

std::vector<Item> itemsOf(const Symbol& symbol, int number, SymbolStyle style, const Pose& pose,
                          const QHash<QString, QString>& texts, const QUuid& owner, const QList<MovedText>* moved) {
    std::vector<Item> out;
    if (number < 1 || number > symbol.units.size()) {
        return out;
    }
    const SymbolUnit& unit = symbol.units[number - 1];
    const Placer place(pose);
    const auto put = [&](auto shape, bool dashed = false) {
        out.push_back({dashed ? Layer::Hidden : Layer::Symbol, owner, -1, std::move(shape)});
    };
    const auto& drawing = unit.drawing(style);
    for (const SymbolShape& s : drawing) {
        if (const auto* l = std::get_if<Text>(&s.shape)) {
            put(upright(*l, place));
        } else if (const auto* c = std::get_if<Curve2>(&s.shape)) {
            put(place(*c), s.dashed);
        } else {
            put(place(std::get<std::vector<P2>>(s.shape)));
        }
    }
    for (const Pin& pin : unit.pins) {
        const P2 way = place.turned(inward(pin.side)), tip = place(toMm(pin.at)), body = tip + way * planar::toMm(pin.length);
        const P2 end = hasBubble(pin.shape) ? body - way * (2 * kBubble) : body;
        if (pin.length > 0) {
            put(Curve2::line(tip, end));
        }
        if (hasBubble(pin.shape)) {
            put(Curve2::circle(body - way * kBubble, kBubble));
        }
        const P2 across = sketch::perpendicular(way);
        if (hasWedge(pin.shape)) {
            put(Curve2::polyline({body + across * kWedge, body + way * (2 * kWedge), body - across * kWedge}));
        }
        const bool level = way.x != 0.0;
        const P2 up = level ? P2{0, 1} : P2{-1, 0};
        if (unit.pinNumbers && !pin.number.isEmpty()) {
            put(beside((tip + end) * 0.5 + up * kGap, level, pin.number, TextAlign::Centre));
        }
        if (unit.pinNames && !pin.name.isEmpty()) {
            const double in = (hasWedge(pin.shape) ? 2 * kWedge : 0.0) + 0.6;
            put(beside(body + way * in - up * (0.5 * kPinText), level, pin.name, way.x + way.y > 0.0 ? TextAlign::Left : TextAlign::Right));
        }
    }
    std::vector<Text> fields; // where they are when nothing is turned
    std::vector<QUuid> ids;
    const auto idOf = [&](const QString& field) { return moved ? textId(owner, field) : owner; };
    for (const SymbolField& field : unit.fields) {
        QString text = texts.value(field.name);
        if (field.name == QLatin1String("reference") && !text.isEmpty() && symbol.units.size() > 1) {
            text += unitLetters(number);
        }
        if (text.isEmpty()) {
            continue;
        }
        const MovedText* elsewhere = nullptr;
        if (moved) {
            const auto it = std::ranges::find(*moved, field.name, &MovedText::field);
            elsewhere = it == moved->end() ? nullptr : &*it;
        }
        if (elsewhere) {
            const P2 at = place(toMm(elsewhere->at)), way = place.turned(inward(elsewhere->side)); // towards the symbol
            const TextAlign align = way.x < -0.5 ? TextAlign::Left : way.x > 0.5 ? TextAlign::Right : TextAlign::Centre;
            out.push_back({Layer::Symbol, idOf(field.name), -1, Text{{at.x, at.y - 0.5 * field.height}, text, field.height, 0.0, align}});
        } else {
            fields.push_back({place.at + field.at, text, field.height, 0.0, field.align});
            ids.push_back(idOf(field.name));
        }
    }
    arrange(fields, unit, boxOf(drawing), place, out);
    for (std::size_t i = 0; i < fields.size(); ++i) {
        out.push_back({Layer::Symbol, ids[i], -1, std::move(fields[i])});
    }
    return out;
}

// --- checks --------------------------------------------------------------------------------------------

QStringList clashesOf(const std::vector<Item>& items) {
    const Obstacles all(items);
    QStringList out, texts;
    for (const Item& item : items) {
        if (const auto* l = std::get_if<Text>(&item.shape)) {
            texts << l->text; // in the order of all.texts
        }
    }
    for (std::size_t i = 0; i < all.texts.size(); ++i) {
        for (std::size_t k = 0; k < i; ++k) {
            if (all.texts[k].overlaps(all.texts[i])) {
                out << QObject::tr("The texts \"%1\" and \"%2\" touch").arg(texts[k], texts[i]);
            }
        }
        if (all.hasLineIn(all.texts[i])) {
            out << QObject::tr("The text \"%1\" is across a line").arg(texts[i]);
        }
    }
    return out;
}

QStringList faultsOf(const Symbol& symbol) {
    QStringList out;
    if (symbol.name.isEmpty()) {
        out << QObject::tr("The symbol has no name");
    }
    if (symbol.units.isEmpty()) {
        out << QObject::tr("The symbol has no drawing");
    }
    if (symbol.supply && !symbol.units.isEmpty()) {
        const SymbolUnit& unit = symbol.units.front();
        if (symbol.units.size() > 1 || unit.pins.size() != 1) {
            out << QObject::tr("A supply symbol has one unit with one pin");
        } else if (unit.pins.front().at != Point{}) {
            out << QObject::tr("The pin of a supply symbol belongs at the origin, where its wire ends");
        }
        if (std::ranges::none_of(unit.fields, [](const SymbolField& field) { return field.name == QLatin1String("value"); })) {
            out << QObject::tr("The supply symbol does not show its name: it has no field \"value\"");
        }
    }
    QStringList numbers;
    for (int u = 1; u <= symbol.units.size(); ++u) {
        const SymbolUnit& unit = symbol.units[u - 1];
        const auto say = [&](const QString& what) {
            const QString line = symbol.units.size() > 1 ? QObject::tr("Unit %1: %2").arg(unitLetters(u), what) : what;
            if (!out.contains(line)) { // both styles often have the same
                out << line;
            }
        };
        if (unit.iec.empty() && unit.ansi.empty()) {
            say(QObject::tr("Nothing is drawn"));
        }
        for (qsizetype i = 0; i < unit.pins.size(); ++i) {
            const Pin& pin = unit.pins[i];
            if (pin.number.isEmpty()) {
                say(QObject::tr("A pin has no number"));
            } else if (numbers.contains(pin.number)) {
                say(QObject::tr("The number %1 is on two pins").arg(pin.number));
            }
            numbers << pin.number;
            if (pin.at.x % kGrid || pin.at.y % kGrid) {
                say(QObject::tr("Pin %1 is not on the grid of 2.54 mm").arg(pin.number));
            }
            for (qsizetype k = 0; k < i; ++k) {
                if (unit.pins[k].at == pin.at) {
                    say(QObject::tr("The pins %1 and %2 are at the same place").arg(unit.pins[k].number, pin.number));
                }
            }
        }
        for (const SymbolStyle style : {SymbolStyle::Iec, SymbolStyle::Ansi}) {
            const auto& drawing = unit.drawing(style);
            const Box2 box = boxOf(drawing);
            for (const Pin& pin : unit.pins) {
                const P2 tip = toMm(pin.at), way = inward(pin.side), body = tip + way * planar::toMm(pin.length);
                double gap = 1e9;
                for (const SymbolShape& s : drawing) {
                    gap = std::min(gap, distanceTo(s, body));
                }
                if (gap > 0.02) {
                    say(QObject::tr("Pin %1 does not reach the drawing").arg(pin.number));
                }
                const double past = way.x > 0 ? tip.x - box.x0 : way.x < 0 ? box.x1 - tip.x : way.y > 0 ? tip.y - box.y0 : box.y1 - tip.y;
                if (!box.isEmpty() && past > 1e-6) {
                    say(QObject::tr("The drawing goes past the end of pin %1, where the wires are").arg(pin.number));
                }
            }
            const QHash<QString, QString> sample{{"reference", symbol.prefix + "10"}, {"value", symbol.supply ? "+3V3" : "4k7"}};
            for (const QString& clash : clashesOf(itemsOf(symbol, u, style, {}, sample))) {
                say(clash);
            }
        }
    }
    return out;
}

// --- files ---------------------------------------------------------------------------------------------

namespace {
using namespace files;

constexpr std::array<const char*, 4> kSides{"left", "right", "top", "bottom"};
constexpr std::array<const char*, 4> kShapes{"line", "inverted", "clock", "inverted-clock"};
constexpr std::array<const char*, 3> kAligns{"left", "centre", "right"};

template <class E, std::size_t N> E wordFrom(const json& j, const char* key, const std::array<const char*, N>& words, E otherwise) {
    const auto word = value<std::string>(j, key, words[static_cast<std::size_t>(otherwise)]);
    const auto it = std::ranges::find(words, word);
    if (it == words.end()) {
        refuse("\"" + word + "\" is no " + key);
    }
    return static_cast<E>(it - words.begin());
}

double tidy(double v) { return std::round(v * 1e9) / 1e9 + 0.0; }
json pair(P2 p) { return json::array({tidy(p.x), tidy(p.y)}); }
double number(const json& j, const char* key, double otherwise, double most) {
    const double v = value(j, key, otherwise);
    if (!(std::abs(v) <= most)) {
        refuse(std::string("\"") + key + "\" is too large");
    }
    return v;
}
P2 placeFrom(const json& j) {
    const double most = planar::toMm(kSymbolLimit);
    if (!j.is_array() || j.size() != 2 || !j[0].is_number() || !j[1].is_number() || !(std::abs(j[0].get<double>()) <= most) ||
        !(std::abs(j[1].get<double>()) <= most)) {
        refuse("a place is not two numbers, or too far away");
    }
    return {j[0].get<double>(), j[1].get<double>()};
}
std::vector<P2> placesFrom(const json& j, std::size_t least) {
    std::vector<P2> out;
    if (j.is_array()) {
        for (const json& p : j) {
            out.push_back(placeFrom(p));
        }
    }
    if (out.size() < least) {
        refuse("a line has too few points");
    }
    return out;
}
double heightFrom(const json& j, double otherwise) {
    const double height = number(j, "height", otherwise, 50.0);
    if (height < 0.5) {
        refuse("a text is lower than half a millimetre");
    }
    return height;
}

json shapeJson(const SymbolShape& s) {
    json o;
    const auto places = [](const std::vector<P2>& points) {
        auto list = json::array();
        for (const P2 p : points) {
            list.push_back(pair(p));
        }
        return list;
    };
    if (const auto* l = std::get_if<Text>(&s.shape)) {
        o = {{"text", text(l->text)}, {"at", pair(l->at)}, {"height", tidy(l->height)}};
        if (l->align != TextAlign::Centre) {
            o["align"] = kAligns[static_cast<std::size_t>(l->align)];
        }
    } else if (const auto* ring = std::get_if<std::vector<P2>>(&s.shape)) {
        o["fill"] = places(*ring);
    } else {
        const auto& c = std::get<Curve2>(s.shape);
        if (c.type == Curve2::Type::Arc) {
            o[c.isCircle() ? "circle" : "arc"] = pair(c.center);
            o["radius"] = tidy(c.radius);
            if (!c.isCircle()) {
                o["from"] = tidy(c.start * 180 / pi);
                o["sweep"] = tidy(c.sweep * 180 / pi);
            }
        } else {
            o["line"] = places(c.type == Curve2::Type::Line ? std::vector<P2>{c.a, c.b} : c.points);
        }
    }
    if (s.dashed) {
        o["dashed"] = true;
    }
    return o;
}
SymbolShape shapeFrom(const json& o) {
    SymbolShape s;
    s.dashed = value(o, "dashed", false);
    if (o.contains("line")) {
        auto points = placesFrom(o.at("line"), 2);
        s.shape = points.size() == 2 ? Curve2::line(points[0], points[1]) : Curve2::polyline(std::move(points));
    } else if (o.contains("fill")) {
        s.shape = placesFrom(o.at("fill"), 3);
    } else if (o.contains("circle") || o.contains("arc")) {
        const bool whole = o.contains("circle");
        const double radius = number(o, "radius", 0.0, planar::toMm(kSymbolLimit)), sweep = number(o, "sweep", 360.0, 360.0);
        if (radius <= 0.0 || sweep <= 0.0) {
            refuse("an arc has no size");
        }
        const P2 centre = placeFrom(o.at(whole ? "circle" : "arc"));
        s.shape = whole ? Curve2::circle(centre, radius)
                        : Curve2::arc(centre, radius, number(o, "from", 0.0, 360.0) * pi / 180, sweep * pi / 180);
    } else if (o.contains("text")) {
        s.shape = Text{placeFrom(need(o, "at")), string(o, "text"), heightFrom(o, 1.8), 0.0, wordFrom(o, "align", kAligns, TextAlign::Centre)};
    } else {
        refuse("something is drawn that is no line, arc, circle, fill or text");
    }
    return s;
}

} // namespace

json toJson(const Symbol& symbol) {
    json j{{"schema", kSymbolSchema}, {"name", text(symbol.name)}, {"title", text(symbol.title)}, {"prefix", text(symbol.prefix)}};
    if (symbol.supply) {
        j["supply"] = true;
    }
    for (const QString& word : symbol.words) {
        j["words"].push_back(text(word));
    }
    auto& units = j["units"] = json::array();
    for (const SymbolUnit& unit : symbol.units) {
        json& o = units.emplace_back(json::object());
        if (!unit.name.isEmpty()) {
            o["name"] = text(unit.name);
        }
        if (!unit.pinNumbers) {
            o["pinNumbers"] = false;
        }
        if (!unit.pinNames) {
            o["pinNames"] = false;
        }
        for (const Pin& pin : unit.pins) {
            json& p = o["pins"].emplace_back(json{{"number", text(pin.number)}, {"kind", keyOf(pin.kind)}, {"at", mm(pin.at)},
                                                 {"side", kSides[static_cast<std::size_t>(pin.side)]}, {"length", mm(pin.length)}});
            if (!pin.name.isEmpty()) {
                p["name"] = text(pin.name);
            }
            if (pin.shape != PinShape::Line) {
                p["shape"] = kShapes[static_cast<std::size_t>(pin.shape)];
            }
        }
        for (const auto& [key, shapes] : {std::pair("iec", &unit.iec), std::pair("ansi", &unit.ansi)}) {
            for (const SymbolShape& s : *shapes) {
                o[key].push_back(shapeJson(s));
            }
        }
        for (const SymbolField& f : unit.fields) {
            o["fields"].push_back({{"name", text(f.name)}, {"at", pair(f.at)}, {"height", tidy(f.height)},
                                   {"align", kAligns[static_cast<std::size_t>(f.align)]}});
        }
    }
    return j;
}

Symbol symbolFrom(const json& j) {
    if (const int schema = value(j, "schema", 0); schema != kSymbolSchema) {
        refuse(schema > kSymbolSchema ? "it was made by a newer BrokenLiquid" : "it is no symbol: its \"schema\" cannot be read");
    }
    Symbol symbol;
    symbol.name = string(j, "name");
    symbol.title = string(j, "title");
    symbol.prefix = string(j, "prefix");
    symbol.supply = value(j, "supply", false);
    each(j, "words", [&](const json& w) {
        if (!w.is_string()) {
            refuse("\"words\" are not words");
        }
        symbol.words << QString::fromStdString(w.get<std::string>());
    });
    each(j, "units", [&](const json& o) {
        SymbolUnit unit;
        unit.name = string(o, "name");
        unit.pinNumbers = value(o, "pinNumbers", true);
        unit.pinNames = value(o, "pinNames", true);
        each(o, "pins", [&](const json& p) {
            const auto word = value<std::string>(p, "kind", std::string(keyOf(PinKind::Unspecified)));
            const auto kind = pinKind(word);
            if (!kind) {
                refuse("\"" + word + "\" is no kind of pin");
            }
            Pin pin{string(p, "number"), string(p, "name"), *kind, point(need(p, "at"), kSymbolLimit)};
            pin.side = wordFrom(p, "side", kSides, Side::Left);
            pin.length = p.contains("length") ? length(p.at("length"), kSymbolLimit) : 0;
            pin.shape = wordFrom(p, "shape", kShapes, PinShape::Line);
            if (pin.length < 0) {
                refuse("a pin is shorter than nothing");
            }
            unit.pins.append(std::move(pin));
        });
        each(o, "iec", [&](const json& s) { unit.iec.push_back(shapeFrom(s)); });
        each(o, "ansi", [&](const json& s) { unit.ansi.push_back(shapeFrom(s)); });
        each(o, "fields", [&](const json& f) {
            unit.fields.append({string(f, "name"), placeFrom(need(f, "at")), wordFrom(f, "align", kAligns, TextAlign::Centre), heightFrom(f, 1.8)});
        });
        symbol.units.append(std::move(unit));
    });
    if (symbol.name.isEmpty() || symbol.units.isEmpty()) {
        refuse(symbol.name.isEmpty() ? "it has no \"name\"" : "it has no \"units\"");
    }
    return symbol;
}

QByteArray fileOf(const Symbol& symbol) {
    // As people would write it: what belongs together on one line.
    const json j = toJson(symbol);
    std::string out = "{\n";
    const auto line = [&](int depth, const std::string& s) { out += std::string(2 * depth, ' ') + s; };
    for (const char* key : {"schema", "name", "title", "prefix", "supply", "words"}) {
        if (j.contains(key)) {
            line(1, json(key).dump() + ": " + j[key].dump() + ",\n");
        }
    }
    line(1, "\"units\": [\n");
    for (std::size_t u = 0; u < j["units"].size(); ++u) {
        const json& unit = j["units"][u];
        line(2, "{\n");
        std::size_t left = unit.size();
        for (const char* key : {"name", "pinNumbers", "pinNames", "pins", "iec", "ansi", "fields"}) {
            if (!unit.contains(key)) {
                continue;
            }
            const json& own = unit[key];
            const char* comma = --left ? ",\n" : "\n";
            if (!own.is_array()) {
                line(3, json(key).dump() + ": " + own.dump() + comma);
                continue;
            }
            line(3, json(key).dump() + ": [\n");
            for (std::size_t i = 0; i < own.size(); ++i) {
                line(4, own[i].dump() + (i + 1 < own.size() ? ",\n" : "\n"));
            }
            line(3, std::string("]") + comma);
        }
        line(2, u + 1 < j["units"].size() ? "},\n" : "}\n");
    }
    line(1, "]\n}\n");
    return QByteArray::fromStdString(out);
}

Symbol loadSymbol(const QString& path) {
    const std::string name = text(QFileInfo(path).fileName());
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        refuse(name + ": " + text(file.errorString()));
    }
    try {
        return symbolFrom(json::parse(file.readAll().toStdString()));
    } catch (const json::exception&) {
        refuse(name + ": it is not JSON");
    } catch (const std::runtime_error& e) {
        refuse(name + ": " + e.what());
    }
}

// --- sets ----------------------------------------------------------------------------------------------

void SymbolSet::add(Symbol symbol) {
    const QString name = symbol.name;
    m_symbols[name] = std::make_shared<const Symbol>(std::move(symbol));
}

const Symbol* SymbolSet::find(const QString& name) const {
    const auto it = m_symbols.find(name);
    return it == m_symbols.end() ? nullptr : it->second.get();
}

QStringList SymbolSet::names() const {
    QStringList out;
    for (const auto& [name, symbol] : m_symbols) {
        out << name;
    }
    return out;
}

std::span<const Pin> SymbolSet::pins(const QString& name, int unit) const {
    const Symbol* symbol = find(name);
    if (!symbol || unit < 1 || unit > symbol->units.size()) {
        return {};
    }
    return symbol->units[unit - 1].pins;
}

const SymbolSet& standardSymbols() {
    static const SymbolSet all = [] {
        SymbolSet set;
        const QDir folder(QStringLiteral(":/electrical/symbols"));
        for (const QString& file : folder.entryList({QStringLiteral("*.json")}, QDir::Files)) {
            set.add(loadSymbol(folder.filePath(file)));
        }
        return set;
    }();
    return all;
}

} // namespace bl::electrical
