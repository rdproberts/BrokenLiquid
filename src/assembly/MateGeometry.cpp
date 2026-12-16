#include "assembly/MateGeometry.h"

#include "doc/Rebuild.h"
#include "doc/ThreadTables.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Sphere.hxx>

#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QObject>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::assembly {
namespace {

using solver::Primitive;
using solver::Vec3;

Vec3 vec(const gp_XYZ& v) { return {v.X(), v.Y(), v.Z()}; }

// The point of the axis closest to `p`: keeps an axis point near the face it came from.
Vec3 onAxis(const gp_Ax1& axis, const gp_Pnt& p) {
    const gp_XYZ d = axis.Direction().XYZ();
    const gp_XYZ o = axis.Location().XYZ();
    return vec(o + d * (p.XYZ() - o).Dot(d));
}

std::vector<const kernel::NamedShape*> shapesOf(const doc::PartModel& part) {
    std::vector<const kernel::NamedShape*> shapes;
    for (const doc::Body& b : part.bodies) {
        if (!b.named.isNull()) {
            shapes.push_back(&b.named);
        }
    }
    return shapes;
}

void faceGeometry(const TopoDS_Face& face, MateGeometry& out) {
    const kernel::FaceSignature signature = kernel::signatureOf(face);
    BRepAdaptor_Surface surface(face);
    Primitive p;
    switch (surface.GetType()) {
    case GeomAbs_Plane: {
        const std::optional<gp_Pln> plane = kernel::planeOfFace(face);
        if (!plane) {
            break;
        }
        p.kind = Primitive::Kind::Plane;
        p.point = vec(signature.centroid.XYZ());
        p.direction = vec(plane->Axis().Direction().XYZ());
        out.primitive = p;
        return;
    }
    case GeomAbs_Cylinder: {
        const gp_Cylinder c = surface.Cylinder();
        p.kind = Primitive::Kind::Cylinder;
        p.point = onAxis(c.Axis(), signature.centroid);
        p.direction = vec(c.Axis().Direction().XYZ());
        p.radius = c.Radius();
        out.primitive = p;
        return;
    }
    case GeomAbs_Cone: {
        const gp_Cone c = surface.Cone();
        p.kind = Primitive::Kind::Cone;
        p.point = onAxis(c.Axis(), signature.centroid);
        p.direction = vec(c.Axis().Direction().XYZ());
        p.radius = c.RefRadius();
        out.primitive = p;
        return;
    }
    case GeomAbs_Sphere: {
        const gp_Sphere s = surface.Sphere();
        p.kind = Primitive::Kind::Sphere;
        p.point = vec(s.Location().XYZ());
        p.radius = s.Radius();
        out.primitive = p;
        return;
    }
    default: break;
    }
    out.why = QObject::tr("Only flat, cylindrical, conical and spherical faces can be mated.");
}

void edgeGeometry(const TopoDS_Edge& edge, MateGeometry& out) {
    BRepAdaptor_Curve curve(edge);
    Primitive p;
    switch (curve.GetType()) {
    case GeomAbs_Line: {
        const gp_Lin line = curve.Line();
        p.kind = Primitive::Kind::Line;
        p.point = vec(curve.Value(0.5 * (curve.FirstParameter() + curve.LastParameter())).XYZ());
        p.direction = vec(line.Direction().XYZ());
        out.primitive = p;
        return;
    }
    case GeomAbs_Circle: {
        const gp_Circ circle = curve.Circle();
        p.kind = Primitive::Kind::Circle;
        p.point = vec(circle.Location().XYZ());
        p.direction = vec(circle.Axis().Direction().XYZ());
        p.radius = circle.Radius();
        out.primitive = p;
        return;
    }
    default: break;
    }
    out.why = QObject::tr("Only straight and circular edges can be mated.");
}

// A name shared by several faces (one cut through two walls) or lost altogether still points at the
// right one when that face looks exactly as it did when it was picked: nothing to warn about.
constexpr double kSame = 1e-6;

QString lost(kernel::RefStatus status, const QString& what) {
    switch (status) {
    case kernel::RefStatus::Ambiguous:
        return QObject::tr("The %1 it is mated to was split; the closest piece was taken.").arg(what);
    case kernel::RefStatus::Repaired:
        return QObject::tr("The %1 it is mated to changed; one that looks the same was taken.").arg(what);
    default: return {};
    }
}

} // namespace

MateGeometry mateGeometry(const MateRef& ref, const doc::PartModel* part) {
    MateGeometry out;
    switch (ref.kind) {
    case MateRef::Kind::Plane: {
        const gp_Ax3 plane = doc::standardPlane(ref.plane);
        Primitive p;
        p.kind = Primitive::Kind::Plane;
        p.point = vec(plane.Location().XYZ());
        p.direction = vec(plane.Direction().XYZ());
        out.primitive = p;
        return out;
    }
    case MateRef::Kind::Origin:
    case MateRef::Kind::Component: {
        Primitive p;
        p.kind = Primitive::Kind::Point;
        out.primitive = p;
        return out;
    }
    case MateRef::Kind::Face:
    case MateRef::Kind::Edge: break;
    }
    if (!part) {
        out.status = kernel::RefStatus::Missing;
        out.why = QObject::tr("The component it is mated to is not loaded.");
        return out;
    }
    const std::vector<const kernel::NamedShape*> shapes = shapesOf(*part);
    if (ref.kind == MateRef::Kind::Face) {
        const kernel::Resolved r = kernel::resolve(shapes, ref.face);
        out.status = r.status;
        if (r.status == kernel::RefStatus::Missing || r.face.IsNull()) {
            out.status = kernel::RefStatus::Missing;
            out.why = QObject::tr("The face it is mated to is gone from the part.");
            return out;
        }
        if (r.status != kernel::RefStatus::Exact &&
            kernel::mismatch(ref.face.signature, kernel::signatureOf(r.face), 1.0) < kSame) {
            out.status = kernel::RefStatus::Exact;
        }
        faceGeometry(r.face, out);
        if (out.primitive && out.why.isEmpty()) {
            out.why = lost(out.status, QObject::tr("face"));
        }
        return out;
    }
    const kernel::ResolvedEdge r = kernel::resolveEdge(shapes, ref.edge);
    out.status = r.status;
    if (r.status == kernel::RefStatus::Missing || r.edge.IsNull()) {
        out.status = kernel::RefStatus::Missing;
        out.why = QObject::tr("The edge it is mated to is gone from the part.");
        return out;
    }
    if (r.status != kernel::RefStatus::Exact &&
        kernel::mismatch(ref.edge.signature, kernel::edgeSignatureOf(r.edge), 1.0) < kSame) {
        out.status = kernel::RefStatus::Exact;
    }
    edgeGeometry(r.edge, out);
    if (out.primitive && out.why.isEmpty()) {
        out.why = lost(out.status, QObject::tr("edge"));
    }
    return out;
}

const MateGeometry& resolvedGeometry(Mate& mate, size_t side, const std::shared_ptr<const doc::PartModel>& part) {
    std::shared_ptr<const ResolvedRef>& kept = mate.resolved.at(side);
    const MateRef& ref = mate.refs.at(side);
    if (!kept || kept->part != part || !(kept->ref == ref)) {
        kept = std::make_shared<const ResolvedRef>(ResolvedRef{ref, part, mateGeometry(ref, part.get())});
    }
    return kept->geometry;
}

std::optional<MateRef> referenceTo(const Component& component, const TopoDS_Shape& sub) {
    if (!component.part || sub.IsNull()) {
        return std::nullopt;
    }
    const TopAbs_ShapeEnum type = sub.ShapeType();
    if (type != TopAbs_FACE && type != TopAbs_EDGE) {
        return std::nullopt;
    }
    for (const kernel::NamedShape* shape : shapesOf(*component.part)) {
        for (TopExp_Explorer it(shape->shape, type); it.More(); it.Next()) {
            if (!it.Current().IsSame(sub)) {
                continue;
            }
            MateRef ref;
            ref.component = component.id;
            if (type == TopAbs_FACE) {
                ref.kind = MateRef::Kind::Face;
                ref.face = kernel::referenceTo(*shape, TopoDS::Face(it.Current()));
            } else {
                ref.kind = MateRef::Kind::Edge;
                ref.edge = kernel::edgeReferenceTo(*shape, TopoDS::Edge(it.Current()));
            }
            return ref;
        }
    }
    return std::nullopt;
}

TopoDS_Shape referencedShape(const MateRef& ref, const doc::PartModel* part) {
    if (!part) {
        return {};
    }
    if (ref.kind == MateRef::Kind::Face) {
        return kernel::resolve(shapesOf(*part), ref.face).face;
    }
    if (ref.kind == MateRef::Kind::Edge) {
        return kernel::resolveEdge(shapesOf(*part), ref.edge).edge;
    }
    return {};
}

std::vector<MateType> matesFor(Primitive::Kind first, Primitive::Kind second) {
    using Kind = Primitive::Kind;
    const auto round = [](Kind k) { return k == Kind::Cylinder || k == Kind::Cone || k == Kind::Circle || k == Kind::Sphere; };
    MateType likely = MateType::Coincident;
    if (round(first) && round(second)) {
        likely = MateType::Concentric;
    } else if ((first == Kind::Plane && (second == Kind::Cylinder || second == Kind::Sphere)) ||
               (second == Kind::Plane && (first == Kind::Cylinder || first == Kind::Sphere))) {
        likely = MateType::Tangent;
    }
    std::vector<MateType> types;
    for (const MateType t : {MateType::Coincident, MateType::Parallel, MateType::Perpendicular, MateType::Tangent,
                             MateType::Concentric, MateType::Distance, MateType::Angle, MateType::Lock, MateType::Gear,
                             MateType::RackPinion, MateType::Screw, MateType::Hinge}) {
        if (solver::supports(t, first, second)) {
            types.insert(t == likely ? types.begin() : types.end(), t);
        }
    }
    return types;
}

std::optional<double> measured(const AssemblyModel& model, const Mate& mate) {
    using Kind = Primitive::Kind;
    std::array<Primitive, 2> g;
    std::array<gp_Trsf, 2> at;
    std::array<gp_Vec, 2> across; // a hinge's directions across its axes, as in the solver (world)
    for (size_t k = 0; k < 2; ++k) {
        const Component* c = model.component(mate.refs[k].component);
        const MateGeometry found = mateGeometry(mate.refs[k], c ? c->part.get() : nullptr);
        if (!found.primitive) {
            return std::nullopt;
        }
        g[k] = *found.primitive;
        if (c) {
            at[k] = c->placement.trsf();
            g[k].point = vec(gp_Pnt(g[k].point.x(), g[k].point.y(), g[k].point.z()).Transformed(at[k]).XYZ());
            g[k].direction = vec(gp_Vec(g[k].direction.x(), g[k].direction.y(), g[k].direction.z()).Transformed(at[k]).XYZ());
        }
    }
    if (mate.type == MateType::Hinge) {
        // From where it was made (`lock`): the first side's direction across, seen by the second.
        const MateGeometry first = mateGeometry(mate.refs[0], model.component(mate.refs[0].component)
                                                                   ? model.component(mate.refs[0].component)->part.get()
                                                                   : nullptr);
        const Vec3 u = first.primitive->direction.unitOrthogonal();
        across[0] = gp_Vec(u.x(), u.y(), u.z());
        across[1] = across[0].Transformed(mate.lock.trsf().Inverted()).Transformed(at[1]);
        across[0].Transform(at[0]);
        const gp_Vec axis(g[0].direction.x(), g[0].direction.y(), g[0].direction.z());
        const gp_Vec x = across[0] - axis * axis.Dot(across[0]);
        return std::atan2(across[1].Dot(axis.Crossed(x)), across[1].Dot(x)) * 180.0 / std::numbers::pi;
    }
    const auto directed = [](Kind k) { return k != Kind::Point && k != Kind::Sphere; };
    if (mate.type == MateType::Angle) {
        if (!directed(g[0].kind) || !directed(g[1].kind)) {
            return std::nullopt;
        }
        const double cosine = std::clamp(g[0].direction.dot(g[1].direction), -1.0, 1.0);
        return std::acos(cosine) * 180.0 / std::numbers::pi;
    }
    if (mate.type != MateType::Distance) {
        return std::nullopt;
    }
    const Vec3 apart = g[1].point - g[0].point;
    for (const Primitive& p : g) {
        if (p.kind == Kind::Plane) {
            return std::abs(apart.dot(p.direction));
        }
    }
    for (const Primitive& p : g) {
        if (directed(p.kind)) {
            return apart.cross(p.direction).norm();
        }
    }
    return apart.norm();
}

void startValues(const AssemblyModel& model, Mate& mate) {
    std::array<double, 2> radius{0.0, 0.0}; // of each side, when it is round
    for (size_t k = 0; k < 2; ++k) {
        const Component* c = model.component(mate.refs[k].component);
        const MateGeometry g = mateGeometry(mate.refs[k], c ? c->part.get() : nullptr);
        if (g.primitive && g.primitive->kind != Primitive::Kind::Line) {
            radius[k] = g.primitive->radius;
        }
    }
    const auto diameter = [](double r) { return r > 1e-9 ? 2.0 * r : 20.0; };
    switch (mate.type) {
    case MateType::Distance:
    case MateType::Angle:
        mate.value = measured(model, mate).value_or(mate.type == MateType::Angle ? 45.0 : 10.0);
        mate.minimum = 0.0;
        mate.maximum = mate.value;
        break;
    case MateType::Gear:
        mate.value = diameter(radius[0]);
        mate.value2 = diameter(radius[1]);
        break;
    case MateType::RackPinion: mate.value = diameter(std::max(radius[0], radius[1])); break;
    case MateType::Screw: {
        const doc::ThreadSpec* thread =
            doc::nearestThreadSpec(doc::ThreadFamily::MetricCoarse, 2.0 * std::max(radius[0], radius[1]), false);
        mate.value = thread ? thread->pitch : 1.0;
        break;
    }
    case MateType::Hinge:
        mate.minimum = -90.0;
        mate.maximum = 90.0;
        break;
    default: break;
    }
}

void lockWhereTheyAre(const AssemblyModel& model, Mate& mate) {
    const auto at = [&model](const MateRef& ref) {
        const Component* c = model.component(ref.component);
        return c ? c->placement.trsf() : gp_Trsf();
    };
    mate.lock = Placement::of(at(mate.refs[0]).Inverted() * at(mate.refs[1]));
}

Extent extentOf(const doc::PartModel& part) {
    Bnd_Box box;
    for (const doc::Body& b : part.bodies) {
        if (!b.shape.IsNull()) {
            BRepBndLib::Add(b.shape, box);
        }
    }
    Extent e;
    if (box.IsVoid()) {
        return e;
    }
    double x0 = 0, y0 = 0, z0 = 0, x1 = 0, y1 = 0, z1 = 0;
    box.Get(x0, y0, z0, x1, y1, z1);
    e.middle = Vec3(0.5 * (x0 + x1), 0.5 * (y0 + y1), 0.5 * (z0 + z1));
    e.size = std::max(0.5 * std::sqrt((x1 - x0) * (x1 - x0) + (y1 - y0) * (y1 - y0) + (z1 - z0) * (z1 - z0)), 1.0);
    return e;
}

} // namespace bl::assembly
