#include "assembly/MateGeometry.h"

#include "doc/Rebuild.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <gp_Circ.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>
#include <gp_Lin.hxx>
#include <gp_Sphere.hxx>

#include <QObject>

#include <cmath>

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
        faceGeometry(r.face, out);
        if (out.primitive && out.why.isEmpty()) {
            out.why = lost(r.status, QObject::tr("face"));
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
    edgeGeometry(r.edge, out);
    if (out.primitive && out.why.isEmpty()) {
        out.why = lost(r.status, QObject::tr("edge"));
    }
    return out;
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
