#include "kernel/Plastic.h"

#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepOffsetAPI_MakePipeShell.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Builder.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Lin.hxx>
#include <gp_Pnt2d.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>
#include <gp_Vec2d.hxx>

namespace bl::kernel {
namespace {

constexpr double radians = std::numbers::pi / 180;
constexpr double tol = 1e-6;

void require(bool ok, const char* why) {
    if (!ok) {
        throw std::runtime_error(why);
    }
}

void positive(double n) {
    require(n > tol && n < kModelLimit, "Enter a positive length below 1 km.");
}

NamedShape combine(const NamedShape& body, const NamedShape& tool, bool remove = false) {
    std::string error;
    auto result = remove ? cut(body, tool, &error) : fuse(body, tool, &error);
    require(!result.isNull() && hasSolid(result.shape), "The boss does not fit. Check its sizes and position.");
    return result;
}

struct Outline {
    TopoDS_Wire wire;
    std::vector<std::pair<TopoDS_Edge, std::string>> sides;
};

Outline outline(const std::vector<gp_Pnt>& points, const std::vector<std::string>& roles) {
    BRepBuilderAPI_MakeWire wire;
    Outline result;
    for (size_t i = 0; i < points.size(); ++i) {
        wire.Add(BRepBuilderAPI_MakeEdge(points[i], points[(i + 1) % points.size()]).Edge());
        result.sides.emplace_back(wire.Edge(), roles.at(i));
    }
    result.wire = wire.Wire();
    return result;
}

NamedShape prism(const Outline& section, const gp_Vec& vector, const std::string& key) {
    const auto face = BRepBuilderAPI_MakeFace(section.wire, true).Face();
    require(isValid(face), "The profile crosses itself. Check the dimensions.");
    BRepPrimAPI_MakePrism op(face, vector);
    NamedShape result{op.Shape()};
    result.add(TopoDS::Face(op.FirstShape()), key + "/Left");
    result.add(TopoDS::Face(op.LastShape()), key + "/Right");
    for (const auto& [edge, role] : section.sides) {
        for (const auto& side : op.Generated(edge)) {
            result.add(TopoDS::Face(side), key + "/" + role);
        }
    }
    orientAsInShape(result);
    return result;
}

NamedShape post(const gp_Ax3& axes, double base, double tip, double height, const std::string& key) {
    const auto position = axes.Ax2();
    NamedShape result;
    if (std::abs(base - tip) < tol) {
        result.shape = BRepPrimAPI_MakeCylinder(position, base, height).Shape();
    } else {
        result.shape = BRepPrimAPI_MakeCone(position, base, tip, height).Shape();
    }
    for (TopExp_Explorer it(result.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto face = TopoDS::Face(it.Current());
        const auto plane = planeOfFace(face);
        const auto role = !plane ? "/Wall" : plane->Axis().Direction().Dot(axes.Direction()) > 0
                                             ? "/EndCap" : "/StartCap";
        result.add(face, key + role);
    }
    return result;
}

// Intersect the two lines shifted by the clearance at each corner. This
// keeps the clearance normal to the tapered faces and to the entry ramp.
std::vector<gp_Pnt2d> expanded(const std::vector<gp_Pnt2d>& points, double clearance) {
    std::vector<gp_Pnt2d> result;
    for (size_t i = 0; i < points.size(); ++i) {
        const auto point = points[i];
        const auto prev = points[(i + points.size() - 1) % points.size()];
        const auto next = points[(i + 1) % points.size()];
        const auto a = gp_Vec2d(prev, point).Normalized(), b = gp_Vec2d(point, next).Normalized();
        require(1 + a.Dot(b) > tol, "Reduce the catch angle or depth.");
        const auto offset = (a + b) * (clearance / (1 + a.Dot(b)));
        result.push_back(point.Translated(gp_Vec2d(offset.Y(), -offset.X())));
    }
    return result;
}

} // namespace

NamedShape hookTool(const gp_Ax3& axes, const PlasticSizes& p, double clearance, const std::string& key) {
    for (double n : {p.length, p.root, p.tip, p.width, p.catchDepth}) {
        positive(n);
    }
    require(clearance >= 0 && clearance < kModelLimit, "Clearance cannot be negative or greater than 1 km.");
    require(p.catchAngle > 0 && p.catchAngle < 90, "Enter a catch angle between 0 and 90 degrees.");
    const double seat = p.length - p.catchDepth * std::tan(p.catchAngle * radians);
    require(seat > tol, "Lengthen the arm or reduce the catch angle or depth.");
    const auto section = expanded({{-p.root / 2, 0}, {p.root / 2, 0}, {p.tip / 2, seat},
                                   {p.tip / 2 + p.catchDepth, seat}, {p.tip / 2, p.length},
                                   {-p.tip / 2, p.length}}, clearance);
    const auto width = gp_Vec(axes.YDirection()) * (p.width + 2 * clearance);
    std::vector<gp_Pnt> points;
    for (const auto& q : section) {
        points.push_back(axes.Location().Translated(gp_Vec(axes.XDirection()) * q.X() +
                                                  gp_Vec(axes.Direction()) * q.Y() - width / 2));
    }
    return prism(outline(points, {"Root", "Front", "Seat", "Ramp", "Tip", "Back"}), width, key);
}

NamedShape lipTool(const TopoDS_Face& face, const std::vector<TopoDS_Edge>& chain,
                   const PlasticSizes& p, bool cutter, const std::string& key) {
    positive(p.width);
    positive(p.height);
    require(p.clearance >= 0 && p.clearance < p.width, "Use a clearance from zero to less than the lip width.");
    const auto plane = planeOfFace(face);
    require(plane && !chain.empty(), "Choose a flat parting face and a chain of its edges.");
    for (const auto& edge : chain) {
        TopExp_Explorer it(face, TopAbs_EDGE);
        while (it.More() && !it.Current().IsSame(edge)) {
            it.Next();
        }
        require(it.More(), "Choose only edges of the selected parting face.");
    }
    const auto wire = pathWire(chain);
    require(!wire.IsNull(), "Select a single chain of joined edges.");
    BRepTools_WireExplorer walk(wire);
    const auto edge = walk.Current();
    BRepAdaptor_Curve curve(edge);
    const auto first = curve.FirstParameter(), last = curve.LastParameter();
    const gp_Vec normal(plane->Axis().Direction());
    const bool backwards = edge.Orientation() == TopAbs_REVERSED;
    const auto side = [&](double t) {
        gp_Pnt pt;
        gp_Vec tangent;
        curve.D1(t, pt, tangent);
        return normal.Crossed(tangent).Normalized();
    };
    const double mid = (first + last) / 2;
    const auto test = curve.Value(mid).Translated(side(mid) * (0.01 * p.width));
    const bool left = BRepClass_FaceClassifier(face, test, 1e-8).State() == TopAbs_IN;
    // On the inside of a round, the far side of the lip must not pass the centre.
    const double widest = (p.outside ? 0 : p.width) + p.width + (cutter ? p.clearance : 0);
    for (BRepTools_WireExplorer it(wire); it.More(); it.Next()) {
        BRepAdaptor_Curve round(it.Current());
        const double way = (it.Current().Orientation() == TopAbs_REVERSED) == backwards ? 1 : -1;
        const double from = round.FirstParameter(), to = round.LastParameter();
        for (int i = 0; i <= 32; ++i) {
            gp_Pnt pt;
            gp_Vec d1, d2;
            round.D2(from + (to - from) * i / 32, pt, d1, d2);
            if (d1.Magnitude() < 1e-9) {
                continue;
            }
            const auto in = normal.Crossed(d1).Normalized() * (left ? way : -way);
            const double bend = d2.Dot(in) / d1.SquareMagnitude();
            require(bend * widest < 1 - 1e-6, "The lip is wider than the round it follows. Reduce its width.");
        }
    }
    const auto start = backwards ? last : first;
    const auto inward = side(start) * (left ? 1 : -1);
    const double offset = p.outside ? 0 : p.width;
    const double gap = cutter ? p.clearance : 0;
    const auto point = [&](double d, double h) {
        const double sign = p.mode == LipMode::GrooveOnly ? -1 : 1;
        return curve.Value(start).Translated(inward * (offset + d) + sign * h * normal);
    };
    const auto section = outline({point(-gap, 0), point(p.width + gap, 0),
                                  point(p.width + gap, p.height + gap), point(-gap, p.height + gap)},
                                 {"Base", "Inner", "Crown", "Outer"});
    BRepOffsetAPI_MakePipeShell op(wire);
    op.SetMode(plane->Axis().Direction());
    op.SetTransitionMode(BRepBuilderAPI_RightCorner);
    op.Add(section.wire, walk.CurrentVertex(), false, false);
    op.Build();
    require(op.IsDone() && op.MakeSolid() && isValid(op.Shape()),
            "The lip crosses a corner. Reduce its width or choose a gentler path.");
    NamedShape result{op.Shape()};
    // Each side of the rectangular section follows every stretch of the
    // chain. Name by both origins so a fillet can follow just one stretch.
    for (const auto& [sideEdge, role] : section.sides) {
        const auto& generated = op.Generated(sideEdge);
        int segment = 0;
        for (const auto& made : generated) {
            if (made.ShapeType() == TopAbs_FACE) {
                result.add(TopoDS::Face(made), key + "/" + role + "(" + std::to_string(++segment) + ")");
            }
        }
    }
    for (TopExp_Explorer it(result.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto f = TopoDS::Face(it.Current());
        if (result.namesOf(f).empty()) {
            result.add(f, key + (f.IsSame(op.FirstShape()) ? "/StartCap" : "/EndCap"));
        }
    }
    orientAsInShape(result);
    // The mate can be longer than the lip. Allow the same clearance at
    // the two ends of an open chain as on its long sides.
    if (!wire.Closed() && gap > tol) {
        const auto swept = result;
        for (const auto* end : {"/StartCap", "/EndCap"}) {
            const auto caps = swept.find(key + end);
            require(caps.size() == 1, "The groove has no clear end. Check the edge chain.");
            const auto& cap = caps.front();
            const auto capPlane = planeOfFace(cap);
            require(capPlane.has_value(), "Choose a chain with planar ends.");
            BRepPrimAPI_MakePrism extra(cap, gap * gp_Vec(capPlane->Axis().Direction()));
            NamedShape extension{extra.Shape()};
            extension.add(TopoDS::Face(extra.LastShape()), key + end);
            for (TopExp_Explorer it(cap, TopAbs_EDGE); it.More(); it.Next()) {
                const auto rim = TopoDS::Edge(it.Current());
                for (const auto& sideFace : extra.Generated(rim)) {
                    extension.add(TopoDS::Face(sideFace), key + end + "(" + edgeName(swept, rim) + ")");
                }
            }
            result = fuse(result, extension);
            require(!result.isNull(), "Reduce the clearance at the ends of the groove.");
        }
    }
    return result;
}

NamedShape mountingBoss(const NamedShape& body, const gp_Ax3& axes, const PlasticSizes& p,
                        double coreDiameter, const std::string& key) {
    positive(p.diameter);
    positive(p.height);
    positive(coreDiameter);
    require(p.draft >= 0 && p.draft < 89, "Choose a draft between zero and 89 degrees.");
    const auto root = p.diameter / 2, top = root - p.height * std::tan(radians * p.draft);
    require(top > coreDiameter / 2 + tol, "Widen the boss, reduce the draft or choose a smaller size.");
    require(p.fillet >= 0 && p.fillet < p.height, "Choose a root fillet smaller than the boss height.");
    require(p.ribs >= 0 && p.ribs <= 32, "Choose from zero to 32 ribs.");
    const gp_Vec up(axes.Direction());
    auto result = combine(body, post(axes, root, top, p.height, key));
    if (p.fillet > tol) {
        TopoDS_Edge ring;
        for (const auto& wall : result.find(key + "/Wall")) {
            for (TopExp_Explorer it(wall, TopAbs_EDGE); it.More(); it.Next()) {
                const auto edge = TopoDS::Edge(it.Current());
                BRepAdaptor_Curve c(edge);
                if (c.GetType() == GeomAbs_Circle && c.Circle().Location().IsEqual(axes.Location(), tol)) {
                    ring = edge;
                    break;
                }
            }
        }
        require(!ring.IsNull(), "Leave room for the fillet around the base of the boss.");
        std::string error;
        result = fillet(result, {ring}, p.fillet, key, &error);
        require(!result.isNull(), "The fillet does not fit at the root. Try a smaller radius.");
    }
    if (p.pin) {
        positive(p.pinHeight);
        auto tip = axes;
        tip.Translate(p.height * up);
        result = combine(result, post(tip, coreDiameter / 2, coreDiameter / 2, p.pinHeight, key + "/Pin"));
    } else {
        result = combine(result, post(axes, coreDiameter / 2, coreDiameter / 2, p.height, key + "/Hole"), true);
    }
    if (!p.ribs) {
        return result;
    }
    positive(p.ribThickness);
    positive(p.ribHeight);
    require(p.ribHeight <= p.height && p.ribThickness < top * 2,
            "Keep the ribs below the top and narrower than the boss.");
    const double inner = (top + coreDiameter / 2) / 2;
    const double half = p.ribThickness / 2;
    IntCurvesFace_ShapeIntersector ray;
    if (p.toWalls) {
        ray.Load(body.shape, tol);
    }
    // Every union with the body also simplifies and checks the whole body, so join the ribs to it
    // in one step. The boolean takes the compound's ribs as separate tools, so they may overlap.
    NamedShape ribs;
    TopoDS_Compound all;
    BRep_Builder builder;
    builder.MakeCompound(all);
    for (int i = 0; i < p.ribs; ++i) {
        const auto out = axes.XDirection().Rotated(axes.Axis(), 2 * std::numbers::pi * i / p.ribs);
        const auto across = up.Crossed(gp_Vec(out)) * p.ribThickness;
        double reach = root + p.ribLength;
        bool slanted = false;
        if (p.toWalls) {
            // The wall can lean or curve: go to its furthest place and cut the rib off along it.
            double least = kModelLimit, most = 0;
            for (const double z : {0.01, 0.5, 0.99}) {
                for (const double y : {-0.99, 0.0, 0.99}) {
                    const auto from = axes.Location().Translated(up * (z * p.ribHeight) + across * (0.5 * y));
                    ray.Perform(gp_Lin(from, out), root, kModelLimit);
                    if (ray.IsDone() && ray.NbPnt()) {
                        least = std::min(least, ray.WParameter(1));
                        most = std::max(most, ray.WParameter(1));
                    } else {
                        require(z != 0.5 || y != 0, "A rib has no wall to meet. Choose a fixed rib length.");
                    }
                }
            }
            slanted = most - least > 1e-7;
            reach = slanted ? most + 0.05 * (most - least) + half * 0.01 : most;
        } else {
            positive(p.ribLength);
        }
        const auto corner = [&](double x, double z) {
            return axes.Location().Translated(x * gp_Vec(out) + z * up - across / 2);
        };
        // A rib to a wall meets it at full height. A free rib slopes down to the floor.
        std::vector<gp_Pnt> points{corner(inner, 0), corner(reach, 0)};
        std::vector<std::string> roles{"Base"};
        if (p.toWalls) {
            points.push_back(corner(reach, p.ribHeight));
            roles.push_back("End");
        }
        points.push_back(corner(root, p.ribHeight));
        points.push_back(corner(inner, p.ribHeight));
        roles.insert(roles.end(), {"Slope", "Top", "Root"});
        auto tool = prism(outline(points, roles), across, key + "/Rib(" + std::to_string(i) + ")");
        if (slanted) {
            const auto pieces = cut(tool, body, nullptr);
            const gp_Pnt start = axes.Location().Translated(gp_Vec(out) * (inner * 0.99 + root * 0.01) + up * p.ribHeight / 2);
            tool = {};
            for (TopExp_Explorer it(pieces.shape, TopAbs_SOLID); it.More() && tool.isNull(); it.Next()) {
                if (BRepClass3d_SolidClassifier(it.Current(), start, tol).State() != TopAbs_OUT) {
                    tool.shape = it.Current();
                    for (TopExp_Explorer face(tool.shape, TopAbs_FACE); face.More(); face.Next()) {
                        for (const auto& name : pieces.namesOf(face.Current())) {
                            if (name.starts_with(key)) {
                                tool.add(TopoDS::Face(face.Current()), name);
                            }
                        }
                    }
                }
            }
            require(!tool.isNull(), "A rib does not meet its wall. Choose a fixed rib length.");
        }
        builder.Add(all, tool.shape);
        ribs.faces.insert(ribs.faces.end(), tool.faces.begin(), tool.faces.end());
    }
    ribs.shape = all;
    return combine(result, ribs);
}

} // namespace bl::kernel
