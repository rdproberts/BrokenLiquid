#include "doc/Connection.h"

#include "doc/Rebuild.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <QCoreApplication>
#include <QSet>

#include <algorithm>
#include <cmath>

namespace bl::doc {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("doc", text); }

constexpr double kFlat = 1e-6;

std::optional<gp_Dir> directionOf(const Heading& h, const BuildState& state, QString* why) {
    gp_Vec v(h.along[0], h.along[1], h.along[2]);
    if (h.ref) {
        const std::optional<gp_Ax1> axis = resolveAxis(*h.ref, state, why);
        if (!axis) {
            return std::nullopt;
        }
        v = axis->Direction();
    }
    if (!(v.Magnitude() > 1e-9) || !std::isfinite(v.Magnitude())) {
        if (why) {
            *why = tr("a direction needs a length");
        }
        return std::nullopt;
    }
    return gp_Dir(h.flip ? -v : v);
}

// The part of `v` across `n`.
gp_Vec across(const gp_Vec& v, const gp_Dir& n) { return v - gp_Vec(n) * v.Dot(gp_Vec(n)); }

} // namespace

int pinCount(const ConnectionParams& p) {
    if (p.kind == ConnectionKind::Pins && !p.seats.empty())
        return int(std::min(p.seats.size(), size_t(kMostPins + 1)));
    return p.kind == ConnectionKind::Clip ? 0 : static_cast<int>(std::min<long long>(1LL * p.perRow * p.rows, kMostPins + 1));
}

PinPlace pinPlace(PinOrder order, int index, int perRow, int rows) {
    if (order == PinOrder::Zigzag) {
        return {index % rows, index / rows};
    }
    const PinPlace p{index / perRow, index % perRow};
    return order == PinOrder::Around && p.row % 2 == 1 ? PinPlace{p.row, perRow - 1 - p.column} : p;
}

QString numberedTwice(const BuiltConnection& built) {
    QSet<QString> seen;
    for (const BuiltPin& p : built.pins) {
        if (seen.contains(p.number)) {
            return p.number;
        }
        seen.insert(p.number);
    }
    return {};
}

std::optional<BuiltConnection> connectionOf(const ConnectionParams& p, const BuildState& state, QString* why) {
    const auto fail = [why](const QString& text) {
        if (why) {
            *why = text;
        }
        return std::nullopt;
    };
    const bool clip = p.kind == ConnectionKind::Clip;
    if (!(p.straight >= 0.0) || !(p.largest >= 0.0) || !(p.allowance >= 0.0 && std::isfinite(p.allowance))) {
        return fail(tr("Lengths cannot be negative."));
    }
    QString reason;
    const std::optional<gp_Pnt> first = pointOf(p.at, state, &reason);
    if (!first) {
        return fail(reason);
    }
    const std::optional<gp_Dir> out = directionOf(p.out, state, &reason);
    if (!out) {
        return fail(tr("Direction out: %1").arg(reason));
    }
    const std::optional<gp_Dir> up = directionOf(p.up, state, &reason);
    if (!up) {
        return fail(tr("Direction up: %1").arg(reason));
    }
    const gp_Vec y = across(gp_Vec(*up), *out);
    if (y.Magnitude() < kFlat) {
        return fail(tr("Up is the way the wires leave: choose another direction up."));
    }
    BuiltConnection built;
    built.kind = p.kind;
    built.axes = gp_Ax3(*first, *out, gp_Dir(y.Crossed(gp_Vec(*out))));
    built.straight = p.straight;
    built.allowance = p.allowance;
    if (clip) {
        built.largest = p.largest;
        return built;
    }
    if (p.perRow < 1 || p.rows < 1 || pinCount(p) > kMostPins) {
        return fail(tr("One feature has 1 to %1 pins.").arg(kMostPins));
    }
    // What lies between one pin of a row and the next, and between one row and the next.
    gp_Vec along(0, 0, 0), between(0, 0, 0);
    const int n = pinCount(p);
    auto seats = p.seats;
    if (!seats.empty()) {
        const auto rank = [&](const PinSeat& s) {
            if (p.order == PinOrder::Zigzag) return std::pair{s.column, s.row};
            return std::pair{s.row, p.order == PinOrder::Around && s.row % 2 ? -s.column : s.column};
        };
        for (const auto& s : seats) {
            if (s.row < 0 || s.row >= p.rows || s.column < 0 || s.column >= p.perRow ||
                !std::ranges::all_of(s.offset, [](double v) { return std::isfinite(v); }))
                return fail(tr("A measured pin is outside the grid. Find the pins again."));
        }
        std::ranges::sort(seats, {}, rank);
    } else if (n > 1) {
        const std::optional<gp_Pnt> corner = pointOf(p.corner, state, &reason);
        if (!corner) {
            return fail(tr("The pin in the far corner: %1").arg(reason));
        }
        const gp_Vec all(*first, *corner);
        if (all.Magnitude() < kFlat) {
            return fail(tr("Pick the last pin as well: it is where the first one is."));
        }
        if (p.rows == 1) {
            along = all / (p.perRow - 1);
        } else if (p.perRow == 1) {
            between = all / (p.rows - 1);
        } else {
            const gp_Vec row = gp_Vec(built.axes.XDirection()) * all.Dot(gp_Vec(built.axes.XDirection()));
            if (row.Magnitude() < kFlat || across(all, built.axes.XDirection()).Magnitude() < kFlat) {
                return fail(tr("The two pins are in one line. With several rows, pick the first pin and the one in the "
                               "far corner, and see that Up goes from row to row."));
            }
            along = row / (p.perRow - 1);
            between = (all - row) / (p.rows - 1); // rows can lie at different depths
        }
    }
    built.pins.reserve(static_cast<size_t>(n));
    for (int i = 0; i < n; ++i) {
        const PinPlace at = pinPlace(p.order, i, p.perRow, p.rows);
        BuiltPin pin;
        if (static_cast<size_t>(i) < p.pins.size()) {
            const PinData& d = p.pins[static_cast<size_t>(i)];
            pin = {d.number, d.name, d.signal};
        }
        if (pin.number.isEmpty()) {
            pin.number = QString::number(static_cast<long long>(p.firstNumber) + i);
        }
        pin.at = first->Translated(along * at.column + between * at.row);
        pin.row = at.row, pin.column = at.column;
        if (!seats.empty()) {
            const auto& s = seats[size_t(i)];
            pin.at = first->Translated(gp_Vec(s.offset[0], s.offset[1], s.offset[2]));
            pin.row = s.row;
            pin.column = s.column;
        }
        built.pins.push_back(std::move(pin));
    }
    return built;
}

bool namedByFile(const PartModel& m, const PointRef& ref) {
    AxisRef same;
    same.edge = ref.edge;
    same.face = ref.face;
    return namedByFile(m, same);
}

bool namedByFile(const PartModel& m, const AxisRef& ref) {
    const auto from = [](const std::string& name, const Feature& f) { return name.starts_with(namingKey(f.id) + "/"); };
    return std::ranges::any_of(m.features, [&](const Feature& f) {
        return f.type == FeatureType::Import &&
               ((ref.face && from(ref.face->name, f)) || (ref.edge && (from(ref.edge->face1, f) || from(ref.edge->face2, f))));
    });
}

std::optional<Heading> outOf(const PointRef& at, const BuildState& state) {
    std::vector<const kernel::NamedShape*> shapes;
    for (const BuiltBody& b : state.bodies) {
        shapes.push_back(&b.shape);
    }
    Heading h;
    const auto face = [&h](const kernel::NamedShape& shape, const TopoDS_Face& f) {
        h.ref.emplace().face = kernel::referenceTo(shape, f);
        return h;
    };
    // Of the two ways along a round face or edge: the one away from the middle of the body.
    const auto awayFrom = [&](const kernel::NamedShape& shape, const gp_Ax1& axis, const gp_Pnt& from) {
        GProp_GProps props;
        BRepGProp::SurfaceProperties(shape.shape, props);
        h.flip = gp_Vec(props.CentreOfMass(), from).Dot(gp_Vec(axis.Direction())) < -1e-9;
        return h;
    };
    const auto place = resolvePoint(at, state);
    if (!place || shapes.empty()) {
        return std::nullopt;
    }
    if (at.edge) {
        const kernel::ResolvedEdge found = kernel::resolveEdge(shapes, *at.edge);
        if (found.status == kernel::RefStatus::Missing) {
            return std::nullopt;
        }
        const kernel::NamedShape& shape = *shapes[static_cast<size_t>(found.shape)];
        const BRepAdaptor_Curve curve(found.edge);
        const bool round = curve.GetType() == GeomAbs_Circle;
        for (const TopoDS_Face& f : kernel::adjacentFaces(shape.shape, found.edge)) {
            const BRepAdaptor_Surface s(f);
            if (s.GetType() == GeomAbs_Plane && (!round || s.Plane().Axis().IsParallel(curve.Circle().Axis(), 1e-6))) {
                return face(shape, f);
            }
        }
        if (round) {
            h.ref.emplace().edge = *at.edge;
            return awayFrom(shape, curve.Circle().Axis(), *place);
        }
        return std::nullopt;
    }
    if (at.face) {
        const kernel::Resolved found = kernel::resolve(shapes, *at.face);
        if (found.status == kernel::RefStatus::Missing) {
            return std::nullopt;
        }
        h.ref.emplace().face = *at.face;
        if (BRepAdaptor_Surface(found.face).GetType() == GeomAbs_Plane) {
            return h;
        }
        const std::optional<gp_Ax1> axis = resolveAxis(*h.ref, state);
        for (const kernel::NamedShape* shape : shapes) {
            if (axis && !shape->namesOf(found.face).empty()) {
                return awayFrom(*shape, *axis, *place);
            }
        }
    }
    return std::nullopt;
}

bool fix(PointParams& place, const BuildState& state) {
    if (place.kind == PointKind::Coordinates) {
        return true;
    }
    const std::optional<gp_Pnt> at = pointOf(place, state);
    if (at) {
        place = {PointKind::Coordinates, {}, at->X(), at->Y(), at->Z()};
    }
    return at.has_value();
}

bool fix(Heading& heading, const BuildState& state) {
    if (!heading.ref) {
        return true;
    }
    const std::optional<gp_Dir> d = directionOf(heading, state, nullptr);
    if (d) {
        heading = {{}, {d->X(), d->Y(), d->Z()}, false};
    }
    return d.has_value();
}

Heading upFor(const ConnectionParams& p, const BuildState& state) {
    const auto vector = [](const gp_Dir& d) { return Heading{{}, {d.X(), d.Y(), d.Z()}, false}; };
    const std::optional<gp_Dir> out = directionOf(p.out, state, nullptr);
    if (!out) {
        return vector(gp::DY());
    }
    const gp_Dir standard[]{gp::DY(), gp::DZ().Reversed(), gp::DX()};
    const auto usable = [&](const gp_Dir& d) { return across(gp_Vec(d), *out).Magnitude() > 0.1; };
    const auto first = std::ranges::find_if(standard, usable);
    const std::optional<gp_Pnt> a = pointOf(p.at, state), b = pinCount(p) > 1 ? pointOf(p.corner, state) : std::nullopt;
    if (!a || !b) {
        return vector(*first);
    }
    const gp_Vec all = across(gp_Vec(*a, *b), *out);
    if (all.Magnitude() < kFlat) {
        return vector(*first);
    }
    if (p.rows == 1 || p.perRow == 1) { // square to the row, the way that is nearer to a standard up
        gp_Dir up = p.rows == 1 ? out->Crossed(gp_Dir(all)) : gp_Dir(all);
        for (const gp_Dir& d : standard) {
            if (const double same = up.Dot(d); std::abs(same) > 0.1) {
                return vector(same < 0.0 ? up.Reversed() : up);
            }
        }
        return vector(up);
    }
    const gp_Dir* best = &*first;
    double least = std::numeric_limits<double>::max();
    for (const gp_Dir& d : standard) {
        if (!usable(d)) {
            continue;
        }
        const gp_Dir y(across(gp_Vec(d), *out));
        const double rows = std::abs(all.Dot(gp_Vec(y))) / (p.rows - 1);
        const double pins = across(all, y).Magnitude() / (p.perRow - 1);
        if (rows < kFlat || pins < kFlat) {
            continue;
        }
        if (const double uneven = std::abs(std::log(rows / pins)); uneven < least - 1e-9) {
            least = uneven;
            best = &d;
        }
    }
    return vector(*best);
}

} // namespace bl::doc
