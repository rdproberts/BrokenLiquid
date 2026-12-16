#include "kernel/Primitives.h"

#include "kernel/Features.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepLib.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <Geom2d_Line.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Circ.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::kernel {

std::span<const PrimitiveDimension> primitiveDimensions(PrimitiveKind kind) {
    using S = PrimitiveSizes;
    static constexpr PrimitiveDimension box[] = {
        {"Width", "Width", &S::width}, {"Depth", "Depth", &S::depth}, {"Height", "Height", &S::height}};
    static constexpr PrimitiveDimension cylinder[] = {
        {"Diameter", "Diameter", &S::diameter}, {"Height", "Height", &S::height}};
    static constexpr PrimitiveDimension cone[] = {{"BottomDiameter", "Bottom diameter", &S::bottomDiameter},
                                                   {"TopDiameter", "Top diameter", &S::topDiameter, true},
                                                   {"Height", "Height", &S::height}};
    static constexpr PrimitiveDimension torus[] = {
        {"RingDiameter", "Ring diameter", &S::ringDiameter},
        {"TubeDiameter", "Tube diameter", &S::tubeDiameter}};
    static constexpr PrimitiveDimension spring[] = {{"CoilDiameter", "Coil diameter", &S::coilDiameter},
                                                     {"WireDiameter", "Wire diameter", &S::wireDiameter},
                                                     {"Pitch", "Pitch", &S::pitch},
                                                     {"Turns", "Turns", &S::turns}};
    static constexpr PrimitiveDimension pipe[] = {
        {"OuterDiameter", "Outer diameter", &S::outerDiameter}, {"Wall", "Wall thickness", &S::wall, true}};
    switch (kind) {
    case PrimitiveKind::Box: return box;
    case PrimitiveKind::Cylinder: return cylinder;
    case PrimitiveKind::Sphere: return {cylinder, 1};
    case PrimitiveKind::Cone: return cone;
    case PrimitiveKind::Torus: return torus;
    case PrimitiveKind::Spring: return spring;
    case PrimitiveKind::Pipe: return pipe;
    }
    return {};
}

namespace {

// Neighbouring turns come closest a little before a full turn. The distance between two
// points an angle u apart has its minimum where r² sin(u) + rise² u changes sign.
bool turnsTouch(const PrimitiveSizes& p) {
    const double radius = p.coilDiameter / 2;
    const double rise = p.pitch / (2 * std::numbers::pi);
    double lo = 1.5 * std::numbers::pi, hi = 2 * std::numbers::pi;
    if (p.turns < 0.75 || rise * rise * lo >= radius * radius) {
        return false;
    }
    for (int i = 0; i < 40; ++i) {
        const double u = (lo + hi) / 2;
        if (radius * radius * std::sin(u) + rise * rise * u < 0) {
            lo = u;
        } else {
            hi = u;
        }
    }
    const double u = std::min(hi, p.turns * 2 * std::numbers::pi);
    return std::hypot(p.coilDiameter * std::sin(u / 2), rise * u) <= p.wireDiameter;
}

// Unroll the cylinder and the helix is a straight line. The sign of its run round the
// cylinder gives the hand, while both hands rise along the axis.
TopoDS_Wire helix(const PrimitiveSizes& p, const gp_Ax2& frame) {
    Handle(Geom_CylindricalSurface) cylinder = new Geom_CylindricalSurface(gp_Ax3(frame), p.coilDiameter / 2);
    const double run = (p.leftHand ? -2 : 2) * std::numbers::pi;
    Handle(Geom2d_Line) line = new Geom2d_Line(gp_Pnt2d(0, 0), gp_Dir2d(run, p.pitch));
    // Keep the number of turns on one surface small. Long, oscillating surfaces can
    // exhaust the sweep's approximation budget and give inaccurate mass properties.
    // The first and last stretches always have their own names, even on a short spring.
    const int spans = std::max(2, static_cast<int>(std::ceil(p.turns / 8)));
    const double step = p.turns * std::hypot(run, p.pitch) / spans;
    BRepBuilderAPI_MakeWire wire;
    for (int i = 0; i < spans; ++i) {
        const TopoDS_Edge edge = BRepBuilderAPI_MakeEdge(line, cylinder, i * step, (i + 1) * step);
        if (!BRepLib::BuildCurve3d(edge, 1e-7, GeomAbs_C1, 14, 110)) {
            return {};
        }
        wire.Add(edge);
        if (!wire.IsDone()) {
            return {};
        }
    }
    return wire.Wire();
}

// The only flat faces of a solid of revolution are its ends. A pointed cone has just one.
void nameRound(NamedShape& result, const gp_Ax2& frame, const std::string& key) {
    for (TopExp_Explorer it(result.shape, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face face = TopoDS::Face(it.Current());
        const auto plane = planeOfFace(face);
        const char* role = !plane ? "/Side" : plane->Axis().Direction().Dot(frame.Direction()) > 0
                                                  ? "/EndCap"
                                                  : "/StartCap";
        result.add(face, key + role);
    }
}

} // namespace

std::string primitiveSizeError(const PrimitiveSizes& p) {
    for (const auto& dim : primitiveDimensions(p.kind)) {
        const double size = p.*dim.value;
        if (dim.allowZero && size == 0) {
            continue;
        }
        if (!std::isfinite(size) || size < 0 || (!dim.allowZero && size == 0)) {
            return std::string(dim.label) + (dim.allowZero ? " must be zero or more." : " must be positive.");
        }
        if (size <= 1e-6) {
            return std::string(dim.label) + " is too small to model.";
        }
        if (size > kModelLimit) {
            return "The size exceeds the largest model (1 km).";
        }
    }
    if (p.kind == PrimitiveKind::Torus && p.tubeDiameter >= p.ringDiameter) {
        return "The tube diameter must be smaller than the ring diameter.";
    }
    if (p.kind == PrimitiveKind::Spring) {
        if (p.wireDiameter >= p.coilDiameter) {
            return "The wire diameter must be smaller than the coil diameter.";
        }
        if (p.turns > 1000 || p.pitch * p.turns > kModelLimit) {
            return "Use at most 1000 turns and a spring height of at most 1 km.";
        }
        if (turnsTouch(p)) {
            return "The turns touch. Increase the pitch or reduce the wire diameter.";
        }
    }
    if (p.kind == PrimitiveKind::Pipe && p.wall >= p.outerDiameter / 2) {
        return "The wall must be thinner than half the outer diameter.";
    }
    return {};
}

NamedShape primitive(const PrimitiveSizes& p, const gp_Ax2& frame, const TopoDS_Wire& path,
                     const std::string& feature, std::string* error, bool coiled) {
    const auto fail = [error](const std::string& why) {
        if (error) {
            *error = why;
        }
        return NamedShape{};
    };
    if (const auto why = primitiveSizeError(p); !why.empty()) {
        return fail(why);
    }
    NamedShape result;
    try {
        switch (p.kind) {
        case PrimitiveKind::Box: {
            gp_Ax2 corner = frame;
            corner.Translate(gp_Vec(frame.XDirection()) * (-p.width / 2) +
                             gp_Vec(frame.YDirection()) * (-p.depth / 2));
            BRepPrimAPI_MakeBox box(corner, p.width, p.depth, p.height);
            result.shape = box.Shape();
            result.add(box.BottomFace(), feature + "/StartCap");
            result.add(box.TopFace(), feature + "/EndCap");
            result.add(box.LeftFace(), feature + "/Left");
            result.add(box.RightFace(), feature + "/Right");
            result.add(box.FrontFace(), feature + "/Front");
            result.add(box.BackFace(), feature + "/Back");
            orientAsInShape(result);
            return result;
        }
        case PrimitiveKind::Cylinder:
            result.shape = BRepPrimAPI_MakeCylinder(frame, p.diameter / 2, p.height).Shape();
            break;
        case PrimitiveKind::Sphere:
            result.shape = BRepPrimAPI_MakeSphere(frame, p.diameter / 2).Shape();
            break;
        case PrimitiveKind::Cone:
            if (std::abs(p.bottomDiameter - p.topDiameter) < 1e-6) {
                result.shape = BRepPrimAPI_MakeCylinder(frame, p.bottomDiameter / 2, p.height).Shape();
            } else {
                result.shape =
                    BRepPrimAPI_MakeCone(frame, p.bottomDiameter / 2, p.topDiameter / 2, p.height).Shape();
            }
            break;
        case PrimitiveKind::Torus:
            result.shape = BRepPrimAPI_MakeTorus(frame, p.ringDiameter / 2, p.tubeDiameter / 2).Shape();
            break;
        case PrimitiveKind::Spring: {
            const TopoDS_Wire spine = helix(p, frame);
            if (spine.IsNull()) {
                return fail("The coil could not be built. Try fewer turns.");
            }
            return roundSweep(spine, p.wireDiameter / 2, feature, "Wire", error, true);
        }
        case PrimitiveKind::Pipe: {
            if (path.IsNull()) {
                return fail("Choose a path sketch or connected edges.");
            }
            for (TopExp_Explorer it(path, TopAbs_EDGE); it.More(); it.Next()) {
                const BRepAdaptor_Curve curve(TopoDS::Edge(it.Current()));
                if (curve.GetType() == GeomAbs_Circle && curve.Circle().Radius() <= p.outerDiameter / 2) {
                    return fail("The pipe is too wide for a bend. Reduce the outer diameter.");
                }
            }
            result = roundSweep(path, p.outerDiameter / 2, feature, "Outer", error, coiled);
            if (result.isNull() || p.wall == 0) {
                return result;
            }
            const NamedShape bore = roundSweep(path, p.outerDiameter / 2 - p.wall, feature, "Inner", error, coiled);
            return bore.isNull() ? NamedShape{} : cut(result, bore, error);
        }
        }
        nameRound(result, frame, feature);
        return result;
    } catch (const Standard_Failure&) {
        return fail("The solid could not be built. Check the sizes and the path.");
    }
}

} // namespace bl::kernel
