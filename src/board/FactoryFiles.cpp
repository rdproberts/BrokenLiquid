#include "board/FactoryFiles.h"

#include "board/BoardDocument.h"
#include "board/CopperFill.h"
#include "board/FileCheck.h"
#include "board/Filling.h"
#include "board/Form.h"
#include "board/Marks.h"
#include "board/PadFace.h"
#include "board/Parts.h"
#include "board/Taken.h"
#include "planar/BoxIndex.h"

#include <QDir>
#include <QFile>
#include <QObject>
#include <QTemporaryDir>

#include <algorithm>
#include <cmath>
#include <filesystem>
#include <future>
#include <map>
#include <numbers>
#include <ranges>
#include <set>

namespace bl::board {
namespace {

namespace gerber = fabrication::gerber;
using gerber::Use;
using planar::Area;
using planar::Bounds;

constexpr Length kOutline = 100'000; // of the line round the board. Its middle is the edge

[[noreturn]] void refuse(const QString& why) { throw std::runtime_error(why.toStdString()); }

// --- refusals ------------------------------------------------------------------------------------------

QString outlineFault(const Design& design) {
    const FormShape* shape = design.form.shape.get();
    for (const Fault& fault : shape ? shape->faults : QList<Fault>()) {
        if (fault.kind != Fault::Kind::Text) {
            return QObject::tr("The outline of the board cannot be made. %1 Put it right with Edit Outline.").arg(textOf(fault, design));
        }
    }
    return shape && !shape->board.empty() ? QString() : QObject::tr("The board has no closed outline. Draw one first.");
}

// The ring of copper round a plated hole may be thin, which the rules look at, but there has to be one.
bool isTooLarge(const Pad& pad) {
    return pad.hole && pad.hole->plated && (pad.hole->width >= pad.size.x || pad.shape == PadShape::Polygon || pad.hole->height >= pad.size.y) &&
           (copperOf(pad).subtract(holeOf(pad)).empty() || !holeOf(pad).subtract(copperOf(pad)).empty());
}

QString holeFault(const Design& design) {
    QStringList pads;
    std::set<const Footprint*> seen;
    for (const Placement* p : design.layout.placements.sorted()) {
        const auto& shape = p->taken ? p->taken->shape : nullptr;
        if (!shape || !seen.insert(shape.get()).second) {
            continue;
        }
        for (const Pad& pad : shape->pads) {
            if (isTooLarge(pad)) {
                pads << QObject::tr("pad %1 of %2").arg(pad.number.isEmpty() ? QObject::tr("without a number") : pad.number, p->taken->reference);
            }
        }
    }
    if (!pads.isEmpty()) {
        const QString others = pads.size() > 1 ? QObject::tr(" The same goes for %1 more.").arg(pads.size() - 1) : QString();
        return QObject::tr("The hole is as large as the copper round it, or larger, at %1. Change that in its footprint.").arg(pads.front()) + others;
    }
    for (const Via* v : design.layout.vias.sorted()) {
        if (v->hole >= v->size) {
            return QObject::tr("The hole of the via at %1, %2 mm is as large as the via. Give it a larger one.")
                .arg(planar::toMm(v->at.x - design.layout.origin.x), 0, 'f', 2)
                .arg(planar::toMm(v->at.y - design.layout.origin.y), 0, 'f', 2);
        }
    }
    return {};
}

QString copperFault(const Design& design) {
    for (const CopperArea* area : design.layout.areas.sorted()) {
        const auto filling = design.fillings.value(area->id);
        if (copperIndex(design.layout.stack, area->layer) >= 0 && (!filling || filling->from.isEmpty())) {
            return QObject::tr("A copper area is not filled. Fill it first.");
        }
    }
    return {};
}

// --- one layer -----------------------------------------------------------------------------------------

bool isHole(const planar::Ring& ring) { // it begins at its least point: see ADR 0016
    const Point a = ring.front() - ring.back(), b = ring[1] - ring.front();
    return static_cast<double>(a.x) * static_cast<double>(b.y) < static_cast<double>(a.y) * static_cast<double>(b.x);
}

// The outer lines of an area, each with the holes in it.
std::vector<Area> piecesOf(const Area& area) {
    struct Piece {
        std::vector<planar::Ring> rings;
        Area outer;
        Bounds box;
        double size = 0.0;
    };
    std::vector<Piece> pieces;
    std::vector<const planar::Ring*> holes;
    for (const planar::Ring& ring : area.rings()) {
        if (isHole(ring)) {
            holes.push_back(&ring);
        } else {
            Piece& piece = pieces.emplace_back();
            piece.rings.push_back(ring);
            piece.outer = Area(ring);
            piece.box = piece.outer.bounds();
            piece.size = piece.outer.area();
        }
    }
    if (pieces.size() < 2) {
        return area.empty() ? std::vector<Area>() : std::vector<Area>{area};
    }
    for (const planar::Ring* hole : holes) {
        Bounds box;
        for (const Point p : *hole) {
            box.add(p);
        }
        std::vector<Piece*> round;
        for (Piece& piece : pieces) {
            if (piece.box.contains(box.low) && piece.box.contains(box.high)) {
                round.push_back(&piece);
            }
        }
        if (round.size() > 1) {
            std::erase_if(round, [&](const Piece* piece) { return !std::ranges::all_of(*hole, [&](Point p) { return piece->outer.contains(p); }); });
            std::ranges::sort(round, {}, &Piece::size);
        }
        if (!round.empty()) {
            round.front()->rings.push_back(*hole);
        }
    }
    std::vector<Area> out;
    for (const Piece& piece : pieces) {
        out.push_back(Area::clean(piece.rings));
    }
    return out;
}

// Gathers what is on a layer, in the coordinates of the files.
class Picture {
public:
    Picture(gerber::File file, Point origin, const std::string& made) : m_origin(origin) {
        m_out.file = file;
        m_out.creationDate = made;
    }

    void region(const Area& area, const gerber::Attributes& what = {}) {
        ++m_sources;
        for (const Area& piece : piecesOf(area)) {
            Region& region = m_regions.emplace_back(Region{.source = m_sources, .region = {piece.moved(Point{} - m_origin), what}});
            region.box = region.region.area.bounds();
            for (const planar::Ring& ring : region.region.area.rings()) {
                region.size += isHole(ring) ? 0.0 : Area(ring).area();
            }
        }
    }
    void line(Point from, Point to, Length width, const gerber::Attributes& what = {}) {
        if (from == to) {
            dot(from, width, what);
        } else if (width > 0) {
            m_strokes.push_back({from - m_origin, to - m_origin, width, {}, false, what});
        }
    }
    void dot(Point at, Length size, const gerber::Attributes& what = {}) {
        if (size > 0) {
            m_flashes.push_back({gerber::Circle{size}, at - m_origin, 0, what});
        }
    }
    // Round `centre` from one end to the other; with equal ends all the way.
    void arc(Point centre, Point from, Point to, bool clockwise, Length width, const gerber::Attributes& what = {}) {
        const Point middle = centre - m_origin;
        const double x = static_cast<double>(from.x - centre.x), y = static_cast<double>(from.y - centre.y), radius = std::hypot(x, y);
        constexpr double kFurthest = static_cast<double>(planar::kLimit);
        if (radius <= kFurthest && std::abs(static_cast<double>(middle.x)) <= kFurthest && std::abs(static_cast<double>(middle.y)) <= kFurthest) {
            m_strokes.push_back({from - m_origin, to - m_origin, width, middle, clockwise, what});
            return;
        }
        // So flat that its centre is off the largest board: a file may not hold that, so short lines stand for it.
        constexpr double kTurn = 2.0 * std::numbers::pi;
        const double start = std::atan2(y, x);
        double sweep = std::atan2(static_cast<double>(to.y - centre.y), static_cast<double>(to.x - centre.x)) - start;
        if (clockwise) {
            sweep = sweep >= 0.0 ? sweep - kTurn : sweep;
        } else {
            sweep = sweep <= 0.0 ? sweep + kTurn : sweep;
        }
        constexpr double kFlat = 400.0; // nm between the arc and its lines
        const int count = std::max(1, static_cast<int>(std::ceil(std::abs(sweep) / (2.0 * std::acos(1.0 - kFlat / radius)))));
        Point last = from;
        for (int i = 1; i <= count; ++i) {
            const double angle = start + sweep * i / count;
            const Point next = i == count ? to : centre + Point{std::llround(radius * std::cos(angle)), std::llround(radius * std::sin(angle))};
            line(last, next, width, what);
            last = next;
        }
    }
    void face(const PadFace& face, const gerber::Attributes& what = {}) {
        gerber::Flash flash{.at = face.at - m_origin, .angle = face.angle, .attributes = what};
        switch (face.shape) {
        case PadShape::Circle:
            flash.shape = gerber::Circle{face.size.x};
            flash.angle = 0;
            break;
        case PadShape::Rectangle: flash.shape = gerber::Rectangle{face.size}; break;
        case PadShape::Obround: flash.shape = gerber::Obround{face.size}; break;
        case PadShape::Rounded: flash.shape = gerber::Rounded{face.size, face.corner}; break;
        case PadShape::Polygon:
            if (face.polygon.rings().size() != 1) {
                region(face.polygon, what);
                return;
            }
            planar::Ring ring = face.polygon.rings().front();
            for (Point& p : ring) {
                p = p - face.at;
            }
            flash.shape = gerber::Polygon{std::move(ring)}; // turned already
            flash.angle = 0;
            break;
        }
        m_flashes.push_back(std::move(flash));
    }
    void print(const Print& print, const gerber::Attributes& what = {}) {
        if (const auto* l = std::get_if<PrintLine>(&print.shape)) {
            line(l->from, l->to, lineOf(l->width), what);
        } else if (const auto* a = std::get_if<PrintArc>(&print.shape)) {
            const Point start = a->centre + planar::turned({a->radius, 0}, a->from);
            const Point end = std::abs(a->sweep) >= 360.0 ? start : a->centre + planar::turned({a->radius, 0}, a->from + a->sweep);
            if (start == a->centre || (start == end && std::abs(a->sweep) < 180.0)) {
                dot(start, lineOf(a->width), what);
            } else {
                arc(a->centre, start, end, a->sweep < 0.0, lineOf(a->width), what);
            }
        } else if (const auto* text = std::get_if<PrintText>(&print.shape); text && (text->font.isEmpty() || text->font == kPen)) {
            try {
                for (const PrintLine& stroke : lettering(*text, print.layer.bottom)) {
                    line(stroke.from, stroke.to, stroke.width, what);
                }
            } catch (const std::invalid_argument&) { // the pen does not know a letter
                region(inkOf(print), what);
            }
        } else {
            region(inkOf(print), what);
        }
    }
    void track(const Track& t, const gerber::Attributes& what) {
        const auto bend = bendOf(t);
        if (!bend) {
            line(t.from, t.to, t.width, what);
            return;
        }
        const auto away = [&](Point p) { return std::hypot(static_cast<double>(p.x - bend->centre.x), static_cast<double>(p.y - bend->centre.y)); };
        if (std::abs(away(t.from) - away(t.to)) <= 2.0) {
            arc(bend->centre, t.from, t.to, bend->sweep < 0.0, t.width, what);
            return;
        }
        const std::vector<Point> points = along(t);
        for (std::size_t i = 1; i < points.size(); ++i) {
            line(points[i - 1], points[i], t.width, what);
        }
    }

    bool empty() const { return m_regions.empty() && m_strokes.empty() && m_flashes.empty(); }
    gerber::Layer take() {
        // One that stands in the hole of another has a smaller outline than that, and comes after it.
        std::ranges::stable_sort(m_regions, std::greater(), &Region::size);
        for (std::size_t i = 0; i < m_regions.size(); ++i) {
            write(m_regions[i].region, m_regions[i].source, i);
        }
        std::ranges::move(m_strokes, std::back_inserter(m_out.objects));
        std::ranges::move(m_flashes, std::back_inserter(m_out.objects));
        return std::move(m_out);
    }

private:
    struct Region {
        double size = 0.0; // of its outline, with its holes
        int source = 0;    // those of one area do not lie over each other
        gerber::Region region;
        Bounds box;
    };
    static bool meet(const Bounds& a, const Bounds& b) { return a.low.x <= b.high.x && b.low.x <= a.high.x && a.low.y <= b.high.y && b.low.y <= a.high.y; }
    // A file cuts the holes of a region out of all that it has drawn so far. What others have there, as areas of one net that
    // overlap do, is drawn once more.
    void write(const gerber::Region& region, int source, std::size_t before) {
        m_out.objects.emplace_back(region);
        std::vector<std::pair<Bounds, const planar::Ring*>> holes;
        for (const planar::Ring& ring : region.area.rings()) {
            if (isHole(ring)) {
                Bounds box;
                std::ranges::for_each(ring, [&](Point p) { box.add(p); });
                holes.emplace_back(box, &ring);
            }
        }
        if (holes.empty()) {
            return;
        }
        constexpr Length kNothing = 100; // nm, by which lines that meet may overlap
        for (std::size_t i = 0; i < before; ++i) {
            const Region& other = m_regions[i];
            std::vector<planar::Ring> here;
            for (const auto& [box, hole] : holes) {
                if (other.source != source && meet(other.box, box)) {
                    here.push_back(*hole);
                }
            }
            if (here.empty()) {
                continue;
            }
            for (Area& lost : piecesOf(other.region.area.intersect(Area::clean(here)))) {
                if (!lost.offset(-kNothing).empty()) {
                    write({std::move(lost), other.region.attributes}, other.source, before); // it lies in the hole, and so do its own
                }
            }
        }
    }
    static Length lineOf(Length width) { return width > 0 ? width : kHairline; }

    Point m_origin;
    gerber::Layer m_out;
    std::vector<Region> m_regions;
    int m_sources = 0;
    std::vector<gerber::Stroke> m_strokes;
    std::vector<gerber::Flash> m_flashes;
};

// --- the whole board -----------------------------------------------------------------------------------

class Maker {
public:
    Maker(const Design& design, const FactoryOptions& options) : m_design(design) {
        if (const QString why = whyNoFiles(design); !why.isEmpty()) {
            refuse(why);
        }
        m_origin = options.origin.value_or(design.layout.origin);
        if (options.made.isValid()) {
            m_made = options.made.toUTC().toString(Qt::ISODate).toStdString();
        }
        setDay(m_design, options.made); // the same on all layers, also when it is midnight
        resolveMarks(m_design);
        m_parts.follow(m_design);
        m_nets = netNames(m_design);
        for (const Placement* p : m_design.layout.placements.sorted()) {
            m_placed.push_back({p, m_parts.pads(*p), m_parts.prints(*p), (p->taken ? p->taken->reference : QString()).toStdString()});
        }
    }

    FactoryData made() {
        FactoryData out;
        const Stack& stack = m_design.layout.stack;
        for (const Layer layer : allLayers(stack)) {
            if (layer.kind == LayerKind::Outline) {
                continue;
            }
            const bool masked = (layer.bottom ? stack.bottomMask : stack.topMask) > 0;
            if (layer.kind == LayerKind::Courtyard || layer.kind == LayerKind::Notes || (layer.kind == LayerKind::Mask && !masked)) {
                continue;
            }
            Picture picture(fileOf(layer), m_origin, m_made);
            switch (layer.kind) {
            case LayerKind::Copper: copper(picture, layer); break;
            case LayerKind::Silkscreen: silk(picture, layer, masked); break;
            default: openings(picture, layer); break;
            }
            if (!picture.empty() || layer.kind == LayerKind::Copper || layer.kind == LayerKind::Mask) {
                out.layers.push_back({layer, picture.take()});
            }
        }
        out.layers.push_back({{LayerKind::Outline}, outline()});
        out.holes = holes();
        return out;
    }

private:
    struct Placed {
        const Placement* placement = nullptr;
        std::vector<PlacedPad> pads;
        std::vector<Print> prints;
        std::string reference;
    };

    gerber::File fileOf(Layer layer) const {
        gerber::File file{.side = layer.bottom ? gerber::Side::Bottom : gerber::Side::Top};
        switch (layer.kind) {
        case LayerKind::Copper:
            file.kind = gerber::LayerKind::Copper;
            file.number = copperIndex(m_design.layout.stack, layer) + 1;
            file.side = layer.inner > 0 ? gerber::Side::Inner : file.side;
            break;
        case LayerKind::Mask:
            file.kind = gerber::LayerKind::Mask;
            file.negative = true; // what is drawn is free of it
            break;
        case LayerKind::Paste: file.kind = gerber::LayerKind::Paste; break;
        case LayerKind::Silkscreen: file.kind = gerber::LayerKind::Legend; break;
        default: file.kind = gerber::LayerKind::Profile; break;
        }
        return file;
    }
    std::optional<std::string> netName(const QUuid& net) const {
        const QString name = m_nets.value(net);
        return name.isEmpty() ? std::nullopt : std::optional(name.toStdString());
    }

    void copper(Picture& picture, Layer layer) const {
        const Layout& layout = m_design.layout;
        for (const CopperArea* area : layout.areas.sorted()) {
            const auto filling = m_design.fillings.value(area->id);
            if (area->layer == layer && filling) {
                picture.region(filling->copper, {.use = Use::Conductor, .net = netName(area->net)});
            }
        }
        for (const Track* t : layout.tracks.sorted()) {
            if (t->layer == layer) {
                picture.track(*t, {.use = Use::Conductor, .net = netName(t->net)});
            }
        }
        for (const Drawing* d : layout.drawings.sorted()) {
            if (d->print.layer == layer && !d->negative) { // that has been cut out of the areas when they were filled
                picture.print(d->print, {.use = Use::NonConductor});
            }
        }
        for (const Placed& part : m_placed) {
            for (const PlacedPad& placed : part.pads) {
                const Pad& pad = placed.pad;
                const auto face = faceOf(pad, layer);
                if (!face) {
                    continue;
                }
                gerber::Attributes what{.component = part.reference};
                what.use = pad.hole ? Use::ComponentPad : pad.hasMask && maskGrowth(pad) < 0 ? Use::MaskDefinedPad : Use::SmdPad;
                what.net = netName(placed.net).value_or(std::string()); // on purpose joined to nothing
                if (!part.reference.empty() && !pad.number.isEmpty()) {
                    what.pin = pad.number.toStdString();
                }
                picture.face(*face, what);
            }
            for (const Print& print : part.prints) {
                if (print.layer == layer) {
                    picture.print(print, {.use = Use::NonConductor, .component = part.reference});
                }
            }
        }
        for (const Via* v : layout.vias.sorted()) {
            picture.dot(v->at, v->size, {.use = Use::ViaPad, .net = netName(v->net)});
        }
    }

    // Of the solder mask, and of the stencil for the paste.
    void openings(Picture& picture, Layer layer) const {
        const Layout& layout = m_design.layout;
        for (const Placed& part : m_placed) {
            const gerber::Attributes what{.component = part.reference};
            for (const PlacedPad& placed : part.pads) {
                if (const auto face = faceOf(placed.pad, layer)) {
                    picture.face(*face, what);
                }
            }
            for (const Print& print : part.prints) {
                if (print.layer == layer) {
                    picture.print(print, what);
                }
            }
        }
        for (const Drawing* d : layout.drawings.sorted()) {
            if (d->print.layer == layer) {
                picture.print(d->print);
            } else if (const auto free = freeOf(*d); free && free->layer == layer) {
                picture.print(*free);
            }
        }
        if (layer.kind == LayerKind::Mask && layout.stack.openVias) {
            for (const Via* v : layout.vias.sorted()) {
                picture.dot(v->at, openingOf(*v));
            }
        }
    }
    static std::optional<Print> freeOf(const Drawing& d) { // what an alignment mark has round it
        if (d.freeRing <= 0) {
            return std::nullopt;
        }
        auto dot = std::get<PrintLine>(d.print.shape);
        dot.width += 2 * d.freeRing;
        return Print{{LayerKind::Mask, d.print.layer.bottom}, dot};
    }

    // Print does not hold on tin, and no factory leaves it there: it is cut back from what the mask leaves open, from holes and at
    // the edge, as the board in 3D shows it.
    void silk(Picture& picture, Layer layer, bool masked) const {
        std::vector<Area> free;
        planar::BoxIndex where;
        const auto add = [&](Area area) {
            if (!area.empty()) {
                where.put(static_cast<int>(free.size()), area.bounds());
                free.push_back(std::move(area));
            }
        };
        const Layout& layout = m_design.layout;
        const Layer open{masked ? LayerKind::Mask : LayerKind::Copper, layer.bottom};
        for (const Placed& part : m_placed) {
            for (const PlacedPad& placed : part.pads) {
                if (const auto face = faceOf(placed.pad, open)) {
                    add(face->area());
                }
                add(holeOf(placed.pad));
            }
            for (const Print& print : part.prints) {
                if (print.layer == open) {
                    add(inkOf(print));
                }
            }
        }
        for (const Drawing* d : layout.drawings.sorted()) {
            if (d->print.layer == open && !d->negative) {
                add(inkOf(d->print));
            }
            if (const auto ring = freeOf(*d); ring && ring->layer == open) {
                add(inkOf(*ring));
            }
        }
        for (const Via* v : layout.vias.sorted()) {
            if (!masked || layout.stack.openVias) {
                add(Area::circle(v->at, (masked ? openingOf(*v) : v->size) / 2));
            }
        }
        for (const BoardHole& hole : m_design.form.shape->holes) {
            add(Area::track(hole.from, hole.to, hole.size / 2));
        }
        const Area& board = m_design.form.shape->board;
        planar::BoxIndex edge;
        int sides = 0;
        for (const planar::Ring& ring : board.rings()) {
            for (std::size_t i = 0; i < ring.size(); ++i) {
                Bounds side;
                side.add(ring[i]), side.add(ring[(i + 1) % ring.size()]);
                edge.put(sides++, side);
            }
        }
        const auto put = [&](const Print& print, const gerber::Attributes& what) {
            Area ink = inkOf(print);
            if (ink.empty()) {
                return;
            }
            const Bounds box = ink.bounds();
            const std::vector<int> met = where.meeting(box);
            const bool atEdge = !edge.meeting(box).empty();
            if (!atEdge && !board.contains(ink.rings().front().front())) {
                return; // beside the board
            }
            std::vector<Area> cut;
            for (const int i : met) {
                cut.push_back(free[static_cast<std::size_t>(i)]);
            }
            Area left = cut.empty() ? ink : ink.subtract(cut);
            left = atEdge ? left.intersect(board) : left;
            if (left == ink) {
                picture.print(print, what);
            } else {
                picture.region(left, what);
            }
        };
        for (const Placed& part : m_placed) {
            for (const Print& print : part.prints) {
                if (print.layer == layer) {
                    put(print, {.component = part.reference});
                }
            }
        }
        for (const Drawing* d : layout.drawings.sorted()) {
            if (d->print.layer == layer) {
                put(d->print, {});
            }
        }
    }

    gerber::Layer outline() const {
        Picture picture(fileOf({LayerKind::Outline}), m_origin, m_made);
        const gerber::Attributes what{.use = Use::Profile};
        for (const FormLoop& loop : m_design.form.shape->loops) {
            if (loop.kind == FormLoop::Kind::Hole) {
                continue; // it is drilled
            }
            const std::size_t count = loop.lines.size();
            for (std::size_t i = 0; i < count; ++i) {
                // Ends that are a little apart are joined: every line begins where the one before it ends.
                const FormLine& line = loop.lines[i];
                const Point from = line.from, to = count == 1 ? line.to : loop.lines[(i + 1) % count].from;
                if (!line.centre) {
                    picture.line(from, to, kOutline, what);
                } else if (from == to && count > 1) {
                    continue;
                } else {
                    picture.arc(centred(*line.centre, from, to), from, to, line.clockwise, kOutline, what);
                }
            }
        }
        return picture.take();
    }
    // The centre moved so that both ends are as far away from it.
    static Point centred(Point centre, Point from, Point to) {
        if (from == to) {
            return centre;
        }
        const double x = static_cast<double>(to.x - from.x), y = static_cast<double>(to.y - from.y);
        const double mx = static_cast<double>(from.x + to.x) / 2, my = static_cast<double>(from.y + to.y) / 2;
        const double along = ((static_cast<double>(centre.x) - mx) * x + (static_cast<double>(centre.y) - my) * y) / (x * x + y * y);
        return {std::llround(static_cast<double>(centre.x) - along * x), std::llround(static_cast<double>(centre.y) - along * y)};
    }

    std::vector<fabrication::DrillHit> holes() const {
        std::vector<fabrication::DrillHit> out;
        const auto add = [&](Point from, Point to, Length size, bool plated) {
            out.push_back({size, plated, from - m_origin, from == to ? std::nullopt : std::optional(to - m_origin)});
        };
        for (const Placed& part : m_placed) {
            for (const PlacedPad& placed : part.pads) {
                if (placed.pad.hole) {
                    const Bore bore = boreOf(placed.pad);
                    add(bore.from, bore.to, bore.size, placed.pad.hole->plated);
                }
            }
        }
        for (const Via* v : m_design.layout.vias.sorted()) {
            add(v->at, v->at, v->hole, true);
        }
        for (const BoardHole& hole : m_design.form.shape->holes) {
            add(hole.from, hole.to, hole.size, hole.plated);
        }
        return out;
    }

    Design m_design;
    Parts m_parts;
    Point m_origin;
    std::string m_made;
    QHash<QUuid, QString> m_nets;
    std::vector<Placed> m_placed;
};

// --- names ---------------------------------------------------------------------------------------------

enum class Names { Words, Endings };

QString safe(const QString& name) { // in a name of a file, on every system
    QString out;
    for (const QChar c : name.trimmed()) {
        out += c.isLetterOrNumber() || QStringLiteral("-_.+").contains(c) ? c : QLatin1Char('-');
    }
    return out.isEmpty() ? QStringLiteral("board") : out;
}

QString ending(Names names, Layer layer, int number) {
    const QLatin1String side(layer.bottom ? "bottom" : "top");
    if (names == Names::Words) {
        switch (layer.kind) {
        case LayerKind::Copper: return layer.inner > 0 ? QStringLiteral("-copper-l%1.gbr").arg(number) : QStringLiteral("-copper-%1.gbr").arg(side);
        case LayerKind::Mask: return QStringLiteral("-mask-%1.gbr").arg(side);
        case LayerKind::Paste: return QStringLiteral("-paste-%1.gbr").arg(side);
        case LayerKind::Silkscreen: return QStringLiteral("-silkscreen-%1.gbr").arg(side);
        default: return QStringLiteral("-outline.gbr");
        }
    }
    const QChar end = QLatin1Char(layer.bottom ? 'b' : 't');
    switch (layer.kind) {
    case LayerKind::Copper: return layer.inner > 0 ? QStringLiteral(".g%1").arg(layer.inner) : QStringLiteral(".g%1l").arg(end);
    case LayerKind::Mask: return QStringLiteral(".g%1s").arg(end);
    case LayerKind::Paste: return QStringLiteral(".g%1p").arg(end);
    case LayerKind::Silkscreen: return QStringLiteral(".g%1o").arg(end);
    default: return QStringLiteral(".gko");
    }
}

// Copper first, as it is what people look for.
int rankOf(Names names, const FactoryLayer& layer) {
    if (names == Names::Words) {
        return 0; // as they lie on each other
    }
    switch (layer.layer.kind) {
    case LayerKind::Copper: return layer.picture.file.number;
    case LayerKind::Mask: return 100 + layer.layer.bottom;
    case LayerKind::Silkscreen: return 110 + layer.layer.bottom;
    case LayerKind::Paste: return 120 + layer.layer.bottom;
    default: return 130;
    }
}

// Short names for a file that has little room. Those that fit stay; the others keep their letters and get a number, and so does
// what has no name.
class ShortNames {
public:
    explicit ShortNames(std::size_t room) : m_room(room) {}
    void keep(const QString& name) {
        if (fits(name)) {
            m_taken.insert(name.toStdString());
        }
    }
    std::string of(const QString& name) {
        if (fits(name)) {
            return name.toStdString();
        }
        if (name.isEmpty()) {
            return next("N");
        }
        std::string& known = m_known[name];
        if (known.empty()) {
            const QString last = name.section(QLatin1Char('/'), -1); // "Left/R1"
            std::string letters;
            for (const QChar c : last) {
                if (letters.size() == 2 || c.unicode() > 127 || !c.isLetter()) {
                    break;
                }
                letters += c.toLatin1();
            }
            if (fits(last) && m_taken.insert(last.toStdString()).second) {
                known = last.toStdString();
            } else {
                known = next(letters);
            }
        }
        return known;
    }

private:
    std::string next(const std::string& letters) {
        for (int& i = ++m_last[letters];; ++i) {
            const std::string number = std::to_string(i);
            std::string name = letters.substr(0, m_room - std::min(m_room, number.size())) + number;
            if (m_taken.insert(name).second) {
                return name;
            }
        }
    }
    bool fits(const QString& name) const {
        return !name.isEmpty() && name.size() <= static_cast<qsizetype>(m_room) &&
               std::ranges::all_of(name, [](QChar c) { return c.unicode() > 32 && c.unicode() < 127 && c != QLatin1Char('/'); });
    }
    std::size_t m_room;
    std::set<std::string> m_taken;
    std::map<std::string, int> m_last; // number given, by its letters
    QHash<QString, std::string> m_known;
};

} // namespace

QList<FileNames> fileNames() {
    return {{QStringLiteral("words"), QObject::tr("In words"), QStringLiteral("name-copper-top.gbr")},
            {QStringLiteral("endings"), QObject::tr("By their ending"), QStringLiteral("name.gtl")}};
}

QString whyNoFiles(const Design& design) {
    for (const auto fault : {outlineFault, holeFault, copperFault}) {
        if (const QString why = fault(design); !why.isEmpty()) {
            return why;
        }
    }
    return {};
}

FactoryData factoryData(const Design& design, const FactoryOptions& options) { return Maker(design, options).made(); }

std::vector<FactoryFile> factoryFiles(const Design& design, const FactoryOptions& options) {
    const QList<FileNames> known = fileNames();
    const auto chosen = std::ranges::find(known, options.names.isEmpty() ? known.front().id : options.names, &FileNames::id);
    if (chosen == known.end()) {
        refuse(QObject::tr("There are no file names called \"%1\". Choose %2.").arg(options.names, QStringList{known[0].id, known[1].id}.join(QObject::tr(" or "))));
    }
    const Names names = static_cast<Names>(chosen - known.begin());
    FactoryData data = factoryData(design, options);
    std::ranges::stable_sort(data.layers, {}, [&](const FactoryLayer& layer) { return rankOf(names, layer); });
    const QString base = safe(options.board);
    std::vector<FactoryFile> files;
    for (const FactoryLayer& layer : data.layers) {
        files.push_back({base + ending(names, layer.layer, layer.picture.file.number), QByteArray::fromStdString(gerber::write(layer.picture)), layer.layer});
    }
    const auto drills = fabrication::writeDrills(data.holes, static_cast<int>(design.layout.stack.copper.size()));
    for (const auto& [text, words, letters] : {std::tuple(&drills.plated, "-holes-plated.drl", "-pth.drl"), {&drills.unplated, "-holes-unplated.drl", "-npth.drl"}}) {
        if (!text->empty()) {
            files.push_back({base + QLatin1String(names == Names::Words ? words : letters), QByteArray::fromStdString(*text), std::nullopt});
        }
    }
    return files;
}

namespace {

// Reads what is on the disk, and not what was meant to go there.
void readBack(const FileCheck& check, const QDir& folder, const std::vector<FactoryFile>& files, const std::function<bool(int, int)>& progress) {
    std::vector<BoardFile> written;
    for (const FactoryFile& file : files) {
        QFile in(folder.filePath(file.name));
        if (!in.open(QIODevice::ReadOnly)) {
            refuse(QObject::tr("%1 cannot be read again after it was written: %2").arg(file.name, in.errorString()));
        }
        written.push_back({file.name, in.readAll(), {}});
    }
    const FileReport report = check.of(written, progress);
    if (report.findings.isEmpty()) {
        return;
    }
    QStringList first;
    for (const FileFinding& f : report.findings.first(std::min<qsizetype>(3, report.findings.size()))) {
        first << f.text;
    }
    refuse(QObject::tr("The files were read back and do not show what the layout shows, so none were written. %1 This is a mistake of this program: please report it, with the board.")
               .arg(first.join(QLatin1Char(' '))));
}

} // namespace

QStringList writeFactoryFiles(BoardDocument& document, const QString& folder, FactoryOptions options, const std::function<bool(int, int)>& progress) {
    if (const QString why = document.copper().whyNotReady(); !why.isEmpty()) {
        refuse(why);
    }
    if (!QFileInfo(folder).isDir()) {
        refuse(QObject::tr("There is no folder %1.").arg(folder));
    }
    if (options.board.isEmpty()) {
        options.board = document.title();
    }
    if (!options.made.isValid()) {
        options.made = QDateTime::currentDateTimeUtc();
    }
    // What the files will be compared with does not come from them, so it is made meanwhile.
    auto check = std::async(std::launch::async, [design = document.design(), own = FileCheckOptions{.origin = options.origin, .made = options.made, .own = true}] { return FileCheck(design, own); });
    const std::vector<FactoryFile> files = factoryFiles(document.design(), options);
    // Nothing is in its place before all are written and have been found to be right.
    const QTemporaryDir half(QDir(folder).filePath(QStringLiteral(".unfinished-XXXXXX")));
    if (!half.isValid()) {
        refuse(QObject::tr("Cannot write into %1: %2").arg(folder, half.errorString()));
    }
    for (const FactoryFile& file : files) {
        QFile out(half.filePath(file.name));
        if (!out.open(QIODevice::WriteOnly) || out.write(file.bytes) != file.bytes.size() || !out.flush()) {
            refuse(QObject::tr("Cannot write %1: %2").arg(file.name, out.errorString()));
        }
    }
    readBack(check.get(), QDir(half.path()), files, progress);
    QStringList paths;
    for (const FactoryFile& file : files) {
        const QString path = QDir(folder).filePath(file.name);
        std::error_code error; // this takes the place of a file that is there already
        std::filesystem::rename(QFileInfo(half.filePath(file.name)).filesystemFilePath(), QFileInfo(path).filesystemFilePath(), error);
        if (error) {
            for (const QString& done : std::as_const(paths)) {
                QFile::remove(done);
            }
            refuse(QObject::tr("Cannot write %1: %2").arg(path, QString::fromLocal8Bit(error.message())));
        }
        paths << path;
    }
    return paths;
}

std::vector<fabrication::Placement> placementsOf(const Design& design) {
    std::vector<fabrication::Placement> out;
    const Parts parts(design);
    for (const Placement* p : design.layout.placements.sorted()) {
        const Component* c = parts.component(p->component);
        if (!p->taken || (c && c->doNotFit)) {
            continue;
        }
        out.push_back({p->taken->reference.toStdString(), p->taken->value.toStdString(), p->taken->footprint.toStdString(), p->place.at, p->place.angle, p->place.bottom});
    }
    return out;
}

std::vector<fabrication::TestPoint> testPointsOf(const Design& design, const FactoryOptions& options) {
    using fabrication::Access;
    const Point origin = options.origin.value_or(design.layout.origin);
    const QHash<QUuid, QString> nets = netNames(design);
    const Parts parts(design);
    const Stack& stack = design.layout.stack;
    const auto sorted = design.layout.placements.sorted();
    ShortNames references(6);
    for (const Placement* p : sorted) {
        references.keep(p->taken ? p->taken->reference : QString());
    }
    std::vector<fabrication::TestPoint> out;
    for (const Placement* p : sorted) {
        const std::vector<PlacedPad> pads = parts.pads(*p);
        ShortNames pins(4);
        for (const PlacedPad& placed : pads) {
            pins.keep(placed.pad.number);
        }
        for (const PlacedPad& placed : pads) {
            const Pad& pad = placed.pad;
            const auto face = faceOf(pad, {LayerKind::Copper, pad.bottom});
            if (!face) {
                continue;
            }
            fabrication::TestPoint point{.net = nets.value(placed.net).toStdString(), .reference = references.of(p->taken ? p->taken->reference : QString()),
                                         .pin = pins.of(pad.number), .at = pad.at - origin, .size = face->size, .angle = face->angle};
            if (face->shape == PadShape::Circle) {
                point.size.y = 0;
            } else if (face->shape == PadShape::Polygon) {
                const Bounds box = face->polygon.bounds();
                point.size = box.high - box.low;
                point.angle = 0;
            }
            if (pad.hole) {
                point.hole = boreOf(pad).size;
                point.plated = pad.hole->plated;
            } else {
                point.access = pad.bottom ? Access::Bottom : Access::Top;
            }
            point.topMask = stack.topMask > 0 && !isOn(pad, {LayerKind::Mask});
            point.bottomMask = stack.bottomMask > 0 && !isOn(pad, {LayerKind::Mask, true});
            out.push_back(std::move(point));
        }
    }
    for (const Via* v : design.layout.vias.sorted()) {
        out.push_back({.net = nets.value(v->net).toStdString(), .at = v->at - origin, .size = {v->size, 0}, .hole = v->hole, .via = true,
                       .topMask = stack.topMask > 0 && !stack.openVias, .bottomMask = stack.bottomMask > 0 && !stack.openVias});
    }
    return out;
}

} // namespace bl::board
