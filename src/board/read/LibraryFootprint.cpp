#include "board/read/Outline.h"
#include "board/read/PartsDetail.h"

#include <QFileInfo>
#include <algorithm>

namespace bl::board::read::detail {
namespace {
using planar::Area;
using planar::fromMm;
// The public Footprint Library File Format gives positions with Y down. The footprint editor
// and the library use Y up. Keep angles in degrees and model coordinates in their own axes.
Point up(Point p) {
    return {p.x, -p.y};
}
Point nm(drawing::P2 p) {
    return {fromMm(p.x), fromMm(p.y)};
}

Layer on(QString name, QStringList& notes) {
    bool bottom = name.startsWith("B.") || name.startsWith("bottom_side.");
    auto type = name.section('.', -1);
    if (type == "Cu")
        return {LayerKind::Copper, bottom};
    if (type == "SilkS" || type == "Silkscreen")
        return {LayerKind::Silkscreen, bottom};
    if (type == "CrtYd" || type == "Courtyard")
        return {LayerKind::Courtyard, bottom};
    if (type == "Mask")
        return {LayerKind::Mask, bottom};
    if (type == "Paste")
        return {LayerKind::Paste, bottom};
    if (name == "Edge.Cuts")
        return {LayerKind::Outline};
    if (type != "Fab")
        notes << QObject::tr("Layer %1 kept as notes.").arg(name);
    return {LayerKind::Notes, bottom};
}

QList<Point> outline(const Area& a, Location at) {
    if (a.rings().size() != 1)
        throw Error(at, "A pad or filled drawing needs one connected outline without cut-outs.");
    const auto& ring = a.rings().front();
    return {ring.begin(), ring.end()};
}

// Custom pad pieces and ordinary drawings use the same geometry.
QList<Print> drawingOf(const E& e, Layer layer, QStringList& notes) {
    QList<Print> shapes;
    auto* stroke = get(e, "stroke");
    auto* width = get(stroke ? *stroke : e, "width");
    Length w = width ? mm(*width) : 0;
    if (w < 0)
        throw Error(e.where, "Negative line width.");
    bool fill = filled(e);
    if (!w && !fill) {
        if (e.value.starts_with("gr_"))
            fill = true;
        else {
            notes << QObject::tr("A drawing without a line width was omitted.");
            return {};
        }
    }
    if (e.value.ends_with("_arc")) {
        auto c = arc(e, true);
        if (!w)
            throw Error(e.where, "An arc needs a line width.");
        shapes.append({layer, PrintArc{nm(c.center), fromMm(c.radius), w, c.start / rad, c.sweep / rad}});
    } else if (e.value.ends_with("_circle")) {
        auto c = point(need(e, "center")), v = point(need(e, "end")) - c;
        auto r = std::llround(std::hypot(v.x, v.y));
        if (!r)
            throw Error(e.where, "Check the circle radius.");
        if (fill)
            shapes.append({layer, PrintArea{outline(Area::circle(c, r + w / 2), e.where)}});
        else
            shapes.append({layer, PrintArc{c, r, w}});
    } else {
        QList<Point> pts;
        bool closed = true;
        if (e.value.ends_with("_poly") || e.value.ends_with("_curve")) {
            for (auto p : linePoints(e, true))
                pts << nm(p);
            if (e.value.ends_with("_curve")) {
                closed = false;
                notes << QObject::tr("Cubic curves drawn as short lines.");
            }
        } else if (e.value.ends_with("_rect") || e.value.ends_with("_line")) {
            auto a = point(need(e, "start")), b = point(need(e, "end"));
            if (e.value.ends_with("_rect"))
                pts = {a, {a.x, b.y}, b, {b.x, a.y}};
            else {
                pts = {a, b};
                closed = false;
            }
        } else
            throw Error(e.where, "Unknown drawing in a pad.");
        if (fill && closed)
            shapes.append({layer, PrintArea{pts}});
        if (w) {
            if (closed)
                pts << pts.first();
            for (qsizetype i = 1; i < pts.size(); ++i)
                shapes.append({layer, PrintLine{pts[i - 1], pts[i], w}});
        }
    }
    return shapes;
}

board::Pad padOf(const Pad& raw, const E& e, const E& root, Footprint& fp, QStringList& notes) {
    board::Pad p;
    p.number = QString::fromStdString(raw.number);
    p.size = raw.size;
    const auto [x, y] = p.size;
    const auto small = std::min(x, y);
    if (std::max(x, y) > planar::kLimit / 2 || raw.chamferRatio < 0 || raw.chamferRatio > 1 ||
        raw.roundRatio < 0 || raw.roundRatio > 0.5)
        throw Error(e.where, "Check the pad size and corner ratios.");
    auto shape = raw.shape == "custom" ? (raw.anchor.empty() ? "circle" : raw.anchor) : raw.shape;
    if (shape == "circle")
        p.shape = PadShape::Circle;
    else if (shape == "oval")
        p.shape = PadShape::Obround;
    else if (shape == "rect")
        p.shape = PadShape::Rectangle;
    else if (shape == "roundrect") {
        p.shape = PadShape::Rounded;
        p.corner = std::llround(small * raw.roundRatio);
    } else if (shape == "trapezoid") {
        const auto dx = raw.rectDelta.x / 2, dy = raw.rectDelta.y / 2;
        if (std::abs(dx) >= y / 2 || std::abs(dy) >= x / 2)
            throw Error(e.where, "Check the trapezoid taper.");
        p.shape = PadShape::Polygon;
        p.outline = {{-x / 2 - dy, y / 2 - dx},
                     {x / 2 + dy, y / 2 + dx},
                     {x / 2 - dy, -y / 2 - dx},
                     {-x / 2 + dy, -y / 2 + dx}};
    } else
        throw Error(e.where, "Unknown pad shape.");
    if (!raw.chamfer.empty() || raw.shape == "custom" || raw.offset != Point{}) {
        auto area = copperOf(p);
        if (!raw.chamfer.empty()) {
            auto cut = std::llround(small * raw.chamferRatio);
            for (auto& name : raw.chamfer) {
                int sx = name.ends_with("left") ? -1 : 1, sy = name.starts_with("top") ? 1 : -1;
                Point a{sx * x / 2, sy * y / 2};
                if (p.corner > 0) {
                    // A chamfer replaces the rounding at just this corner.
                    Point b = a - Point{sx * p.corner, sy * p.corner};
                    area = area.joined(Area::rectangle({std::min(a.x, b.x), std::min(a.y, b.y)},
                                                       {std::max(a.x, b.x), std::max(a.y, b.y)}));
                }
                area = area.subtract(Area({a, a - Point{sx * cut, 0}, a - Point{0, sy * cut}}));
            }
        }
        if (raw.shape == "custom") {
            std::vector<Area> pieces{area};
            for (auto& item : raw.primitives)
                for (auto& piece : drawingOf(item, {}, notes))
                    pieces.push_back(areaOf(piece));
            area = Area::join(pieces);
        }
        p.shape = PadShape::Polygon;
        p.outline = outline(area, e.where);
        for (auto& pt : p.outline)
            pt = pt + up(raw.offset);
    }
    p.at = up(raw.place.at);
    p.angle = std::remainder(raw.place.angle, 360.);
    if (raw.hole)
        p.hole = Hole{raw.hole->size.x, raw.hole->size.y, raw.type != "np_thru_hole"};
    else if (raw.type == "thru_hole" || raw.type == "np_thru_hole")
        throw Error(e.where, "A through pad needs a drill.");
    auto includes = [&](std::string_view suffix) {
        return std::ranges::any_of(raw.layers, [&](auto& l) { return l.ends_with(suffix); });
    };
    if (raw.layers.empty())
        throw Error(e.where, "A pad needs a layer.");
    if (get(e, "padstack") || get(e, "remove_unused_layers"))
        notes << QObject::tr("Pad %1 uses the same shape on every connected layer.").arg(p.number);
    p.bottom = includes("B.Cu") || includes("bottom_side.Cu") || (!includes(".Cu") && includes("B.Paste"));
    p.hasMask = includes(".Mask");
    p.hasPaste = includes(".Paste") && !p.hole;
    auto setting = [&](std::string_view name) {
        auto* local = get(e, name);
        return local ? local : get(root, name);
    };
    if (auto* mask = setting("solder_mask_margin"); mask && p.hasMask)
        p.mask = mm(*mask);
    if (auto* paste = setting("solder_paste_margin"); paste && p.hasPaste)
        p.paste = mm(*paste);
    auto* ratio = setting("solder_paste_margin_ratio");
    if (!ratio)
        ratio = setting("solder_paste_ratio");
    if (p.hasPaste && ratio && number(*ratio) != 0) {
        double factor = number(*ratio);
        if (std::abs(factor) > 1)
            throw Error(ratio->where, "Check the paste ratio.");
        const auto dx = std::llround(factor * x) + p.paste.value_or(0),
                   dy = std::llround(factor * y) + p.paste.value_or(0);
        if (x + 2 * dx <= 0 || y + 2 * dy <= 0)
            throw Error(e.where, "The paste opening has no area.");
        if (dx == dy)
            p.paste = dx;
        else {
            // A single margin cannot express a different change along each axis.
            auto stencil = p;
            stencil.size = {x + 2 * dx, y + 2 * dy};
            if (stencil.shape == PadShape::Rounded)
                stencil.corner = std::llround(raw.roundRatio * std::min(stencil.size.x, stencil.size.y));
            for (auto& pt : stencil.outline)
                pt = {std::llround(double(pt.x) * stencil.size.x / x),
                      std::llround(double(pt.y) * stencil.size.y / y)};
            fp.prints.append({{LayerKind::Paste, p.bottom}, PrintArea{outline(copperOf(stencil), e.where)}});
            p.hasPaste = false;
            p.paste.reset();
        }
    }
    if (!includes(".Cu") && !p.hole) {
        for (auto kind : {LayerKind::Paste, LayerKind::Mask}) {
            if (kind == LayerKind::Paste ? !p.hasPaste : !p.hasMask)
                continue;
            auto margin = (kind == LayerKind::Paste ? p.paste : p.mask).value_or(0);
            fp.prints.append({{kind, includes(kind == LayerKind::Paste ? "B.Paste" : "B.Mask")},
                              PrintArea{outline(copperOf(p).offset(margin), e.where)}});
        }
    }
    return p;
}

void body(Imported& out, Footprint& fp, const Part& raw, const QMap<QString, QByteArray>& models) {
    auto& choice = out.whole.part.footprints.front();
    QString wanted = fp.name;
    if (!raw.models.empty()) {
        const auto& m = raw.models.front();
        fp.body.name = QString::fromStdString(m.name).replace('\\', '/').section('/', -1);
        wanted = QFileInfo(fp.body.name).completeBaseName();
        for (int i = 0; i < 3; ++i) {
            fp.body.offset[i] = planar::toMm(m.offset[i]);
            fp.body.turn[i] = std::remainder(-m.rotation[i], 360.); // models turn clockwise in this format
            if (m.scale[i] != 1)
                out.omitted << QObject::tr("Model scale omitted. Check the size.");
        }
        if (raw.models.size() > 1)
            out.omitted << QObject::tr("Only the first model placement was kept.");
    }
    QStringList found;
    for (auto it = models.begin(); it != models.end(); ++it)
        if (QFileInfo(it.key()).completeBaseName().compare(wanted, Qt::CaseInsensitive) == 0)
            found << it.key();
    if (found.size() == 1) {
        choice.model = QFileInfo(found.first()).fileName();
        fp.body.name = choice.model;
        out.whole.models.insert(choice.model, models.value(found.first()));
    } else if (!raw.models.empty() || !found.empty())
        out.omitted << QObject::tr("No unique STEP file for %1.").arg(wanted);
}

// The room of a part is drawn with any lines and arcs that close. It becomes its courtyard, and lines that do not close
// stay lines.
void courtyard(Footprint& fp, QStringList& notes) {
    for (const bool bottom : {false, true}) {
        const auto drawn = [&](const Print& p) { return p.layer.kind == LayerKind::Courtyard && p.layer.bottom == bottom; };
        std::vector<Curve> edges;
        for (const Print& p : fp.prints) {
            if (!drawn(p))
                continue;
            if (const auto* line = std::get_if<PrintLine>(&p.shape)) {
                if (line->from != line->to)
                    edges.push_back({line->from, line->to, {}, {}, {}});
            } else if (const auto* arc = std::get_if<PrintArc>(&p.shape)) {
                const auto at = [&](double degrees) {
                    return arc->centre + Point{std::llround(double(arc->radius) * std::cos(degrees * rad)),
                                               std::llround(double(arc->radius) * std::sin(degrees * rad))};
                };
                const int pieces = arc->sweep > 180 ? 2 : 1;
                for (int i = 0; i < pieces; ++i) {
                    const double from = arc->from + arc->sweep * i / pieces, half = arc->sweep / pieces / 2;
                    edges.push_back({at(from), at(from + 2 * half), at(from + half), {}, {}});
                }
            }
        }
        if (edges.empty())
            continue;
        QList<Point> best;
        double most = 0;
        try {
            const auto loops = joinOutline(std::move(edges), 10'000); // ends are often rounded to 0.01 mm
            for (const Loop& loop : loops) {
                QList<Point> ring;
                for (const Curve& e : loop.edges) {
                    const auto way = along(board::Track{.from = e.start, .to = e.end, .over = e.mid});
                    ring << QList<Point>(way.begin(), way.end() - 1);
                }
                if (const double size = planar::Area(planar::Ring(ring.begin(), ring.end())).area(); size > most) {
                    most = size;
                    best = ring;
                }
            }
            if (loops.size() > 1)
                notes << QObject::tr("Only the largest of several courtyards was kept.");
        } catch (const std::exception&) {
            notes << QObject::tr("The courtyard is not closed. It was kept as lines.");
            continue;
        }
        if (!best.empty()) {
            fp.courtyard = best;
            fp.prints.removeIf(drawn);
            return;
        }
    }
}

// Texts can stand for what the part has.
QString filledIn(QString text) {
    return text.replace("${REFERENCE}", "{reference}").replace("${VALUE}", "{value}");
}
} // namespace

Imported footprint(const E& root, const QMap<QString, QByteArray>& models) {
    auto raw = readFootprint(root);
    Imported out;
    auto& w = out.whole;
    auto f = std::make_shared<Footprint>();
    f->name = w.part.name = word(root).section(':', -1).trimmed();
    f->description = w.part.description = text(root, "descr");
    w.part.footprints.append(FootprintChoice{f->name});
    w.footprints.insert(f->name, f);
    size_t index = 0;
    for (auto& e : root.children) {
        if (is(e, "pad")) {
            const auto& pad = raw.pads.at(index++);
            auto p = padOf(pad, e, root, *f, out.omitted);
            if (p.hole || std::ranges::any_of(pad.layers, [](auto& l) { return l.ends_with(".Cu"); }))
                f->pads << p;
            else
                out.omitted << QObject::tr("Non-copper pad kept as openings only.");
        } else if (is(e, "fp_line") || is(e, "fp_circle") || is(e, "fp_arc") || is(e, "fp_rect") ||
                   is(e, "fp_poly") || is(e, "fp_curve")) {
            auto layer = on(text(e, "layer"), out.omitted);
            f->prints << drawingOf(e, layer, out.omitted);
        } else if (is(e, "zone") || is(e, "image") || is(e, "dimension") || is(e, "group"))
            out.omitted << QObject::tr("Omitted %1.").arg(QString::fromStdString(e.value));
    }
    courtyard(*f, out.omitted);
    for (auto& t : raw.texts) {
        QString role = QString::fromStdString(t.role), value = QString::fromStdString(t.value);
        if (role == "Datasheet")
            w.part.dataSheet = value;
        else if (role == "Description" && w.part.description.isEmpty())
            f->description = w.part.description = value;
        else if (role != "user" && role.toLower() != "reference" && role.toLower() != "value" && !role.isEmpty())
            w.part.fields.append({role, value});
        if (t.hidden || t.layer.empty() || value.isEmpty())
            continue;
        if (role.toLower() == "reference")
            value = "{reference}";
        else if (role.toLower() == "value")
            value = "{value}";
        else
            value = filledIn(value);
        if (t.size.y <= 0) {
            out.omitted << QObject::tr("A text without a size was omitted.");
            continue;
        }
        f->prints.append({on(QString::fromStdString(t.layer), out.omitted),
                          PrintText{up(t.place.at), value, t.size.y, t.width > 0 ? t.width : t.size.y / 10,
                                    std::remainder(t.place.angle, 360.)}});
    }
    body(out, *f, raw, models);
    return out;
}
} // namespace bl::board::read::detail
