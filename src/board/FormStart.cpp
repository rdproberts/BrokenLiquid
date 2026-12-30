// Quick starts for the outline of a board: a rectangle from its numbers, and what a DXF file, a board file or a face has.

#include "board/Form.h"

#include "board/BoardImport.h"
#include "doc/BoardShape.h"
#include "sketch/Dxf.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"

#include <QFile>
#include <QFileInfo>
#include <QObject>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

namespace bl::board {

using sketch::ConstraintType;
using sketch::P2;
using sketch::Sketch;

namespace {

P2 mm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

struct Box {
    P2 low{1e300, 1e300}, high{-1e300, -1e300};
    void add(P2 p) {
        low = {std::min(low.x, p.x), std::min(low.y, p.y)};
        high = {std::max(high.x, p.x), std::max(high.y, p.y)};
    }
};
std::optional<Box> boxOf(const Sketch& s) {
    Box box;
    bool any = false;
    for (const sketch::Curve& c : s.curves()) {
        if (!c.construction) {
            for (const P2 p : sketch::tessellate(s, c)) {
                box.add(p);
                any = true;
            }
        }
    }
    return any && std::isfinite(box.low.x + box.low.y + box.high.x + box.high.y) ? std::optional(box) : std::nullopt;
}

// Everything but the origin.
void move(Sketch& s, P2 by) {
    for (sketch::Point& p : s.points()) {
        if (p.id != s.origin()) {
            p.x += by.x;
            p.y += by.y;
        }
    }
    for (sketch::Constraint& c : s.constraints()) {
        c.labelX += by.x;
        c.labelY += by.y;
        for (std::size_t i = 0; i + 1 < c.anchor.size(); i += 2) {
            c.anchor[i] += by.x;
            c.anchor[i + 1] += by.y;
        }
    }
}

// Draws the edges of a loop, joined end to end. The curves go to `curves`.
void draw(Sketch& s, const doc::BoardShape::Loop& loop, std::vector<int>* curves = nullptr) {
    // The middle of an arc through three points, as far from one end as from the other.
    const auto middleOf = [](const doc::BoardShape::Edge& e) -> std::optional<P2> {
        const P2 a = mm(e.start), b = mm(*e.via), c = mm(e.end), chord = c - a;
        const double length = std::hypot(chord.x, chord.y);
        if (length <= 0.0) {
            return {};
        }
        const P2 along = chord * (1.0 / length), up{-along.y, along.x}, half = (a + c) * 0.5, off = b - half;
        const double x = off.x * along.x + off.y * along.y, y = off.x * up.x + off.y * up.y; // of the point on the way
        if (std::abs(y) < 1e-9) {
            return {}; // straight after all
        }
        return half + up * ((x * x + y * y - length * length / 4.0) / (2.0 * y));
    };
    const auto isRound = [&] { // a circle, written as two arcs
        if (loop.size() != 2 || !loop[0].via || !loop[1].via) {
            return std::optional<std::pair<P2, double>>();
        }
        const P2 a = mm(loop[0].start), b = mm(loop[0].end), v = mm(*loop[0].via), w = mm(*loop[1].via), centre = (a + b) * 0.5;
        const double radius = std::hypot(a.x - centre.x, a.y - centre.y);
        const auto on = [&](P2 p) { return std::abs(std::hypot(p.x - centre.x, p.y - centre.y) - radius) < 1e-3; };
        return on(v) && on(w) && radius > 0.0 ? std::optional(std::pair(centre, radius)) : std::nullopt;
    }();
    if (isRound) {
        const sketch::Id id = s.addCircle(isRound->first.x, isRound->first.y, isRound->second);
        if (curves) {
            curves->push_back(id);
        }
        return;
    }
    std::vector<sketch::Id> ends;
    for (const doc::BoardShape::Edge& e : loop) {
        const P2 a = mm(e.start), b = mm(e.end);
        const auto centre = e.via ? middleOf(e) : std::nullopt;
        sketch::Id id = 0;
        if (centre) {
            const P2 v = mm(*e.via);
            const bool left = (b.x - a.x) * (v.y - a.y) - (b.y - a.y) * (v.x - a.x) < 0.0; // counter-clockwise, it passes on the right
            const P2 from = left ? a : b, to = left ? b : a;
            id = s.addArc(centre->x, centre->y, from.x, from.y, to.x, to.y);
        } else if (e.start != e.end) {
            id = s.addLine(a.x, a.y, b.x, b.y);
        }
        if (id) {
            ends.push_back(s.curve(id)->p1);
            ends.push_back(s.curve(id)->p2);
            if (curves) {
                curves->push_back(id);
            }
        }
    }
    sketch::joinEnds(s, ends, planar::toMm(kJoined));
}

std::shared_ptr<Sketch> made(Sketch s) { return std::make_shared<Sketch>(std::move(s)); }

} // namespace

QString problemWith(const RectangleForm& f) {
    const auto text = [](Length l) { return QString::number(planar::toMm(l)); };
    if (f.width < planar::kPerMm || f.height < planar::kPerMm || f.width > kBoardLimit || f.height > kBoardLimit) {
        return QObject::tr("A board is between 1 and %1 mm wide and high.").arg(text(kBoardLimit));
    }
    if (f.radius < 0 || 2 * f.radius >= std::min(f.width, f.height)) {
        return QObject::tr("The corners need a radius below %1 mm, half of the shorter side.").arg(text(std::min(f.width, f.height) / 2));
    }
    if (f.hole == 0) {
        return {};
    }
    if (f.hole < 10'000) {
        return QObject::tr("The holes have to be at least 0.01 mm wide. For none give 0.");
    }
    if (2 * f.inset <= f.hole) {
        return QObject::tr("Holes %1 mm wide reach over the edge there. Their middles have to be more than %2 mm from the edges.").arg(text(f.hole), text(f.hole / 2));
    }
    if (f.width - 2 * f.inset <= f.hole || f.height - 2 * f.inset <= f.hole) {
        return QObject::tr("The holes run into each other there. Move them nearer to the corners.");
    }
    if (f.radius > f.inset) { // in the corner the edge comes nearer
        const double way = planar::toMm(f.radius - f.inset) * std::numbers::sqrt2 + planar::toMm(f.hole) / 2.0;
        if (way >= planar::toMm(f.radius)) {
            return QObject::tr("The holes reach over the round corners there. Move them further in, or make the corners less round.");
        }
    }
    return {};
}

Sketch rectangleOf(const RectangleForm& f) {
    Sketch s;
    const double w = planar::toMm(f.width), h = planar::toMm(f.height), r = planar::toMm(f.radius), inset = planar::toMm(f.inset), d = planar::toMm(f.hole);
    const auto [bottom, right, top, left] = sketch::addRectangle(s, {0, 0}, {w, h});
    std::vector<sketch::Id> corners;
    for (const auto& [one, other] : {std::pair(bottom, left), {bottom, right}, {top, right}, {top, left}}) {
        // The end of the one line that is on the other.
        const auto at = [&](sketch::Id p) { return sketch::pointOf(s, p); };
        const sketch::Curve a = *s.curve(one), b = *s.curve(other);
        const auto near = [&](sketch::Id p) { return std::min(sketch::length(at(p) - at(b.p1)), sketch::length(at(p) - at(b.p2))) < 1e-9; };
        corners.push_back(near(a.p1) ? a.p1 : a.p2);
    }
    // The dimensions stand on the sides, round corners or not, so that they keep their names.
    const auto place = [&](sketch::Id id, double x, double y) {
        s.constraint(id)->labelX = x;
        s.constraint(id)->labelY = y;
    };
    const double out = std::max(4.0, 0.08 * std::max(w, h));
    place(s.addDimension(ConstraintType::Distance, {left, right}, w), w / 2, -out);
    place(s.addDimension(ConstraintType::Distance, {bottom, top}, h), -out, h / 2);
    s.addRelation(ConstraintType::PointOnCurve, {s.origin(), bottom});
    s.addRelation(ConstraintType::PointOnCurve, {s.origin(), left});
    std::vector<sketch::Id> arcs;
    if (f.radius > 0) {
        for (std::size_t i = 0; i < corners.size(); ++i) {
            if (const auto arc = sketch::filletCorner(s, corners[i], r, i == 0)) {
                if (!arcs.empty()) {
                    s.addRelation(ConstraintType::Equal, {arcs[0], *arc});
                }
                arcs.push_back(*arc);
            }
        }
    }
    if (f.hole > 0) {
        std::vector<sketch::Id> circles;
        const std::array<P2, 4> at{P2{inset, inset}, {w - inset, inset}, {w - inset, h - inset}, {inset, h - inset}};
        for (const P2 p : at) {
            circles.push_back(s.addCircle(p.x, p.y, d / 2));
        }
        const auto centre = [&](std::size_t i) { return s.curve(circles[i])->center; };
        place(s.addDimension(ConstraintType::Diameter, {circles[0]}, d), inset + 2.5 * d, inset + 2.5 * d);
        for (std::size_t i = 1; i < 4; ++i) {
            s.addRelation(ConstraintType::Equal, {circles[0], circles[i]});
        }
        // One distance from the edge for all of them.
        const sketch::Id first = s.addDimension(ConstraintType::Distance, {centre(0), left}, inset);
        place(first, inset + out / 2, h / 4); // beside the arrows: there is no room between them
        const auto follow = [&](std::size_t hole, sketch::Id side, double x, double y) {
            const sketch::Id id = s.addDimension(ConstraintType::Distance, {centre(hole), side}, inset);
            s.constraint(id)->with = first;
            place(id, x, y);
        };
        follow(0, bottom, w / 4, inset / 2);
        follow(2, right, w - inset / 2, 3 * h / 4);
        follow(2, top, 3 * w / 4, h - inset / 2);
        s.addRelation(ConstraintType::Horizontal, {centre(0), centre(1)});
        s.addRelation(ConstraintType::Vertical, {centre(1), centre(2)});
        s.addRelation(ConstraintType::Horizontal, {centre(2), centre(3)});
        s.addRelation(ConstraintType::Vertical, {centre(3), centre(0)});
    }
    sketch::solve(s);
    return s;
}

FormStart formFromSketch(Sketch s) {
    FormStart out;
    const auto box = boxOf(s);
    if (!box) {
        out.error = QObject::tr("There are no lines in it.");
        return out;
    }
    const double limit = planar::toMm(kBoardLimit);
    if (box->low.x < -limit || box->low.y < -limit || box->high.x > limit || box->high.y > limit) {
        if (box->high.x - box->low.x > limit || box->high.y - box->low.y > limit) {
            out.error = QObject::tr("It is %1 × %2 mm large. A board can be up to %3 mm wide and high.")
                            .arg(box->high.x - box->low.x, 0, 'f', 1).arg(box->high.y - box->low.y, 0, 'f', 1).arg(limit);
            return out;
        }
        move(s, box->low * -1.0);
        out.notes << QObject::tr("It was drawn far from its origin: its lower left corner is now at 0, 0.");
    }
    out.sketch = made(std::move(s));
    return out;
}

FormStart formFromDxf(const QByteArray& dxf) {
    Sketch s;
    const sketch::DxfImport read = sketch::addDxf(s, std::string_view(dxf.constData(), static_cast<std::size_t>(dxf.size())));
    FormStart out;
    if (!read.error.empty()) {
        out.error = QString::fromStdString(read.error);
        return out;
    }
    if (read.curves() == 0) {
        out.error = QObject::tr("There are no lines, arcs or circles in the file.");
        return out;
    }
    out = formFromSketch(std::move(s));
    if (!read.leftOut.empty()) {
        out.notes << QObject::tr("Left out, not being curves: %1.").arg(QString::fromStdString(read.leftOut.text()));
    }
    if (!read.unitSaid) {
        out.notes << QObject::tr("The file does not say its unit: it is read as millimetres.");
    }
    return out;
}

FormStart formFromFile(const QString& path) {
    FormStart out;
    if (path.endsWith(QLatin1String(".dxf"), Qt::CaseInsensitive)) {
        QFile file(path);
        if (file.open(QIODevice::ReadOnly)) {
            return formFromDxf(file.readAll());
        }
        out.error = QObject::tr("%1 could not be opened: %2.").arg(QFileInfo(path).fileName(), file.errorString());
        return out;
    }
    try {
        doc::BoardOptions options;
        options.withParts = false;
        return formFromShape(*fromFile(path, options));
    } catch (const std::exception& e) {
        out.error = QString::fromUtf8(e.what());
        return out;
    }
}

FormStart formFromShape(const doc::BoardShape& board) {
    FormStart out;
    if (board.outline.empty()) {
        out.error = QObject::tr("The file has no outline of a board.");
        return out;
    }
    Sketch s;
    draw(s, board.outline);
    for (const doc::BoardShape::Loop& loop : board.cutouts) {
        draw(s, loop);
    }
    int vias = 0, pads = 0;
    for (const doc::BoardShape::Hole& hole : board.holes) {
        if (!hole.owner.empty()) { // it comes with its part or its via
            ++(hole.owner == "via" ? vias : pads);
            continue;
        }
        const P2 at = mm(hole.at);
        const sketch::Id id = s.addCircle(at.x, at.y, planar::toMm(hole.diameter) / 2.0);
        out.holes.insert(id, {QString::fromStdString(hole.name), hole.plated});
    }
    if (pads > 0) {
        out.notes << QObject::tr("%1 holes belong to parts and were left out: they come with the parts.").arg(pads);
    }
    if (vias > 0) {
        out.notes << QObject::tr("%1 vias were left out.").arg(vias);
    }
    // Names that are there twice, or not at all, are given again.
    QSet<QString> names;
    for (HoleNote& note : out.holes) {
        if (names.contains(note.name)) {
            note.name.clear();
        }
        names.insert(note.name);
    }
    const FormStart moved = formFromSketch(std::move(s));
    out.sketch = moved.sketch;
    out.error = moved.error;
    out.notes += moved.notes;
    if (!moved.notes.isEmpty()) {
        return out; // the keep-outs would be in the wrong place
    }
    for (const doc::BoardShape::Area& area : board.areas) {
        using Kind = doc::BoardShape::Area::Kind;
        if (area.boundary.empty()) {
            continue;
        }
        Sketch lines;
        draw(lines, area.boundary);
        KeepOut k;
        k.tracks = k.areas = area.kind == Kind::Copper;
        k.vias = area.kind != Kind::Parts;
        k.parts = area.kind == Kind::Parts;
        k.height = area.height.value_or(0);
        if (!area.both) {
            k.layers = {Layer{LayerKind::Copper, area.bottom}};
        }
        k.name = area.height ? QObject::tr("Height limit") : QObject::tr("Keep-out");
        out.areas.append({k, made(std::move(lines))});
    }
    return out;
}

} // namespace bl::board
