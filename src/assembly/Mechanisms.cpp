#include "assembly/Mechanisms.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <GCPnts_QuasiUniformDeflection.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <QObject>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <algorithm>
#include <cmath>
#include <gp_Cylinder.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pln.hxx>
#include <gp_Trsf.hxx>
#include <memory>
#include <numbers>
#include <vector>

namespace bl::assembly {
namespace {

using solver::Primitive;
using solver::Vec3;
using Neighbours =
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher>;

constexpr double kParallel = 1e-6; // of unit directions

Vec3 vec(const gp_XYZ& p) {
    return Vec3(p.X(), p.Y(), p.Z());
}

// The faces sharing an edge with `face`.
std::vector<TopoDS_Face> neighboursOf(const Neighbours& map, const TopoDS_Face& face) {
    std::vector<TopoDS_Face> out;
    for (TopExp_Explorer e(face, TopAbs_EDGE); e.More(); e.Next()) {
        const int i = map.FindIndex(e.Current());
        if (i == 0) {
            continue;
        }
        for (const TopoDS_Shape& f : map.FindFromIndex(i)) {
            if (!f.IsSame(face) && std::none_of(out.begin(), out.end(),
                                                [&f](const TopoDS_Face& known) { return known.IsSame(f); })) {
                out.push_back(TopoDS::Face(f));
            }
        }
    }
    return out;
}

gp_Pnt middleOf(const TopoDS_Face& face) {
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    return props.CentreOfMass();
}

// --- Slots ------------------------------------------------------------------------------------------

std::optional<gp_Cylinder> cylinderOf(const TopoDS_Face& f) {
    const BRepAdaptor_Surface s(f);
    return s.GetType() == GeomAbs_Cylinder ? std::optional(s.Cylinder()) : std::nullopt;
}

// Two round ends of one slot: as wide, side by side, apart.
bool pairedEnds(const gp_Cylinder& a, const gp_Cylinder& b) {
    if (std::abs(a.Radius() - b.Radius()) > 1e-6 ||
        !a.Axis().Direction().IsParallel(b.Axis().Direction(), kParallel)) {
        return false;
    }
    const gp_Vec apart(a.Location(), b.Location());
    const gp_Vec along(a.Axis().Direction());
    return (apart - along * apart.Dot(along)).Magnitude() > 1e-6;
}

Primitive slotBetween(const gp_Cylinder& a, const gp_Cylinder& b) {
    const gp_Dir axis = a.Axis().Direction();
    const gp_XYZ p1 = a.Location().XYZ();
    gp_XYZ p2 = b.Location().XYZ();
    p2 -= axis.XYZ() * (p2 - p1).Dot(axis.XYZ()); // across from the first end's centre
    Primitive p;
    p.kind = Primitive::Kind::Slot;
    p.point = vec(p1);
    p.direction = vec(axis.XYZ());
    p.radius = a.Radius();
    p.end = vec(p2);
    return p;
}

// --- Cams -------------------------------------------------------------------------------------------

// The direction a face runs along, when it is drawn out straight: a round face's axis or the
// direction a face was drawn out in. Flat faces have many: nullopt.
std::optional<gp_Dir> runsAlong(const TopoDS_Face& f) {
    const BRepAdaptor_Surface s(f);
    switch (s.GetType()) {
    case GeomAbs_Cylinder:
        return s.Cylinder().Axis().Direction();
    case GeomAbs_SurfaceOfExtrusion:
        return s.Direction();
    default:
        return std::nullopt;
    }
}

bool runsAlong(const TopoDS_Face& f, const gp_Dir& d) {
    const BRepAdaptor_Surface s(f);
    switch (s.GetType()) {
    case GeomAbs_Plane:
        return std::abs(s.Plane().Axis().Direction().Dot(d)) < kParallel;
    case GeomAbs_Cylinder:
        return s.Cylinder().Axis().Direction().IsParallel(d, kParallel);
    case GeomAbs_SurfaceOfExtrusion:
        return s.Direction().IsParallel(d, kParallel);
    default:
        return false;
    }
}

// The direction a cam with only flat faces round it was drawn out in: along a straight edge of `face`
// to a face beside it. Of several, the one a round hole runs along (its shaft's), then the one it is
// thinnest in.
std::optional<gp_Dir> flatCam(const TopoDS_Shape& solid, const TopoDS_Face& face) {
    if (BRepAdaptor_Surface(face).GetType() != GeomAbs_Plane) {
        return std::nullopt;
    }
    std::vector<gp_Dir> holes;
    for (TopExp_Explorer f(solid, TopAbs_FACE); f.More(); f.Next()) {
        if (const std::optional<gp_Cylinder> c = cylinderOf(TopoDS::Face(f.Current()))) {
            holes.push_back(c->Axis().Direction());
        }
    }
    std::optional<gp_Dir> best;
    double least = 0.0;
    for (TopExp_Explorer e(face, TopAbs_EDGE); e.More(); e.Next()) {
        const BRepAdaptor_Curve curve(TopoDS::Edge(e.Current()));
        if (curve.GetType() != GeomAbs_Line) {
            continue;
        }
        const gp_Dir d = curve.Line().Direction();
        gp_Trsf turn;
        turn.SetTransformation(gp_Ax3(gp_Pnt(), d));
        Bnd_Box box;
        BRepBndLib::AddOptimal(solid.Moved(TopLoc_Location(turn)), box, false, false);
        double thick = box.CornerMax().Z() - box.CornerMin().Z();
        if (std::ranges::none_of(holes, [&d](const gp_Dir& h) { return h.IsParallel(d, kParallel); })) {
            thick += 1e6;
        }
        if (!best || thick < least - 1e-9) {
            best = d;
            least = thick;
        }
    }
    return best;
}

} // namespace

std::optional<Primitive> slotOf(const TopoDS_Shape& solid, const TopoDS_Face& face, QString* why) {
    Neighbours map;
    TopExp::MapShapesAndAncestors(solid, TopAbs_EDGE, TopAbs_FACE, map);
    const BRepAdaptor_Surface surface(face);
    if (const std::optional<gp_Cylinder> end = cylinderOf(face)) {
        // A round end: across a flat side to the other.
        for (const TopoDS_Face& side : neighboursOf(map, face)) {
            const BRepAdaptor_Surface s(side);
            if (s.GetType() != GeomAbs_Plane ||
                std::abs(s.Plane().Axis().Direction().Dot(end->Axis().Direction())) > kParallel) {
                continue;
            }
            for (const TopoDS_Face& other : neighboursOf(map, side)) {
                const std::optional<gp_Cylinder> c = other.IsSame(face) ? std::nullopt : cylinderOf(other);
                if (c && pairedEnds(*end, *c)) {
                    return slotBetween(*end, *c);
                }
            }
        }
    } else if (surface.GetType() == GeomAbs_Plane) {
        // A flat side: between its round ends.
        std::vector<gp_Cylinder> ends;
        for (const TopoDS_Face& n : neighboursOf(map, face)) {
            if (const std::optional<gp_Cylinder> c = cylinderOf(n);
                c && std::abs(c->Axis().Direction().Dot(surface.Plane().Axis().Direction())) < kParallel) {
                ends.push_back(*c);
            }
        }
        for (size_t i = 0; i < ends.size(); ++i) {
            for (size_t j = i + 1; j < ends.size(); ++j) {
                if (pairedEnds(ends[i], ends[j])) {
                    return slotBetween(ends[i], ends[j]);
                }
            }
        }
    }
    if (why) {
        *why = QObject::tr("This is not a face of a straight slot with round ends.");
    }
    return std::nullopt;
}

std::optional<Primitive> camOf(const TopoDS_Shape& solid, const TopoDS_Face& face, QString* why) {
    const auto refuse = [why](const QString& because) {
        if (why) {
            *why = because;
        }
        return std::nullopt;
    };
    Neighbours map;
    TopExp::MapShapesAndAncestors(solid, TopAbs_EDGE, TopAbs_FACE, map);
    // The direction it runs along: its own, or that of a face next to it (a flat face of a cam).
    std::optional<gp_Dir> along = runsAlong(face);
    if (!along) {
        for (const TopoDS_Face& n : neighboursOf(map, face)) {
            if (const std::optional<gp_Dir> d = runsAlong(n); d && runsAlong(face, *d)) {
                along = d;
                break;
            }
        }
    }
    if (!along) {
        along = flatCam(solid, face);
    }
    if (!along) {
        return refuse(
            QObject::tr("A cam's faces run straight along one direction, as an extruded outline's do."));
    }
    // The faces round it that run along the same direction.
    std::vector<TopoDS_Face> round{face};
    for (size_t i = 0; i < round.size(); ++i) {
        for (const TopoDS_Face& n : neighboursOf(map, round[i])) {
            if (runsAlong(n, *along) && std::none_of(round.begin(), round.end(),
                                                     [&n](const TopoDS_Face& f) { return f.IsSame(n); })) {
                round.push_back(n);
            }
        }
    }
    TopoDS_Compound faces;
    BRep_Builder builder;
    builder.MakeCompound(faces);
    for (const TopoDS_Face& f : round) {
        builder.Add(faces, f);
    }
    const gp_Pnt middle = middleOf(face);
    BRepAlgoAPI_Section section(faces, gp_Pln(middle, *along));
    section.Build();
    if (!section.IsDone()) {
        return refuse(QObject::tr("The cam's outline could not be found."));
    }

    auto profile = std::make_shared<solver::Profile>();
    const gp_Ax3 frame(middle, *along);
    profile->origin = vec(middle.XYZ());
    profile->direction = vec(along->XYZ());
    profile->x = vec(frame.XDirection().XYZ());
    profile->y = vec(frame.YDirection().XYZ());
    const auto flat = [&](const gp_Pnt& p) {
        const Vec3 r = vec(p.XYZ()) - profile->origin;
        return Eigen::Vector2d(r.dot(profile->x), r.dot(profile->y));
    };
    BRepClass3d_SolidClassifier inside(solid);
    const auto material = [&](const Eigen::Vector2d& q) {
        const Vec3 at = profile->origin + q.x() * profile->x + q.y() * profile->y;
        inside.Perform(gp_Pnt(at.x(), at.y(), at.z()), 1e-7);
        return inside.State() == TopAbs_IN;
    };
    constexpr double kProbe = 1e-3; // how far off an edge to look for the material
    for (TopExp_Explorer e(section.Shape(), TopAbs_EDGE); e.More(); e.Next()) {
        const BRepAdaptor_Curve curve(TopoDS::Edge(e.Current()));
        const double first = curve.FirstParameter(), last = curve.LastParameter();
        if (curve.GetType() == GeomAbs_Circle) {
            // An arc, kept exact: anticlockwise across the outline from one end through its middle.
            solver::Profile::Piece arc;
            arc.round = true;
            arc.centre = flat(curve.Circle().Location());
            arc.radius = curve.Circle().Radius();
            const auto angle = [&](double u) {
                const Eigen::Vector2d r = flat(curve.Value(u)) - arc.centre;
                return std::atan2(r.y(), r.x());
            };
            const double whole = 2.0 * std::numbers::pi;
            if (last - first > whole - 1e-9) {
                arc.sweep = whole;
            } else {
                arc.start = angle(first);
                arc.sweep = std::fmod(angle(last) - arc.start + 2.0 * whole, whole);
                if (std::fmod(angle(0.5 * (first + last)) - arc.start + 2.0 * whole, whole) > arc.sweep) {
                    arc.start = angle(last); // it runs clockwise across the outline
                    arc.sweep = whole - arc.sweep;
                }
            }
            const double halfway = arc.start + 0.5 * arc.sweep;
            const Eigen::Vector2d out(std::cos(halfway), std::sin(halfway));
            arc.away = material(arc.centre + (arc.radius + kProbe) * out) ? -1.0 : 1.0;
            profile->pieces.push_back(arc);
            continue;
        }
        std::vector<Eigen::Vector2d> points;
        if (curve.GetType() == GeomAbs_Line) {
            points = {flat(curve.Value(first)), flat(curve.Value(last))};
        } else {
            const GCPnts_QuasiUniformDeflection sample(curve, 1e-4);
            if (!sample.IsDone()) {
                continue;
            }
            for (int i = 1; i <= sample.NbPoints(); ++i) {
                points.push_back(flat(sample.Value(i)));
            }
        }
        if (points.size() < 2) {
            continue;
        }
        // Which side of the edge the material is on, from a point just off its middle.
        const size_t m = points.size() / 2 - (points.size() % 2 == 0 ? 1 : 0);
        const Eigen::Vector2d piece = points[m + 1] - points[m];
        const Eigen::Vector2d left = Eigen::Vector2d(-piece.y(), piece.x()).normalized();
        const double away = material(0.5 * (points[m] + points[m + 1]) + kProbe * left)
                                ? -1.0
                                : 1.0; // outward: left, or right
        for (size_t i = 0; i + 1 < points.size(); ++i) {
            const Eigen::Vector2d d = points[i + 1] - points[i];
            if (d.norm() < 1e-12) {
                continue;
            }
            solver::Profile::Piece straight;
            straight.from = points[i];
            straight.to = points[i + 1];
            straight.outward = away * Eigen::Vector2d(-d.y(), d.x()).normalized();
            profile->pieces.push_back(straight);
        }
    }
    if (profile->pieces.empty()) {
        return refuse(QObject::tr("The cam's outline could not be found."));
    }
    Primitive p;
    p.kind = Primitive::Kind::Cam;
    p.point = profile->origin;
    p.direction = profile->direction;
    p.profile = std::move(profile);
    return p;
}

} // namespace bl::assembly
