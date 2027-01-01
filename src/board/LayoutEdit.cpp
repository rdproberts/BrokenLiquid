#include "board/LayoutEdit.h"

#include "board/FormEdit.h"
#include "board/LayoutLook.h"
#include "board/Marks.h"
#include "board/Taken.h"
#include "kernel/Fonts.h"

#include <QObject>

#include <algorithm>
#include <cmath>
#include <functional>

namespace bl::board {
namespace {

using Kind = Property::Kind;

constexpr Length kThinnest = 10'000, kWidest = 100 * planar::kPerMm; // what may be typed for a width: 0.01 mm to 100 mm

struct Refused {
    QString why;
};

// One row for one kind of thing: how it is read, and how it is set. Without `set` it is only told.
template <class T> struct Row {
    QString key, label;
    Kind kind;
    std::function<QVariant(const T&)> get; // nothing: this one does not have it
    std::function<void(T&, const QVariant&)> set;
    QList<std::pair<QString, QString>> choices;
};

Length lengthIn(const QVariant& v, Length low, Length high) {
    const Length length = v.toLongLong();
    if (length < low || length > high) {
        throw Refused{QObject::tr("It has to be between %1 and %2 mm.").arg(planar::toMm(low)).arg(planar::toMm(high))};
    }
    return length;
}

// The middle of something drawn; nothing when it is empty.
std::optional<Point> middleOf(const Print& print) {
    if (const auto* text = std::get_if<PrintText>(&print.shape)) return text->at;
    if (const auto* arc = std::get_if<PrintArc>(&print.shape)) return arc->centre;
    planar::Bounds box;
    if (const auto* line = std::get_if<PrintLine>(&print.shape)) box.add(line->from), box.add(line->to);
    if (const auto* area = std::get_if<PrintArea>(&print.shape)) for (const Point p : area->outline) box.add(p);
    return box.empty() ? std::nullopt : std::optional(Point{(box.low.x + box.high.x) / 2, (box.low.y + box.high.y) / 2});
}
template <class F> void eachPoint(Print& print, F&& f) {
    if (auto* text = std::get_if<PrintText>(&print.shape)) f(text->at);
    if (auto* arc = std::get_if<PrintArc>(&print.shape)) f(arc->centre);
    if (auto* line = std::get_if<PrintLine>(&print.shape)) f(line->from), f(line->to);
    if (auto* area = std::get_if<PrintArea>(&print.shape)) for (Point& p : area->outline) f(p);
}
bool hasFont(const PrintText& text) { return !text.font.isEmpty() && text.font != kPen; }

// Only for what is shown: looking for the fonts of the computer takes a moment the first time.
QList<std::pair<QString, QString>> fontChoices(bool none) {
    QList<std::pair<QString, QString>> all{{kPen, QObject::tr("Pen letters")}};
    if (none) all.emplaceFront(QString(), QObject::tr("Not chosen"));
    for (const std::string& family : kernel::fontFamilies()) {
        const QString name = QString::fromStdString(family);
        all.emplaceBack(name, name);
    }
    return all;
}

class Table {
public:
    explicit Table(const Design& design) : m_design(design), m_origin(design.layout.origin) {
        m_nets = netNames(design);
        for (const Layer l : copperLayers(design.layout.stack)) {
            m_copper.emplaceBack(QString::fromStdString(keyOf(l)), titleOf(sceneLayer(l)));
        }
        for (const Layer l : allLayers(design.layout.stack)) {
            m_all.emplaceBack(QString::fromStdString(keyOf(l)), titleOf(sceneLayer(l)));
        }
    }

    std::vector<Row<Track>> rows(const Track*) const {
        auto out = std::vector<Row<Track>>{net<Track>(), layerRow<Track>(m_copper), width<Track>()};
        out.push_back({"length", QObject::tr("Length"), Kind::Length, [](const Track& t) {
                           const auto points = along(t);
                           double sum = 0.0;
                           for (std::size_t i = 1; i < points.size(); ++i) {
                               const Point way = points[i] - points[i - 1];
                               sum += std::hypot(static_cast<double>(way.x), static_cast<double>(way.y));
                           }
                           return QVariant::fromValue<qint64>(std::llround(sum));
                       }, {}, {}});
        place(out, QObject::tr("Starts at"), "from", [](auto& t) -> auto& { return t.from; });
        place(out, QObject::tr("Ends at"), "to", [](auto& t) -> auto& { return t.to; });
        out.push_back(locked<Track>());
        return out;
    }
    std::vector<Row<Via>> rows(const Via*) const {
        std::vector<Row<Via>> out{net<Via>()};
        out.push_back({"size", QObject::tr("Diameter"), Kind::Length, [](const Via& v) { return QVariant::fromValue<qint64>(v.size); },
                       [](Via& v, const QVariant& to) { v.size = lengthIn(to, v.hole + 2, kWidest); }, {}});
        out.push_back({"hole", QObject::tr("Hole"), Kind::Length, [](const Via& v) { return QVariant::fromValue<qint64>(v.hole); },
                       [](Via& v, const QVariant& to) { v.hole = lengthIn(to, kThinnest, v.size - 2); }, {}});
        place(out, QObject::tr("Place"), "at", [](auto& v) -> auto& { return v.at; });
        out.push_back(locked<Via>());
        return out;
    }
    std::vector<Row<Placement>> rows(const Placement*) const {
        std::vector<Row<Placement>> out;
        const auto told = [&](const char* key, const QString& label, QString TakenPart::* text) {
            out.push_back({key, label, Kind::Text, [this, text](const Placement& p) { return QVariant(takenOf(m_design, p).*text); }, {}, {}});
        };
        told("reference", QObject::tr("Reference"), &TakenPart::reference);
        told("value", QObject::tr("Value"), &TakenPart::value);
        told("footprint", QObject::tr("Footprint"), &TakenPart::footprint);
        place(out, QObject::tr("Place"), "at", [](auto& p) -> auto& { return p.place.at; });
        out.push_back({"angle", QObject::tr("Angle"), Kind::Angle, [](const Placement& p) { return QVariant(p.place.angle); },
                       [](Placement& p, const QVariant& to) { p.place.angle = angle(to); }, {}});
        out.push_back({"side", QObject::tr("Side"), Kind::Choice, [](const Placement& p) { return QVariant(p.place.bottom ? "bottom" : "top"); },
                       [](Placement& p, const QVariant& to) { p.place.bottom = to.toString() == QLatin1String("bottom"); },
                       {{"top", QObject::tr("Top")}, {"bottom", QObject::tr("Bottom")}}});
        out.push_back(locked<Placement>());
        return out;
    }
    std::vector<Row<CopperArea>> rows(const CopperArea*) const {
        std::vector<Row<CopperArea>> out{areaNet(), layerRow<CopperArea>(m_copper)};
        const auto length = [&](const char* key, const QString& label, Length CopperArea::* what, Length least, std::function<bool(const CopperArea&)> has = {}) {
            out.push_back({key, label, Kind::Length,
                           [=](const CopperArea& a) { return !has || has(a) ? QVariant::fromValue<qint64>(a.*what) : QVariant(); },
                           [=](CopperArea& a, const QVariant& to) { a.*what = lengthIn(to, least, kWidest); }, {}});
        };
        const auto count = [&](const char* key, const QString& label, int CopperArea::* what, std::function<std::pair<int, int>(const CopperArea&)> range, std::function<bool(const CopperArea&)> has) {
            out.push_back({key, label, Kind::Count, [=](const CopperArea& a) { return !has || has(a) ? QVariant(a.*what) : QVariant(); },
                           [=](CopperArea& a, const QVariant& to) {
                               const auto [least, most] = range(a);
                               if (to.toInt() < least || to.toInt() > most) {
                                   throw Refused{QObject::tr("It has to be between %1 and %2.").arg(least).arg(most)};
                               }
                               a.*what = to.toInt();
                           }, {}});
        };
        const auto hasSpokes = [](const CopperArea& a) { return a.pads == PadJoin::Spokes || a.holes == PadJoin::Spokes || a.vias == PadJoin::Spokes; };
        out.push_back({"fromEdge", QObject::tr("Inside the edge by"), Kind::Length,
                       [](const CopperArea& a) { return a.fromEdge ? QVariant::fromValue<qint64>(*a.fromEdge) : QVariant(); },
                       [](CopperArea& a, const QVariant& to) { a.fromEdge = lengthIn(to, 0, kWidest); }, {}});
        length("distance", QObject::tr("Least distance"), &CopperArea::distance, 0);
        length("narrowest", QObject::tr("Narrowest copper"), &CopperArea::narrowest, kThinnest);
        static const QStringList joins{"spokes", "solid", "none"}; // as PadJoin has them
        for (const auto& [key, label, what] : {std::tuple("pads", QObject::tr("Joins small parts"), &CopperArea::pads), {"holes", QObject::tr("Joins pads with holes"), &CopperArea::holes},
                                               {"vias", QObject::tr("Joins vias"), &CopperArea::vias}}) {
            out.push_back({key, label, Kind::Choice, [what = what](const CopperArea& a) { return QVariant(joins[static_cast<int>(a.*what)]); },
                           [what = what](CopperArea& a, const QVariant& to) { a.*what = static_cast<PadJoin>(std::max<qsizetype>(0, joins.indexOf(to.toString()))); },
                           {{joins[0], QObject::tr("With spokes")}, {joins[1], QObject::tr("All round")}, {joins[2], QObject::tr("Not at all")}}});
        }
        count("spokes", QObject::tr("Spokes"), &CopperArea::spokes, [](const CopperArea& a) { return std::pair(std::max(1, a.fewestSpokes), 16); }, hasSpokes);
        length("spokeWidth", QObject::tr("Width of a spoke"), &CopperArea::spokeWidth, kThinnest, hasSpokes);
        length("spokeGap", QObject::tr("Gap round the pad"), &CopperArea::spokeGap, 0, hasSpokes);
        out.push_back({"spokeAngle", QObject::tr("Angle of first spoke"), Kind::Angle, [=](const CopperArea& a) { return hasSpokes(a) ? QVariant(a.spokeAngle) : QVariant(); },
                       [](CopperArea& a, const QVariant& to) { a.spokeAngle = angle(to); }, {}});
        count("fewestSpokes", QObject::tr("Fewest spokes allowed"), &CopperArea::fewestSpokes, [](const CopperArea& a) { return std::pair(0, a.spokes); }, hasSpokes);
        out.push_back({"islands", QObject::tr("Loose islands"), Kind::Choice,
                       [](const CopperArea& a) { return QVariant(a.smallestIsland == 0 ? "remove" : a.smallestIsland == kEveryIsland ? "keep" : "large"); },
                       [](CopperArea& a, const QVariant& to) { a.smallestIsland = to.toString() == QLatin1String("keep") ? kEveryIsland : to.toString() == QLatin1String("large") ? 3 * planar::kPerMm : 0; },
                       {{"remove", QObject::tr("Take them away")}, {"large", QObject::tr("Keep large ones")}, {"keep", QObject::tr("Keep them")}}});
        length("smallestIsland", QObject::tr("Large from (side)"), &CopperArea::smallestIsland, kThinnest, [](const CopperArea& a) { return a.smallestIsland > kEveryIsland; });
        out.push_back({"order", QObject::tr("Order"), Kind::Count, [](const CopperArea& a) { return QVariant(a.order); },
                       [](CopperArea& a, const QVariant& to) { a.order = to.toInt(); }, {}});
        out.push_back(locked<CopperArea>());
        return out;
    }
    std::vector<Row<Drawing>> rows(const Drawing*) const {
        std::vector<Row<Drawing>> out;
        const auto text = [](auto& d) { return std::get_if<PrintText>(&d.print.shape); };
        out.push_back({"text", QObject::tr("Text"), Kind::Text, [text](const Drawing& d) { const auto* t = text(d); return t ? QVariant(t->text) : QVariant(); },
                       [text](Drawing& d, const QVariant& to) {
                           if (to.toString().trimmed().isEmpty()) {
                               throw Refused{QObject::tr("A text cannot be empty.")};
                           }
                           text(d)->text = to.toString();
                       }, {}});
        out.push_back({"layer", QObject::tr("Layer"), Kind::Choice, [](const Drawing& d) { return QVariant(QString::fromStdString(keyOf(d.print.layer))); },
                       [](Drawing& d, const QVariant& to) {
                           const bool was = d.print.layer.bottom;
                           d.print.layer = layer(to.toString().toStdString()).value_or(d.print.layer);
                           if (const auto middle = middleOf(d.print); was != d.print.layer.bottom && std::holds_alternative<PrintArea>(d.print.shape) && middle) {
                               eachPoint(d.print, [&](Point& p) { p.x = 2 * middle->x - p.x; }); // a logo can be read on either side
                           }
                       }, m_all});
        out.push_back({"font", QObject::tr("Letters"), Kind::Choice, [text](const Drawing& d) { const auto* t = text(d); return t ? QVariant(t->font) : QVariant(); },
                       [text](Drawing& d, const QVariant& to) { text(d)->font = to.toString(); }, {}});
        out.push_back({"height", QObject::tr("Height"), Kind::Length, [text](const Drawing& d) { const auto* t = text(d); return t ? QVariant::fromValue<qint64>(t->height) : QVariant(); },
                       [text](Drawing& d, const QVariant& to) { text(d)->height = lengthIn(to, 100'000, kWidest); }, {}});
        const auto widthOf = [text](auto& d) {
            if (const auto* t = text(d); t && hasFont(*t)) return static_cast<Length*>(nullptr);
            return std::visit([](auto& s) { if constexpr (requires { s.width; }) { return &s.width; } else { return static_cast<Length*>(nullptr); } },
                              const_cast<Drawing&>(d).print.shape);
        };
        out.push_back({"width", QObject::tr("Line width"), Kind::Length, [widthOf](const Drawing& d) { const Length* w = widthOf(d); return w ? QVariant::fromValue<qint64>(*w) : QVariant(); },
                       [widthOf](Drawing& d, const QVariant& to) { *widthOf(d) = lengthIn(to, kThinnest, kWidest); }, {}});
        out.push_back({"angle", QObject::tr("Angle"), Kind::Angle, [text](const Drawing& d) { const auto* t = text(d); return t ? QVariant(t->angle) : QVariant(); },
                       [text](Drawing& d, const QVariant& to) { text(d)->angle = angle(to); }, {}});
        for (const bool x : {true, false}) {
            const Length origin = x ? m_origin.x : m_origin.y;
            out.push_back({x ? "at.x" : "at.y", x ? QObject::tr("Place X") : QObject::tr("Place Y"), Kind::Length,
                           [=](const Drawing& d) { const auto at = middleOf(d.print); return at ? QVariant::fromValue<qint64>((x ? at->x : at->y) - origin) : QVariant(); },
                           [=](Drawing& d, const QVariant& to) {
                               const Point at = *middleOf(d.print);
                               const Length by = coordinate(to, origin) - (x ? at.x : at.y);
                               eachPoint(d.print, [&](Point& p) { (x ? p.x : p.y) += by; });
                           }, {}});
        }
        out.push_back({"freeRing", QObject::tr("Free ring"), Kind::Length, [](const Drawing& d) { return d.freeRing > 0 ? QVariant::fromValue<qint64>(d.freeRing) : QVariant(); },
                       [](Drawing& d, const QVariant& to) { d.freeRing = lengthIn(to, kThinnest, kWidest); }, {}});
        out.push_back({"negative", QObject::tr("Cut out of copper areas"), Kind::Flag,
                       [](const Drawing& d) { return d.print.layer.kind == LayerKind::Copper && d.freeRing == 0 ? QVariant(d.negative) : QVariant(); },
                       [](Drawing& d, const QVariant& to) { d.negative = to.toBool(); }, {}});
        out.push_back(locked<Drawing>());
        return out;
    }
    std::vector<Row<KeepOut>> rows(const KeepOut*) const {
        std::vector<Row<KeepOut>> out;
        out.push_back({"name", QObject::tr("Name"), Kind::Text, [](const KeepOut& k) { return QVariant(k.name); }, [](KeepOut& k, const QVariant& to) { k.name = to.toString().trimmed(); }, {}});
        for (const auto& [key, label, flag] : {std::tuple("tracks", QObject::tr("Keeps out tracks"), &KeepOut::tracks), {"vias", QObject::tr("Keeps out vias"), &KeepOut::vias},
                                               {"areas", QObject::tr("Keeps out copper areas"), &KeepOut::areas}, {"parts", QObject::tr("Keeps out parts"), &KeepOut::parts}}) {
            out.push_back({key, label, Kind::Flag, [flag = flag](const KeepOut& k) { return QVariant(k.*flag); }, [flag = flag](KeepOut& k, const QVariant& to) { k.*flag = to.toBool(); }, {}});
        }
        out.push_back({"side", QObject::tr("Side"), Kind::Choice, [](const KeepOut& k) { return QVariant(sideOf(k)); }, [](KeepOut& k, const QVariant& to) { setSide(k, to.toString()); },
                       {{"both", QObject::tr("Both")}, {"top", QObject::tr("Top")}, {"bottom", QObject::tr("Bottom")}}});
        out.push_back({"height", QObject::tr("Parts allowed up to"), Kind::Length, [](const KeepOut& k) { return QVariant::fromValue<qint64>(k.height); },
                       [](KeepOut& k, const QVariant& to) { k.height = lengthIn(to, 0, planar::kLimit); }, {}});
        out.push_back(locked<KeepOut>());
        return out;
    }

private:
    static double angle(const QVariant& v) {
        const double degrees = v.toDouble();
        if (!std::isfinite(degrees)) {
            throw Refused{QObject::tr("That is no angle.")};
        }
        return turnOf(degrees);
    }
    static Length coordinate(const QVariant& v, Length origin) {
        const Length at = v.toLongLong() + origin;
        if (std::abs(at) > kBoardLimit) {
            throw Refused{QObject::tr("That is too far away: a board is at most %1 mm from the middle of its space.").arg(planar::toMm(kBoardLimit))};
        }
        return at;
    }
    template <class T> Row<T> net() const {
        return {"net", QObject::tr("Net"), Kind::Text, [this](const T& t) { return QVariant(t.net.isNull() ? QObject::tr("None") : m_nets.value(t.net)); }, {}, {}};
    }
    Row<CopperArea> areaNet() const { // the one thing whose net somebody chooses
        Row<CopperArea> row{"net", QObject::tr("Net"), Kind::Choice, [](const CopperArea& a) { return QVariant(a.net.isNull() ? QString() : a.net.toString()); },
                            [](CopperArea& a, const QVariant& to) { a.net = QUuid(to.toString()); }, {{QString(), QObject::tr("None")}}};
        for (const NamedNet& net : netsOnBoard(m_design)) {
            row.choices.emplaceBack(net.id.toString(), net.name);
        }
        return row;
    }
    template <class T> static Row<T> layerRow(const QList<std::pair<QString, QString>>& choices) {
        return {"layer", QObject::tr("Layer"), Kind::Choice, [](const T& t) { return QVariant(QString::fromStdString(keyOf(t.layer))); },
                [](T& t, const QVariant& to) { t.layer = layer(to.toString().toStdString()).value_or(t.layer); }, choices};
    }
    template <class T> static Row<T> width() {
        return {"width", QObject::tr("Width"), Kind::Length, [](const T& t) { return QVariant::fromValue<qint64>(t.width); },
                [](T& t, const QVariant& to) { t.width = lengthIn(to, kThinnest, kWidest); }, {}};
    }
    template <class T> static Row<T> locked() {
        return {"locked", QObject::tr("Locked"), Kind::Flag, [](const T& t) { return QVariant(t.locked); }, [](T& t, const QVariant& to) { t.locked = to.toBool(); }, {}};
    }
    template <class T, class F> void place(std::vector<Row<T>>& rows, const QString& label, const char* key, F at) const {
        for (const bool x : {true, false}) {
            const Length origin = x ? m_origin.x : m_origin.y;
            rows.push_back({QLatin1String(key) + (x ? ".x" : ".y"), label + (x ? " X" : " Y"), Kind::Length,
                            [=](const T& t) { return QVariant::fromValue<qint64>((x ? at(t).x : at(t).y) - origin); },
                            [=](T& t, const QVariant& to) { (x ? at(t).x : at(t).y) = coordinate(to, origin); }, {}});
        }
    }

    const Design& m_design;
    Point m_origin;
    QHash<QUuid, QString> m_nets;
    QList<std::pair<QString, QString>> m_copper, m_all;
};

// Calls f(map) for each kind of thing on the board.
template <class L, class F> void forMaps(L& layout, F&& f) {
    f(layout.tracks), f(layout.vias), f(layout.placements), f(layout.areas), f(layout.drawings), f(layout.keepOuts);
}

} // namespace

QString titleOf(const Design& design, const QSet<QUuid>& ids) {
    int kinds = 0;
    qsizetype all = 0;
    QString title;
    const auto count = [&](const auto& map, const QString& one, const char* many, auto name) {
        qsizetype n = 0;
        const typename std::decay_t<decltype(map)>::Iterator::value_type* last = nullptr;
        for (const QUuid& id : ids) {
            if (const auto* thing = map.find(id)) {
                ++n, last = thing;
            }
        }
        if (n > 0) {
            ++kinds, all += n;
            const QString own = n == 1 ? name(*last) : QString();
            title = n > 1 ? QObject::tr(many).arg(n) : own.isEmpty() ? one : QStringLiteral("%1 %2").arg(one, own);
        }
    };
    const auto none = [](const auto&) { return QString(); };
    const Layout& l = design.layout;
    count(l.tracks, QObject::tr("Track"), QT_TRANSLATE_NOOP("QObject", "%1 tracks"), none);
    count(l.vias, QObject::tr("Via"), QT_TRANSLATE_NOOP("QObject", "%1 vias"), none);
    count(l.placements, QObject::tr("Part"), QT_TRANSLATE_NOOP("QObject", "%1 parts"), [&](const Placement& p) {
        return referenceOf(design, p);
    });
    count(l.areas, QObject::tr("Copper area"), QT_TRANSLATE_NOOP("QObject", "%1 copper areas"), none);
    count(l.drawings, QObject::tr("Text or line"), QT_TRANSLATE_NOOP("QObject", "%1 texts and lines"), none);
    count(l.keepOuts, QObject::tr("Keep-out"), QT_TRANSLATE_NOOP("QObject", "%1 keep-outs"), [](const KeepOut& k) { return k.name; });
    if (const auto& form = design.form; form.shape) {
        QList<BoardHole> holes;
        std::ranges::copy_if(form.shape->holes, std::back_inserter(holes), [&](const BoardHole& h) { return ids.contains(h.id); });
        if (!holes.isEmpty()) {
            ++kinds, all += holes.size();
            title = holes.size() > 1 ? QObject::tr("%1 holes").arg(holes.size()) : QObject::tr("Hole %1").arg(holes[0].name);
        }
        if (ids.contains(form.outline)) {
            ++kinds, ++all;
            title = QObject::tr("Outline of the board");
        }
    }
    return kinds > 1 ? QObject::tr("%1 things").arg(all) : title;
}

QList<Property> propertiesOf(const Design& design, const QSet<QUuid>& ids) {
    const Table table(design);
    std::vector<QList<Property>> kinds;
    forMaps(design.layout, [&](const auto& map) {
        using T = typename std::decay_t<decltype(map)>::Iterator::value_type;
        std::vector<const T*> things;
        for (const QUuid& id : ids) {
            if (const T* thing = map.find(id)) {
                things.push_back(thing);
            }
        }
        if (things.empty()) {
            return;
        }
        const bool stuck = std::ranges::all_of(things, &T::locked);
        QList<Property>& list = kinds.emplace_back();
        for (const Row<T>& row : table.rows(static_cast<const T*>(nullptr))) {
            Property p{row.key, row.label, row.kind, row.get(*things.front()), row.choices, !row.set || (stuck && row.key != QLatin1String("locked"))};
            if (p.key == QLatin1String("font") && p.value.isValid()) p.choices = fontChoices(p.value.toString().isEmpty());
            bool everywhere = p.value.isValid(), same = true;
            for (const T* thing : things) {
                const QVariant value = row.get(*thing);
                everywhere = everywhere && value.isValid();
                same = same && value == p.value;
            }
            if (everywhere) {
                p.value = same ? p.value : QVariant();
                list.append(std::move(p));
            }
        }
    });
    std::ranges::move(formProperties(design, ids), std::back_inserter(kinds));
    if (kinds.empty()) {
        return {};
    }
    QList<Property> out = kinds.front();
    for (std::size_t i = 1; i < kinds.size(); ++i) { // only what all kinds have, and mean the same by
        QList<Property> common;
        for (QList<Property>* list : {&out, &kinds[i]}) { // of things of several kinds the net is only told
            for (Property& p : *list) {
                if (p.key == QLatin1String("net") && p.kind == Kind::Choice) {
                    const auto choice = std::ranges::find(p.choices, p.value.toString(), &std::pair<QString, QString>::first);
                    p = {p.key, p.label, Kind::Text, p.value.isValid() && choice != p.choices.end() ? QVariant(choice->second) : QVariant(), {}, true};
                }
            }
        }
        for (Property& p : out) {
            const auto other = std::ranges::find(kinds[i], p.key, &Property::key);
            if (other != kinds[i].end() && other->kind == p.kind && other->choices == p.choices) {
                p.value = other->value == p.value ? p.value : QVariant();
                p.fixed = p.fixed && other->fixed;
                common.append(std::move(p));
            }
        }
        out = std::move(common);
    }
    return out;
}

bool setProperty(Design& design, const QSet<QUuid>& ids, const QString& key, const QVariant& value, QString* why) {
    const Design before = design; // shares everything; the table reads it while the layout changes
    const Table table(before);
    bool any = false;
    try {
        forMaps(design.layout, [&](auto& map) {
            using T = typename std::decay_t<decltype(map)>::Iterator::value_type;
            const auto rows = table.rows(static_cast<const T*>(nullptr));
            const auto row = std::ranges::find(rows, key, &Row<T>::key);
            if (row == rows.end() || !row->set) {
                return;
            }
            for (const QUuid& id : ids) {
                const T* thing = map.find(id);
                if (!thing || (thing->locked && key != QLatin1String("locked")) || !row->get(*thing).isValid() || row->get(*thing) == value) {
                    continue;
                }
                map.edit(id, [&](T& t) { row->set(t, value); });
                if constexpr (std::is_same_v<T, Drawing>) {
                    const Drawing& item = *map.find(id);
                    if ((item.freeRing || item.negative) && item.print.layer.kind != LayerKind::Copper) {
                        throw Refused{QObject::tr("Alignment marks, and what is cut out of copper, stay on a copper layer.")};
                    }
                    if (const auto* t = std::get_if<PrintText>(&item.print.shape); t && !t->font.isEmpty()) {
                        if (t->height < t->width && !hasFont(*t)) {
                            throw Refused{QObject::tr("The lines cannot be thicker than the letters are high.")};
                        }
                        if (t->text.size() > 4096) {
                            throw Refused{QObject::tr("That text is too long.")};
                        }
                        try {
                            textInk(std::get<PrintText>(filledIn(design, item.print).shape), item.print.layer.bottom);
                        } catch (const std::invalid_argument& e) {
                            throw Refused{QString::fromUtf8(e.what())};
                        }
                    }
                }
                if constexpr (std::is_same_v<T, Track>) {
                    if (!isOnBoard(*map.find(id))) {
                        throw Refused{QObject::tr("The track would leave the board's space.")};
                    }
                }
                any = true;
            }
        });
    } catch (const Refused& refused) {
        design = before;
        if (why) {
            *why = refused.why;
        }
        return false;
    }
    return any;
}

QSet<QUuid> netsOf(const Layout& layout, const QSet<QUuid>& ids) {
    QSet<QUuid> nets;
    for (const QUuid& id : ids) {
        const Track* t = layout.tracks.find(id);
        const Via* v = layout.vias.find(id);
        const CopperArea* a = layout.areas.find(id);
        nets.insert(t ? t->net : v ? v->net : a ? a->net : QUuid());
    }
    nets.remove(QUuid());
    return nets;
}

} // namespace bl::board
