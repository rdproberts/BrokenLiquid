#include "assembly/MateGeometry.h"

#include "assembly/SubAssembly.h"

#include "doc/Rebuild.h"
#include "assembly/Mechanisms.h"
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

void faceGeometry(const kernel::Resolved& found, MateGeometry& out) {
    const TopoDS_Face& face = found.face;
    const kernel::FaceSignature signature = kernel::signatureOf(face);
    BRepAdaptor_Surface surface(face);
    Primitive p;
    switch (surface.GetType()) {
    case GeomAbs_Plane: {
        const std::optional<gp_Pln> plane = kernel::planeOfFace(found);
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
    case GeomAbs_SurfaceOfExtrusion: {
        // Drawn out from an outline: a face of a cam, mated as one.
        p.kind = Primitive::Kind::Cam;
        p.point = vec(signature.centroid.XYZ());
        p.direction = vec(surface.Direction().XYZ());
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

// The axes of a coordinate system or a connection point.
std::optional<gp_Ax3> frameOf(const doc::PartModel& part, const QUuid& feature) {
    const auto find = [&](const auto& list) -> std::optional<gp_Ax3> {
        const auto at = std::ranges::find(list, feature, [](const auto& item) { return item.id; });
        return at == list.end() ? std::nullopt : std::optional(at->axes);
    };
    const auto axes = find(part.csystems);
    return axes ? axes : find(part.connections);
}

} // namespace

std::optional<gp_Ax3> datumAxes(const doc::PartModel& part, const doc::DatumRef& ref) {
    if (ref.element == "point") {
        for (const auto& p : part.points) {
            if (p.id == ref.feature) {
                return gp_Ax3(p.point, gp::DZ(), gp::DX());
            }
        }
        return {};
    }
    if (const auto axes = frameOf(part, ref.feature)) {
        const gp_Ax3& a = *axes;
        if (ref.element == "frame" || ref.element == "origin" || ref.element == "z" || ref.element == "xy") {
            return a;
        }
        if (ref.element == "x" || ref.element == "yz") {
            return gp_Ax3(a.Location(), a.XDirection(), a.YDirection());
        }
        if (ref.element == "y" || ref.element == "zx") {
            return gp_Ax3(a.Location(), a.YDirection(), a.Direction());
        }
    }
    return {};
}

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
    case MateRef::Kind::Datum: {
        const auto axes = part ? datumAxes(*part, flatDatum(ref)) : std::nullopt;
        if (!axes) {
            out.status = kernel::RefStatus::Missing;
            out.why = QObject::tr("The point or coordinate system is missing. Pick another reference.");
            return out;
        }
        Primitive p;
        p.point = vec(axes->Location().XYZ());
        p.direction = vec(axes->Direction().XYZ());
        p.xAxis = vec(axes->XDirection().XYZ());
        const auto& element = ref.datum.element;
        if (element == "frame") {
            p.kind = Primitive::Kind::Frame;
        } else if (element == "point" || element == "origin") {
            p.kind = Primitive::Kind::Point;
        } else {
            p.kind = element.size() == 1 ? Primitive::Kind::Line : Primitive::Kind::Plane;
        }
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
            const auto role = kernel::boardRole(ref.face.name);
            // The board of a design calls its parts by their ids, which tell nobody anything.
            const bool isId = !QUuid::fromString(QString::fromStdString(role.substr(0, 36))).isNull();
            out.why = role.empty() ? QObject::tr("The face it is mated to is gone from the part.")
                      : isId       ? QObject::tr("The part it is mated to is no longer on the board, or has another body. Pick a new face.")
                                   : QObject::tr("The board no longer has the face %1. Pick a new face.")
                                         .arg(QString::fromStdString(role));
            return out;
        }
        if (r.status != kernel::RefStatus::Exact &&
            kernel::mismatch(ref.face, r.face, 1.0) < kSame) {
            out.status = kernel::RefStatus::Exact;
        }
        faceGeometry(r, out);
        if (out.primitive && out.why.isEmpty()) {
            out.why = lost(out.status, QObject::tr("face"));
        }
        return out;
    }
    const kernel::ResolvedEdge r = kernel::resolveEdge(shapes, ref.edge);
    out.status = r.status;
    if (r.status == kernel::RefStatus::Missing || r.edge.IsNull()) {
        out.status = kernel::RefStatus::Missing;
        const auto a = kernel::boardRole(ref.edge.face1), b = kernel::boardRole(ref.edge.face2);
        const bool isId = !QUuid::fromString(QString::fromStdString(a.substr(0, 36))).isNull();
        out.why = a.empty() && b.empty() ? QObject::tr("The edge it is mated to is gone from the part.")
                  : isId                 ? QObject::tr("The part it is mated to is no longer on the board, or has another body. Pick a new edge.")
                                         : QObject::tr("The board edge between %1 and %2 is gone. Pick a new edge.")
                                               .arg(QString::fromStdString(a), QString::fromStdString(b));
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

MateGeometry mechanismGeometry(const MateRef& ref, const doc::PartModel* part, MateType type) {
    MateGeometry out;
    const TopoDS_Shape face = ref.kind == MateRef::Kind::Face ? referencedShape(ref, part) : TopoDS_Shape();
    if (face.IsNull()) {
        out.why = type == MateType::Slot ? QObject::tr("Pick a face of the slot.") : QObject::tr("Pick a face of the cam.");
        return out;
    }
    for (const kernel::NamedShape* shape : shapesOf(*part)) {
        for (TopExp_Explorer it(shape->shape, TopAbs_FACE); it.More(); it.Next()) {
            if (it.Current().IsSame(face)) {
                out.primitive = type == MateType::Slot ? slotOf(shape->shape, TopoDS::Face(face), &out.why)
                                                       : camOf(shape->shape, TopoDS::Face(face), &out.why);
                return out;
            }
        }
    }
    return out;
}

const MateGeometry& resolvedMechanism(Mate& mate, size_t side, const std::shared_ptr<const doc::PartModel>& part) {
    resolvedGeometry(mate, side, part);
    const ResolvedRef& kept = *mate.resolved.at(side);
    std::optional<MateGeometry>& found = mate.type == MateType::Slot ? kept.slot : kept.cam;
    if (!found) {
        found = mechanismGeometry(kept.ref, part.get(), mate.type);
    }
    return *found;
}

namespace {

bool followerKind(Primitive::Kind k) {
    return k == Primitive::Kind::Point || k == Primitive::Kind::Sphere || k == Primitive::Kind::Circle ||
           k == Primitive::Kind::Cylinder;
}

} // namespace

int mechanismSide(MateType type, const std::array<const MateGeometry*, 2>& plain, const std::array<const MateGeometry*, 2>& as) {
    const std::array<bool, 2> is{as[0]->primitive.has_value(), as[1]->primitive.has_value()};
    if (!is[0] || !is[1]) {
        return is[0] ? 0 : is[1] ? 1 : -1;
    }
    // Both could be: a slot's flat side cannot be its pin, and a cam's face that cannot follow it is
    // the cam. Otherwise the slot is the second, the cam the first.
    const auto kind = [&plain](int k) { return plain[k]->primitive ? std::optional(plain[k]->primitive->kind) : std::nullopt; };
    for (const int k : {0, 1}) {
        const std::optional<Primitive::Kind> other = kind(1 - k);
        if (type == MateType::Slot && kind(k) == Primitive::Kind::Plane && other != Primitive::Kind::Plane) {
            return k;
        }
        if (type == MateType::Cam && !(kind(k) && followerKind(*kind(k))) && other && followerKind(*other)) {
            return k;
        }
    }
    return type == MateType::Slot ? 1 : 0;
}

std::vector<MateType> matesFor(const AssemblyModel& model, const MateRef& first, const MateRef& second) {
    std::array<MateGeometry, 2> plain;
    const std::array<const MateRef*, 2> refs{&first, &second};
    for (size_t k = 0; k < 2; ++k) {
        const Component* c = model.component(refs[k]->component);
        plain[k] = mateGeometry(*refs[k], c ? c->part.get() : nullptr);
        if (!plain[k].primitive) {
            return {};
        }
    }
    std::vector<MateType> types = matesFor(plain[0].primitive->kind, plain[1].primitive->kind);
    std::erase(types, MateType::Cam); // offered below only when one side's faces make a cam
    for (const MateType type : {MateType::Slot, MateType::Cam}) {
        std::array<MateGeometry, 2> as;
        for (size_t k = 0; k < 2; ++k) {
            const Component* c = model.component(refs[k]->component);
            as[k] = mechanismGeometry(*refs[k], c ? c->part.get() : nullptr, type);
        }
        const int side = mechanismSide(type, {&plain[0], &plain[1]}, {&as[0], &as[1]});
        // A round face is a cam only when it is part of an outline: two round faces are concentric or tangent.
        const bool round = side >= 0 && type == MateType::Cam && plain[side].primitive->kind == Primitive::Kind::Cylinder &&
                           as[side].primitive->profile->pieces.size() == 1;
        if (side >= 0 && !round && solver::supports(type, as[side].primitive->kind, plain[1 - side].primitive->kind)) {
            // First when nothing else fits these faces, or the slot or cam is picked by a face only it has.
            const bool only = types.empty() || plain[side].primitive->kind == Primitive::Kind::Cam;
            types.insert(only ? types.begin() : types.end(), type);
        }
    }
    return types;
}

namespace {
// The face or edge `sub` of `from` in `to`, the same bodies with some of them elsewhere; null: it is not in `from`.
TopoDS_Shape sameIn(const doc::PartModel& from, const doc::PartModel& to, const TopoDS_Shape& sub) {
    const auto now = shapesOf(from), then = shapesOf(to);
    for (size_t b = 0; now.size() == then.size() && b < now.size(); ++b) {
        if (!now[b]->shape.IsPartner(then[b]->shape)) {
            continue;
        }
        TopExp_Explorer same(then[b]->shape, sub.ShapeType());
        for (TopExp_Explorer it(now[b]->shape, sub.ShapeType()); it.More(); it.Next(), same.Next()) {
            if (it.Current().IsSame(sub)) {
                return same.Current();
            }
        }
    }
    return {};
}
} // namespace

std::optional<MateRef> referenceTo(const Component& component, const TopoDS_Shape& sub) {
    if (!component.part || sub.IsNull()) {
        return std::nullopt;
    }
    const TopAbs_ShapeEnum type = sub.ShapeType();
    if (type != TopAbs_FACE && type != TopAbs_EDGE) {
        return std::nullopt;
    }
    // Of a sub-assembly the reference is to it as its file has it, wherever its parts are now and are shown.
    TopoDS_Shape wanted = sub;
    const doc::PartModel* part = component.part.get();
    if (component.apart) {
        if (const TopoDS_Shape together = sameIn(*component.apart->part, *part, wanted); !together.IsNull()) {
            wanted = together;
        }
    }
    if (component.flexible && component.opened && component.opened != component.part) {
        if (const TopoDS_Shape then = sameIn(*part, *component.opened, wanted); !then.IsNull()) {
            wanted = then;
            part = component.opened.get();
        }
    }
    for (const kernel::NamedShape* shape : shapesOf(*part)) {
        for (TopExp_Explorer it(shape->shape, type); it.More(); it.Next()) {
            if (!it.Current().IsSame(wanted)) {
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
                             MateType::RackPinion, MateType::Screw, MateType::Hinge, MateType::Slot, MateType::Cam}) {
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
        const SidePlace side = placeOf(model, mate.refs[k]);
        const MateGeometry found = mateGeometry(mate.refs[k], side.part.get());
        if (!found.primitive) {
            return std::nullopt;
        }
        g[k] = *found.primitive;
        if (side.part) {
            at[k] = side.at;
            g[k].point = vec(gp_Pnt(g[k].point.x(), g[k].point.y(), g[k].point.z()).Transformed(at[k]).XYZ());
            g[k].direction = vec(gp_Vec(g[k].direction.x(), g[k].direction.y(), g[k].direction.z()).Transformed(at[k]).XYZ());
        }
    }
    if (mate.type == MateType::Hinge) {
        // From where it was made (`lock`): the first side's direction across, seen by the second.
        const MateGeometry first = mateGeometry(mate.refs[0], placeOf(model, mate.refs[0]).part.get());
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
    mate.lock = Placement::of(placeOf(model, mate.refs[0]).at.Inverted() * placeOf(model, mate.refs[1]).at);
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
