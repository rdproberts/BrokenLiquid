#include "board/Footprint.h"
#include "board/Marks.h"
#include "board/PadFace.h"

#include "electrical/Json.h"

#include <QHash>
#include <QObject>
#include <QSet>

#include <algorithm>
#include <array>
#include <cmath>

namespace bl::board {
namespace {

using namespace electrical::files;
using planar::Area;
using planar::Bounds;
using planar::Ring;
using planar::turned;

constexpr Length kSideLimit = 500 * planar::kPerMm; // of anything in a footprint, from its middle

Area placed(const Area& area, Point at, double angle) {
    std::vector<Ring> rings = area.rings();
    for (Ring& ring : rings) {
        for (Point& p : ring) {
            p = turned(p, angle) + at;
        }
    }
    return Area::clean(rings);
}

Area areaOf(const QList<Point>& outline) {
    if (outline.size() < 3) {
        return {};
    }
    const Ring ring(outline.begin(), outline.end());
    return Area::clean(std::span(&ring, 1));
}

// A box round the middle. An odd size is a nanometre less on one side.
Area boxOf(Length width, Length height, Length radius) {
    if (width <= 0 || height <= 0) {
        return {};
    }
    const Point low{-width / 2, -height / 2};
    return Area::rectangle(low, low + Point{width, height}, std::clamp<Length>(radius, 0, std::min(width, height) / 2));
}

bool areNear(const Bounds& a, const Bounds& b, Length gap) {
    return a.low.x <= b.high.x + gap && b.low.x <= a.high.x + gap && a.low.y <= b.high.y + gap && b.low.y <= a.high.y + gap;
}

QString mmText(double nanometres) { return QString::number(nanometres / planar::kPerMm, 'f', 2); }

} // namespace

Area copperOf(const Pad& pad) {
    const Length w = pad.size.x, h = pad.size.y;
    Area shape;
    switch (pad.shape) {
    case PadShape::Circle: shape = boxOf(w, w, w); break;
    case PadShape::Rectangle: shape = boxOf(w, h, 0); break;
    case PadShape::Rounded: shape = boxOf(w, h, pad.corner); break;
    case PadShape::Obround: shape = boxOf(w, h, std::max(w, h)); break;
    case PadShape::Polygon: shape = areaOf(pad.outline); break;
    }
    if (pad.hole && !pad.hole->plated && shape.subtract(boxOf(pad.hole->width, pad.hole->height, kSideLimit)).empty()) {
        return {};
    }
    return placed(shape, pad.at, pad.angle);
}

Area holeOf(const Pad& pad) {
    return pad.hole ? placed(boxOf(pad.hole->width, pad.hole->height, kSideLimit), pad.at, pad.angle) : Area();
}

Area areaOf(const Print& print) {
    if (const auto* l = std::get_if<PrintLine>(&print.shape)) {
        return Area::track(l->from, l->to, l->width / 2);
    }
    if (const auto* a = std::get_if<PrintArc>(&print.shape)) {
        const Point start = turned({a->radius, 0}, a->from), end = std::abs(a->sweep) >= 360.0 ? start : turned({a->radius, 0}, a->from + a->sweep);
        return Area::arcTrack(a->centre, a->centre + start, a->centre + end, a->sweep < 0.0, a->width / 2);
    }
    if (const auto* p = std::get_if<PrintArea>(&print.shape)) {
        return areaOf(p->outline);
    }
    const auto& t = std::get<PrintText>(print.shape);
    if (!t.font.isEmpty()) {
        try {
            return textInk(t, print.layer.bottom);
        } catch (const std::invalid_argument&) {
            // The name of the board or the value of a part may be another by now, with letters the pen does not know.
            for (const QString& font : {QStringLiteral("default"), kPen}) {
                PrintText other = t;
                other.font = font;
                if (font == kPen) other.displayed = QStringLiteral("?");
                try {
                    return textInk(other, print.layer.bottom);
                } catch (const std::invalid_argument&) {
                }
            }
            return {};
        }
    }
    const qsizetype letters = t.text.contains('{') ? 4 : t.text.size(); // R100
    return placed(boxOf(letters * t.height * 9 / 10, t.height + t.width, 0), t.at, t.angle);
}

Area inkOf(Print print) {
    if (auto* text = std::get_if<PrintText>(&print.shape)) {
        text->font = text->font.isEmpty() ? kPen : text->font;
    } else if (auto* line = std::get_if<PrintLine>(&print.shape)) {
        line->width = line->width > 0 ? line->width : kHairline;
    } else if (auto* arc = std::get_if<PrintArc>(&print.shape)) {
        arc->width = arc->width > 0 ? arc->width : kHairline;
    }
    return areaOf(print);
}

QStringList faultsOf(const Footprint& footprint, Length gap) {
    struct Copper {
        const Pad* pad;
        Area area;
        Bounds box;
    };
    QStringList out;
    const auto say = [&](const QString& what) {
        if (!out.contains(what)) {
            out << what;
        }
    };
    const auto nameOf = [](const Pad& pad) { return pad.number.isEmpty() ? QObject::tr("without a number") : pad.number; };
    if (footprint.name.isEmpty()) {
        say(QObject::tr("The footprint has no name"));
    }
    if (footprint.pads.isEmpty()) {
        say(QObject::tr("The footprint has no pads"));
    }

    std::vector<Copper> coppers;
    QSet<QString> numbers;
    for (const Pad& pad : footprint.pads) {
        if (!pad.number.isEmpty()) {
            numbers << pad.number;
        }
        Area copper = copperOf(pad);
        if (pad.hole && pad.hole->plated && (copper.empty() || !holeOf(pad).offset(1000).subtract(copper).empty())) {
            say(QObject::tr("The hole of pad %1 leaves no copper round it").arg(nameOf(pad)));
        } else if (!pad.hole && copper.empty()) {
            say(QObject::tr("Pad %1 has no size").arg(nameOf(pad)));
        }
        if (copper.empty()) {
            copper = holeOf(pad); // which others have to keep away from as well
        }
        if (const Bounds box = copper.bounds(); !box.empty()) {
            coppers.push_back({&pad, std::move(copper), box});
        }
    }
    std::ranges::sort(coppers, {}, [](const Copper& c) { return c.box.low; });
    for (std::size_t i = 0; i < coppers.size(); ++i) {
        const Copper& a = coppers[i];
        for (std::size_t k = i + 1; k < coppers.size() && coppers[k].box.low.x <= a.box.high.x + gap; ++k) {
            const Copper& b = coppers[k];
            const bool apart = !a.pad->hole && !b.pad->hole && a.pad->bottom != b.pad->bottom;
            const bool same = a.pad->number == b.pad->number && !a.pad->number.isEmpty();
            if (apart || same || !areNear(a.box, b.box, gap)) {
                continue;
            }
            const auto [one, other] = std::minmax(a.pad, b.pad); // in the order they are listed
            if (const double between = a.area.distance(b.area); between <= 0.0) {
                say(QObject::tr("The pads %1 and %2 touch").arg(nameOf(*one), nameOf(*other)));
            } else if (between < static_cast<double>(gap) - 1.0) {
                say(QObject::tr("The pads %1 and %2 are only %3 mm apart").arg(nameOf(*one), nameOf(*other), mmText(between)));
            }
        }
    }

    // Pads of one number are one pad when they touch, on the way from one to the next.
    QHash<QString, std::vector<const Copper*>> byNumber;
    for (const Copper& c : coppers) {
        if (!c.pad->number.isEmpty() && !footprint.shared.contains(c.pad->number)) {
            byNumber[c.pad->number].push_back(&c);
        }
    }
    for (const Pad& pad : footprint.pads) { // in the order they are listed
        std::vector<const Copper*> left = byNumber.take(pad.number);
        if (left.size() < 2) {
            continue;
        }
        std::vector<const Copper*> reached{left.back()};
        left.pop_back();
        for (std::size_t i = 0; i < reached.size(); ++i) {
            std::erase_if(left, [&, from = reached[i]](const Copper* c) {
                if (!areNear(from->box, c->box, 0) || from->area.distance(c->area) > 0.0) {
                    return false;
                }
                reached.push_back(c);
                return true;
            });
        }
        if (!left.empty()) {
            say(QObject::tr("The number %1 is on two pads").arg(pad.number));
        }
    }

    bool marked = false;
    for (const Print& print : footprint.prints) {
        if (print.layer.kind != LayerKind::Silkscreen) {
            continue;
        }
        const Area ink = areaOf(print);
        const Bounds box = ink.bounds();
        for (const Copper& c : coppers) {
            const Length opening = c.pad->hasMask ? std::max<Length>(maskGrowth(*c.pad), 0) : 0;
            if ((c.pad->hole || c.pad->bottom == print.layer.bottom) && areNear(box, c.box, opening) &&
                ink.distance(c.area) <= static_cast<double>(opening)) {
                say(QObject::tr("There is print on pad %1").arg(nameOf(*c.pad)));
            }
        }
        marked = marked || (footprint.pinOne && !std::holds_alternative<PrintText>(print.shape) &&
                            ink.distance(Area::circle(*footprint.pinOne, 1000)) < 500'000.0);
    }
    if (numbers.size() > 2 && !marked) {
        say(QObject::tr("There is no mark for pin 1"));
    }

    const Area room = areaOf(footprint.courtyard);
    if (room.empty()) {
        say(QObject::tr("There is no courtyard"));
        return out;
    }
    const Area inner = room.offset(1000); // for what lies on its edge
    std::vector<Area> all;
    for (const Copper& c : coppers) {
        all.push_back(c.area);
    }
    if (!Area::join(all).subtract(inner).empty()) { // only then is it worth looking at each
        for (const Copper& c : coppers) {
            if (!c.area.subtract(inner).empty()) {
                say(QObject::tr("Pad %1 reaches out of the courtyard").arg(nameOf(*c.pad)));
            }
        }
    }
    for (const Print& print : footprint.prints) {
        if (print.layer.kind == LayerKind::Notes && !std::holds_alternative<PrintText>(print.shape) && !areaOf(print).subtract(inner).empty()) {
            say(QObject::tr("The part's outline reaches out of the courtyard"));
        }
    }
    return out;
}

// --- files ---------------------------------------------------------------------------------------------

namespace {

constexpr std::array<const char*, 5> kShapes{"circle", "rectangle", "rounded", "obround", "polygon"};

json places(const QList<Point>& points) {
    json j = json::array();
    for (const Point& p : points) {
        j.push_back(mm(p));
    }
    return j;
}
QList<Point> placesFrom(const json& j, const char* key, Length limit) {
    QList<Point> points;
    each(j, key, [&](const json& p) { points << point(p, limit); });
    if (points.size() < 3) {
        refuse(std::string("\"") + key + "\" has fewer than three corners");
    }
    return points;
}
Length sizeFrom(const json& j, const char* key) {
    const Length size = length(need(j, key), kSideLimit);
    if (size <= 0) {
        refuse(std::string("\"") + key + "\" is not above zero");
    }
    return size;
}
double number(const json& j, const char* key, double otherwise, double limit) {
    const double n = value(j, key, otherwise);
    if (!(std::abs(n) <= limit)) {
        refuse(std::string("\"") + key + "\" is too large");
    }
    return n;
}

json toJson(const Pad& pad) {
    json o{{"shape", kShapes[static_cast<std::size_t>(pad.shape)]}, {"at", mm(pad.at)}};
    if (!pad.number.isEmpty()) {
        o["number"] = text(pad.number);
    }
    if (pad.shape == PadShape::Polygon) {
        o["outline"] = places(pad.outline);
    } else {
        o["size"] = pad.shape == PadShape::Circle ? mm(pad.size.x) : mm(pad.size);
    }
    if (pad.shape == PadShape::Rounded) {
        o["corner"] = mm(pad.corner);
    }
    if (pad.angle != 0.0) {
        o["angle"] = pad.angle;
    }
    if (pad.hole) {
        o["hole"] = pad.hole->width == pad.hole->height ? mm(pad.hole->width) : mm(Point{pad.hole->width, pad.hole->height});
        if (!pad.hole->plated) {
            o["plated"] = false;
        }
    }
    if (pad.bottom) {
        o["bottom"] = true;
    }
    for (const auto& [key, has, growth] : {std::tuple("mask", pad.hasMask, pad.mask), std::tuple("paste", pad.hasPaste, pad.paste)}) {
        if (!has) {
            o[key] = false;
        } else if (growth) {
            o[key] = mm(*growth);
        }
    }
    return o;
}

Pad padFrom(const json& o) {
    Pad pad;
    pad.number = string(o, "number");
    const auto word = value<std::string>(o, "shape", {});
    const auto shape = std::ranges::find(kShapes, word);
    if (shape == kShapes.end()) {
        refuse("\"" + word + "\" is no shape of pads");
    }
    pad.shape = static_cast<PadShape>(shape - kShapes.begin());
    pad.at = point(need(o, "at"), kSideLimit);
    if (pad.shape == PadShape::Polygon) {
        pad.outline = placesFrom(o, "outline", kSideLimit);
    } else if (pad.shape == PadShape::Circle) {
        pad.size.x = pad.size.y = sizeFrom(o, "size");
    } else {
        pad.size = point(need(o, "size"), kSideLimit);
        if (pad.size.x <= 0 || pad.size.y <= 0) {
            refuse("a pad has no size");
        }
    }
    if (pad.shape == PadShape::Rounded) {
        pad.corner = length(need(o, "corner"), kSideLimit);
        if (pad.corner < 0 || pad.corner > std::min(pad.size.x, pad.size.y) / 2) {
            refuse("the corners of a pad are rounder than it is wide");
        }
    }
    pad.angle = number(o, "angle", 0.0, 360.0);
    if (o.contains("hole")) {
        const json& hole = o.at("hole");
        const Point size = hole.is_array() ? point(hole, kSideLimit) : Point{length(hole, kSideLimit), length(hole, kSideLimit)};
        if (size.x <= 0 || size.y <= 0) {
            refuse("a hole has no size");
        }
        pad.hole = Hole{size.x, size.y, value(o, "plated", true)};
    }
    pad.bottom = value(o, "bottom", false);
    const auto opening = [&](const char* key, bool& has, std::optional<Length>& growth) {
        if (o.contains(key) && !(o.at(key).is_boolean())) {
            growth = length(o.at(key), kSideLimit);
        } else {
            has = value(o, key, true);
        }
    };
    opening("mask", pad.hasMask, pad.mask);
    opening("paste", pad.hasPaste, pad.paste);
    return pad;
}

} // namespace

json toJson(const Print& print) {
    json o{{"layer", keyOf(print.layer)}};
    if (const auto* l = std::get_if<PrintLine>(&print.shape)) {
        o["line"] = json::array({mm(l->from), mm(l->to)});
        o["width"] = mm(l->width);
    } else if (const auto* a = std::get_if<PrintArc>(&print.shape)) {
        o["arc"] = mm(a->centre);
        o["radius"] = mm(a->radius);
        o["width"] = mm(a->width);
        if (a->sweep < 360.0) {
            o["from"] = a->from;
            o["sweep"] = a->sweep;
        }
    } else if (const auto* p = std::get_if<PrintArea>(&print.shape)) {
        o["area"] = places(p->outline);
    } else {
        const auto& t = std::get<PrintText>(print.shape);
        o["text"] = text(t.text);
        if (!t.font.isEmpty()) o["font"] = text(t.font);
        o["at"] = mm(t.at);
        o["height"] = mm(t.height);
        o["width"] = mm(t.width);
        if (t.angle != 0.0) {
            o["angle"] = t.angle;
        }
    }
    return o;
}

Print printFrom(const json& o, Length limit) {
    const auto word = value<std::string>(o, "layer", {});
    const auto on = layer(word);
    if (!on) {
        refuse("\"" + word + "\" is no layer");
    }
    Print print{*on, {}};
    if (o.contains("line")) {
        const json& ends = o.at("line");
        if (!ends.is_array() || ends.size() != 2) {
            refuse("a line does not have two ends");
        }
        print.shape = PrintLine{point(ends[0], limit), point(ends[1], limit), sizeFrom(o, "width")};
    } else if (o.contains("arc")) {
        PrintArc arc{point(o.at("arc"), limit), sizeFrom(o, "radius"), sizeFrom(o, "width"), number(o, "from", 0.0, 360.0),
                     number(o, "sweep", 360.0, 360.0)};
        if (arc.sweep <= 0.0) {
            refuse("an arc has no size");
        }
        print.shape = arc;
    } else if (o.contains("area")) {
        print.shape = PrintArea{placesFrom(o, "area", limit)};
    } else if (o.contains("text")) {
        print.shape = PrintText{point(need(o, "at"), limit), string(o, "text"), sizeFrom(o, "height"), sizeFrom(o, "width"),
                                number(o, "angle", 0.0, 360.0)};
        if (o.contains("font")) std::get<PrintText>(print.shape).font = string(o, "font");
    } else {
        refuse("something is drawn that is no line, arc, area or text");
    }
    return print;
}

json toJson(const Footprint& footprint) {
    json j{{"schema", kFootprintSchema}, {"name", text(footprint.name)}, {"pads", json::array()}};
    if (!footprint.description.isEmpty()) {
        j["description"] = text(footprint.description);
    }
    for (const Pad& pad : footprint.pads) {
        j["pads"].push_back(toJson(pad));
    }
    for (const QString& number : footprint.shared) {
        j["shared"].push_back(text(number));
    }
    for (const Print& print : footprint.prints) {
        j["prints"].push_back(toJson(print));
    }
    if (!footprint.courtyard.isEmpty()) {
        j["courtyard"] = places(footprint.courtyard);
    }
    if (footprint.pinOne) {
        j["pinOne"] = mm(*footprint.pinOne);
    }
    if (footprint.seat) j["seat"] = toJson(*footprint.seat);
    if (const FootprintBody& b = footprint.body; b != FootprintBody{}) {
        j["body"] = {{"name", text(b.name)}, {"offset", b.offset}, {"turn", b.turn}, {"height", b.height}};
    }
    return j;
}

Footprint footprintFrom(const json& j) {
    if (const int schema = value(j, "schema", 0); schema != kFootprintSchema) {
        refuse(schema > kFootprintSchema ? "it was made by a newer BrokenLiquid" : "it is no footprint: its \"schema\" cannot be read");
    }
    Footprint footprint;
    footprint.name = string(j, "name");
    footprint.description = string(j, "description");
    each(j, "pads", [&](const json& o) { footprint.pads << padFrom(o); });
    each(j, "shared", [&](const json& o) {
        if (!o.is_string()) {
            refuse("\"shared\" are not numbers of pads");
        }
        footprint.shared << QString::fromStdString(o.get<std::string>());
    });
    each(j, "prints", [&](const json& o) { footprint.prints << printFrom(o, kSideLimit); });
    if (j.contains("courtyard")) {
        footprint.courtyard = placesFrom(j, "courtyard", kSideLimit);
    }
    if (j.contains("pinOne")) {
        footprint.pinOne = point(j.at("pinOne"), kSideLimit);
    }
    if (j.contains("seat")) footprint.seat = seatFrom(j.at("seat"));
    if (j.contains("body")) {
        const json& b = j.at("body");
        footprint.body.name = string(b, "name");
        footprint.body.height = number(b, "height", 0.0, planar::toMm(kSideLimit));
        for (const auto& [key, to] : {std::pair("offset", footprint.body.offset), std::pair("turn", footprint.body.turn)}) {
            const auto from = value<std::vector<double>>(b, key, {0.0, 0.0, 0.0});
            if (from.size() != 3 || !std::ranges::all_of(from, [](double n) { return std::abs(n) <= 500.0; })) {
                refuse(std::string("\"") + key + "\" is not three numbers");
            }
            std::ranges::copy(from, to);
        }
    }
    if (footprint.name.isEmpty()) {
        refuse("it has no \"name\"");
    }
    return footprint;
}

} // namespace bl::board
