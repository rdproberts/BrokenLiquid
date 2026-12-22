#include "kernel/Joints.h"

#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BOPTools_AlgoTools3D.hxx>
#include <IntTools_Context.hxx>
#include <NCollection_List.hxx>
#include <gp_Pln.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Curve2d.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrim_Cylinder.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <GProp_PrincipalProps.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Vertex.hxx>
#include <algorithm>
#include <array>
#include <cmath>
#include <gp_Ax2.hxx>
#include <limits>
#include <numbers>
#include <optional>
#include <vector>

namespace bl::kernel {

namespace {

double sizeOf(const TopoDS_Shape& shape) {
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    return box.IsVoid() ? 0.0 : std::sqrt(box.SquareExtent());
}

NamedShape compound(const std::vector<NamedShape>& shapes) {
    NamedShape all;
    BRep_Builder builder;
    TopoDS_Compound c;
    builder.MakeCompound(c);
    for (const NamedShape& s : shapes) {
        builder.Add(c, s.shape);
        all.faces.insert(all.faces.end(), s.faces.begin(), s.faces.end());
    }
    all.shape = c;
    return all;
}

// The direction a piece of overlap runs in: the axis it turns about most easily.
gp_Dir lengthwise(const TopoDS_Shape& piece) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(piece, props);
    const GProp_PrincipalProps axes = props.PrincipalProperties();
    double ixx = 0, iyy = 0, izz = 0;
    axes.Moments(ixx, iyy, izz);
    const gp_Vec& v = ixx <= iyy && ixx <= izz ? axes.FirstAxisOfInertia()
                      : iyy <= izz             ? axes.SecondAxisOfInertia()
                                               : axes.ThirdAxisOfInertia();
    // The same way round however the solid's faces happen to be ordered: the largest component positive.
    gp_Dir d(v);
    const gp_XYZ& c = d.XYZ();
    const double big = std::abs(c.X()) >= std::abs(c.Y()) && std::abs(c.X()) >= std::abs(c.Z()) ? c.X()
                       : std::abs(c.Y()) >= std::abs(c.Z())                                     ? c.Y()
                                                                                                : c.Z();
    return big < 0 ? d.Reversed() : d;
}

// How far `shape` reaches along `d`: the least and greatest of its points' positions.
std::pair<double, double> extentAlong(const TopoDS_Shape& shape, const gp_Dir& d) {
    double lo = std::numeric_limits<double>::max(), hi = -lo;
    for (TopExp_Explorer it(shape, TopAbs_EDGE); it.More(); it.Next()) {
        const BRepAdaptor_Curve curve(TopoDS::Edge(it.Current()));
        constexpr int kSteps = 16; // straight edges need only their ends; round ones a few more
        for (int k = 0; k <= kSteps; ++k) {
            const double t =
                curve.FirstParameter() + (curve.LastParameter() - curve.FirstParameter()) * k / kSteps;
            const double s = curve.Value(t).XYZ().Dot(d.XYZ());
            lo = std::min(lo, s);
            hi = std::max(hi, s);
        }
    }
    return {lo, hi};
}

// The direction the fingers of a joint follow one another in: along the line where the plates meet. Each
// plate goes on from the overlap to a side of its own, and every finger has to hang on to its plate, so
// that line is square to both. Mostly it is also the longest way through the overlap.
gp_Dir fingerLine(const TopoDS_Shape& piece, const TopoDS_Shape& first, const TopoDS_Shape& second) {
    const gp_Dir longest = lengthwise(piece);
    BRepClass3d_SolidClassifier in[2] = {BRepClass3d_SolidClassifier(first), BRepClass3d_SolidClassifier(second)};
    std::vector<gp_Dir> onwards[2];
    const double step = 1e-3 * sizeOf(piece);
    const Handle(IntTools_Context) context = new IntTools_Context;
    for (TopExp_Explorer it(piece, TopAbs_FACE); it.More(); it.Next()) {
        const TopoDS_Face& face = TopoDS::Face(it.Current());
        const std::optional<gp_Pln> plane = planeOfFace(face);
        gp_Pnt p;
        gp_Pnt2d uv;
        if (!plane || BOPTools_AlgoTools3D::PointInFace(face, p, uv, context) != 0) {
            continue;
        }
        const gp_Dir n = plane->Axis().Direction();
        for (int i : {0, 1}) {
            in[i].Perform(p.Translated(gp_Vec(n) * step), 1e-7);
            if (in[i].State() == TopAbs_IN) {
                onwards[i].push_back(n);
            }
        }
    }
    std::optional<gp_Dir> best;
    double length = 0.0;
    for (const gp_Dir& a : onwards[0]) {
        for (const gp_Dir& b : onwards[1]) {
            if (a.IsParallel(b, 1e-3)) {
                continue;
            }
            if (longest.IsNormal(a, 1e-3) && longest.IsNormal(b, 1e-3)) {
                return longest;
            }
            const gp_Dir d = a.Crossed(b);
            const auto [lo, hi] = extentAlong(piece, d);
            if (hi - lo > length * (1.0 + 1e-6)) {
                length = hi - lo;
                best = d;
            }
        }
    }
    if (!best) {
        return longest;
    }
    const gp_XYZ& c = best->XYZ();
    const double big = std::abs(c.X()) > 0.5 ? c.X() : std::abs(c.Y()) > 0.5 ? c.Y() : c.Z();
    return big < 0 ? best->Reversed() : *best;
}

// A slab across `d` from `from` to `to` along it, wide enough to take in anything within `reach`
// of `centre`, its two faces across `d` named "<name>.Start" and "<name>.End".
NamedShape slab(const gp_Pnt& centre, const gp_Dir& d, double from, double to, double reach,
                const std::string& name) {
    const gp_Ax2 frame(gp_Pnt(centre.XYZ() + d.XYZ() * (from - centre.XYZ().Dot(d.XYZ()))), d);
    const gp_Pnt corner(frame.Location().XYZ() - frame.XDirection().XYZ() * reach -
                        frame.YDirection().XYZ() * reach);
    BRepPrimAPI_MakeBox box(gp_Ax2(corner, d, frame.XDirection()), 2 * reach, 2 * reach, to - from);
    box.Build();
    NamedShape s;
    s.shape = box.Shape();
    s.add(box.BottomFace(), name + ".Start");
    s.add(box.TopFace(), name + ".End");
    s.add(box.FrontFace(), name + ".Side1");
    s.add(box.BackFace(), name + ".Side2");
    s.add(box.LeftFace(), name + ".Side3");
    s.add(box.RightFace(), name + ".Side4");
    return s;
}

} // namespace

JointCuts jointCuts(const NamedShape& first, const NamedShape& second, const JointSizes& sizes,
                    const std::string& key, std::string& error) {
    if (sizes.fingers < 2) {
        error = "a joint needs at least 2 fingers";
        return {};
    }
    if (!(sizes.clearance >= 0.0)) {
        error = "the clearance cannot be negative";
        return {};
    }
    std::string why;
    const NamedShape overlap = common(first, second, &why);
    if (overlap.isNull()) {
        error = why;
        return {};
    }
    std::vector<NamedShape> fromFirst, fromSecond;
    int number = 0;
    for (TopExp_Explorer it(overlap.shape, TopAbs_SOLID); it.More(); it.Next()) {
        const TopoDS_Shape& piece = it.Current();
        // The piece, its faces named after the plates' faces they lie on, as faces of the joint:
        // the floor of a slot cut into one plate lies on a face of the other, whose name it must not
        // take.
        NamedShape named;
        named.shape = piece;
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> own;
        TopExp::MapShapes(piece, TopAbs_FACE, own);
        for (const auto& [face, name] : overlap.faces) {
            if (own.Contains(face)) {
                named.add(face, key + "/Joint(" + name + ")");
            }
        }
        GProp_GProps props;
        BRepGProp::VolumeProperties(piece, props);
        if (props.Mass() <= 1e-9 * std::pow(std::max(sizeOf(first.shape), sizeOf(second.shape)), 3)) {
            continue; // a sliver where faces touch
        }
        const gp_Dir d = fingerLine(piece, first.shape, second.shape);
        const auto [lo, hi] = extentAlong(piece, d);
        const double width = (hi - lo) / sizes.fingers;
        if (sizes.clearance >= width) {
            error = "the clearance is wider than a finger";
            return {};
        }
        const double reach = 2 * sizeOf(piece);
        const gp_Pnt centre = props.CentreOfMass();
        // Each slot reaches a quarter of the clearance past its finger's ends on both sides, so a
        // finger is half the clearance narrower and its slot half wider.
        const double grow = sizes.clearance / 4;
        std::vector<NamedShape> slabs[2]; // cut from the first plate, from the second
        for (int i = 0; i < sizes.fingers; ++i) {
            const double from = lo + width * i - (i == 0 ? width : grow);
            const double to = lo + width * (i + 1) + (i == sizes.fingers - 1 ? width : grow);
            NamedShape s = slab(centre, d, from, to, reach, key + "/Finger" + std::to_string(++number));
            // Even fingers (the ends) stay on the first plate, so they are cut from the second.
            slabs[(i % 2 == 0) != sizes.flip ? 1 : 0].push_back(std::move(s));
        }
        NamedShape a = common(named, compound(slabs[0]), &why);
        NamedShape b = common(named, compound(slabs[1]), &why);
        if (a.isNull() || b.isNull()) {
            error = why;
            return {};
        }
        fromFirst.push_back(std::move(a));
        fromSecond.push_back(std::move(b));
    }
    if (number == 0) {
        error = "the plates do not overlap: make one run into the other where they meet";
        return {};
    }
    return {compound(fromFirst), compound(fromSecond)};
}

NamedShape dogboneTool(const NamedShape& body, const gp_Dir& direction, bool bothSides, double toolDiameter,
                       const std::string& key, int& corners, int& tight, std::string& error) {
    corners = 0;
    tight = 0;
    if (!(toolDiameter > 0.0)) {
        error = "the tool diameter must be more than 0";
        return {};
    }
    const double r = toolDiameter / 2;
    const double size = sizeOf(body.shape);
    const double eps = 1e-6 * std::max(size, 1.0);
    // Each straight edge along `direction` with the faces it bounds, as it runs in each of them.
    NCollection_IndexedDataMap<TopoDS_Shape, std::vector<std::pair<TopoDS_Face, TopoDS_Edge>>,
                               TopTools_ShapeMapHasher>
        uses;
    for (TopExp_Explorer f(body.shape, TopAbs_FACE); f.More(); f.Next()) {
        const TopoDS_Face& face = TopoDS::Face(f.Current());
        for (TopExp_Explorer e(face, TopAbs_EDGE); e.More(); e.Next()) {
            const TopoDS_Edge& edge = TopoDS::Edge(e.Current());
            if (BRep_Tool::Degenerated(edge)) {
                continue;
            }
            const BRepAdaptor_Curve curve(edge);
            if (curve.GetType() != GeomAbs_Line ||
                std::abs(curve.Line().Direction().Dot(direction)) < 1 - 1e-9) {
                continue;
            }
            const int i = uses.Add(edge, {});
            uses.ChangeFromIndex(i).emplace_back(face, edge);
        }
    }
    BRepClass3d_SolidClassifier inside(body.shape);
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> around;
    TopExp::MapShapesAndAncestors(body.shape, TopAbs_VERTEX, TopAbs_FACE, around);
    std::vector<NamedShape> reliefs;
    for (int i = 1; i <= uses.Extent(); ++i) {
        const auto& both = uses.FindFromIndex(i);
        if (both.size() != 2 || both[0].first.IsSame(both[1].first)) {
            continue;
        }
        try {
            const BRepAdaptor_Curve curve(both[0].second);
            const double t0 = curve.FirstParameter(), t1 = curve.LastParameter();
            const double tm = (t0 + t1) / 2;
            std::array<gp_Vec, 2> normals;
            for (size_t k = 0; k < 2; ++k) {
                const auto& [face, edge] = both[k];
                const gp_Pnt2d uv = BRepAdaptor_Curve2d(edge, face).Value(tm);
                gp_Pnt p;
                gp_Vec du, dv;
                BRepAdaptor_Surface(face).D1(uv.X(), uv.Y(), p, du, dv);
                normals[k] = du.Crossed(dv);
                if (normals[k].Magnitude() < 1e-12) {
                    throw Standard_Failure("pole");
                }
                normals[k].Normalize();
                if (face.Orientation() == TopAbs_REVERSED) {
                    normals[k].Reverse();
                }
            }
            if (normals[0].Angle(normals[1]) < std::numbers::pi / 180) {
                continue; // the faces run on into each other
            }
            // Going along the edge as the first face has it, with that face's outside towards you,
            // the face lies to the left; the corner is outside one (convex) when the second face's
            // normal turns to the right of the first's.
            gp_Vec along = curve.DN(tm, 1);
            if (both[0].second.Orientation() == TopAbs_REVERSED) {
                along.Reverse();
            }
            if (normals[0].Crossed(normals[1]).Dot(along) >= 0) {
                continue;
            }
            // Into the pocket, half way between the walls.
            const gp_Vec into = (normals[0] + normals[1]).Normalized();
            const gp_Pnt a = curve.Value(t0), b = curve.Value(t1);
            const gp_Vec ab(a, b);
            const double length = ab.Magnitude();
            const gp_Dir axis(ab);
            // Past an end where there is no material (the open side), the hole goes on, so that it
            // cuts right through there.
            const auto open = [&](const gp_Pnt& end, const gp_Vec& out) {
                const gp_Pnt beyond(end.XYZ() + out.XYZ() * (10 * eps + 1e-3 * r) + into.XYZ() * (1e-3 * r));
                inside.Perform(beyond, eps);
                return inside.State() == TopAbs_OUT;
            };
            const bool openBefore = open(a, -gp_Vec(axis)), openAfter = open(b, gp_Vec(axis));
            // The tool comes in at an open end on its own side.
            if (!bothSides && !(axis.Dot(direction) > 0 ? openAfter : openBefore)) {
                continue;
            }
            // Touching both walls, it must not run into a third.
            const gp_Pnt middle = curve.Value(tm);
            const gp_Pnt seat = middle.Translated(into * (r / std::max(0.05, into.Dot(normals[0]))));
            bool fits = true;
            for (int k = -4; k <= 4 && fits; ++k) {
                const gp_Vec to = into.Rotated(gp_Ax1(middle, axis), k * std::numbers::pi / 9);
                inside.Perform(seat.Translated(to * (r * (1 - 1e-3))), eps);
                fits = inside.State() != TopAbs_IN;
            }
            if (!fits) {
                ++tight;
                continue;
            }
            // How far past an open end the hole has to go: just clear of a face square to it.
            const auto past = [&](const gp_Pnt& end) {
                for (int v = 1; v <= around.Extent(); ++v) {
                    if (BRep_Tool::Pnt(TopoDS::Vertex(around.FindKey(v))).Distance(end) > eps) {
                        continue;
                    }
                    for (const TopoDS_Shape& face : around.FindFromIndex(v)) {
                        const std::optional<gp_Pln> plane = planeOfFace(TopoDS::Face(face));
                        const double lean = plane ? std::abs(plane->Axis().Direction().Dot(axis)) : 0.5;
                        if (!face.IsSame(both[0].first) && !face.IsSame(both[1].first) && lean < 1 - 1e-9) {
                            return toolDiameter;
                        }
                    }
                }
                return std::min(toolDiameter, 1e-3 * size);
            };
            const double before = openBefore ? past(a) : 0.0;
            const double after = openAfter ? past(b) : 0.0;
            const gp_Pnt start(a.XYZ() + into.XYZ() * r - axis.XYZ() * before);
            BRepPrimAPI_MakeCylinder make(gp_Ax2(start, axis), r, before + length + after);
            make.Build();
            const std::string name = edgeName(body, TopoDS::Edge(uses.FindKey(i)));
            const std::string tag = name.empty() ? std::to_string(corners + 1) : name;
            NamedShape relief;
            relief.shape = make.Shape();
            BRepPrim_Cylinder& prim = make.Cylinder();
            relief.add(prim.LateralFace(), key + "/Relief(" + tag + ")");
            relief.add(prim.TopFace(), key + "/ReliefEnd(" + tag + ")");
            relief.add(prim.BottomFace(), key + "/ReliefStart(" + tag + ")");
            reliefs.push_back(std::move(relief));
            ++corners;
        } catch (const Standard_Failure&) {
            continue;
        }
    }
    if (reliefs.empty()) {
        error = tight > 0 ? "the tool is too wide for the pockets: it does not fit between their walls"
                          : "there is no inside corner along that direction";
        return {};
    }
    return compound(reliefs);
}

} // namespace bl::kernel
