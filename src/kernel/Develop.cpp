#include "kernel/SheetMetal.h"

#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepLib.hxx>
#include <BRepOffset_MakeSimpleOffset.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeRevol.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <Geom2d_BSplineCurve.hxx>
#include <GeomConvert.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bl::kernel {
namespace {

constexpr double tol = 1e-6;

void require(bool ok, const char* why) {
    if (!ok) {
        throw std::runtime_error(why);
    }
}

double volume(const NamedShape& shape) {
    GProp_GProps props;
    if (!shape.isNull()) {
        volumeProperties(shape.shape, props);
    }
    return props.Mass();
}

NamedShape moved(const NamedShape& body, const gp_Trsf& move) {
    auto result = transformed(body, move, [](const auto& name) { return name; });
    require(!result.isNull(), "The wall could not be moved.");
    return result;
}

NamedShape join(const NamedShape& a, const NamedShape& b) {
    auto result = fuse(a, b, nullptr, false);
    require(!result.isNull() && std::abs(volume(a) + volume(b) - volume(result)) < tol * volume(result),
            "Walls overlap in the flat. Change the bend selection or add a rip.");
    TopExp_Explorer solids(result.shape, TopAbs_SOLID);
    require(solids.More(), "The unfolded sheet is empty.");
    solids.Next();
    require(!solids.More(), "A wall came loose from the bend.");
    return result;
}

NamedShape piece(const NamedShape& source, const TopoDS_Shape& solid) {
    NamedShape result{solid};
    for (TopExp_Explorer it(solid, TopAbs_FACE); it.More(); it.Next()) {
        for (const auto& name : source.namesOf(it.Current())) {
            result.add(TopoDS::Face(it.Current()), name);
        }
    }
    return result;
}

gp_Dir tangent(const SheetBend& b) { return b.axis.Direction().Crossed(b.start); }

gp_Pnt onFlat(const SheetBend& b, double x, double y, double depth = 0) {
    return b.axis.Location().Translated(gp_Vec(b.start) * (b.radius + depth) +
                                        gp_Vec(tangent(b)) * x + gp_Vec(b.axis.Direction()) * y);
}

// A rectangular window on the developed strip becomes an exact annular sector.
NamedShape sector(const SheetBend& b, double x0, double x1, double y0, double y1,
                  const std::string& key, double extra = 0) {
    const double rate = b.angle / b.allowance();
    BRepBuilderAPI_MakePolygon loop;
    for (const auto [z, y] : {std::pair{-extra, y0}, std::pair{b.thickness + extra, y0},
                              std::pair{b.thickness + extra, y1}, std::pair{-extra, y1}}) {
        loop.Add(onFlat(b, 0, y, z).Rotated(b.axis, x0 * rate));
    }
    loop.Close();
    const auto face = BRepBuilderAPI_MakeFace(loop.Wire()).Face();
    const auto shape = BRepPrimAPI_MakeRevol(face, b.axis, (x1 - x0) * rate, true).Shape();
    return namedImport(shape, key);
}

// A slot through a whole bend splits the skin into several intervals.
std::vector<std::pair<double, double>> locate(const NamedShape& sheet, SheetBend& b) {
    auto faces = sheet.find(b.inner.name);
    require(!faces.empty(), "A bend face disappeared. Pick the bend again.");
    std::vector<std::pair<double, double>> spans;
    const gp_Vec axis(b.axis.Direction());
    for (const auto& face : faces) {
        const BRepAdaptor_Surface s(face);
        if (s.GetType() != GeomAbs_Cylinder) {
            continue;
        }
        const auto offset = [&](double v) {
            return gp_Vec(b.axis.Location(), s.Value(s.FirstUParameter(), v)).Dot(axis);
        };
        const double a = offset(s.FirstVParameter()), c = offset(s.LastVParameter());
        spans.emplace_back(std::min(a, c), std::max(a, c));
    }
    require(!spans.empty(), "Choose a cylindrical bend.");
    std::sort(spans.begin(), spans.end());
    const double start = spans.front().first;
    b.axis.SetLocation(b.axis.Location().Translated(axis * start));
    for (auto& [lo, hi] : spans) {
        lo -= start;
        hi -= start;
    }
    return spans;
}

TopoDS_Face anchor(const NamedShape& sheet, const FaceRef& fixed) {
    if (!fixed.isNull()) {
        const auto pick = resolve({&sheet}, fixed);
        require(pick.status != RefStatus::Missing && planeOfFace(pick.face).has_value(),
                "Choose a flat face of the sheet to hold still.");
        return pick.face;
    }
    TopoDS_Face result;
    double best = 0;
    for (const auto& [face, name] : sheet.faces) {
        const auto sig = signatureOf(face);
        if (sig.planar && (sig.area > best + tol ||
            (std::abs(sig.area - best) < tol && sig.normal.Z() > 0))) {
            result = face;
            best = sig.area;
        }
    }
    require(!result.IsNull(), "Pick a flat face of the sheet.");
    return result;
}

bool contains(const NamedShape& shape, const gp_Pnt& p) {
    return BRepClass3d_SolidClassifier(shape.shape, p, tol).State() != TopAbs_OUT;
}

void reverse(SheetBend& b, double width) {
    b.start.Rotate(b.axis, b.angle);
    b.axis.SetLocation(b.axis.Location().Translated(width * gp_Vec(b.axis.Direction())));
    b.axis.Reverse();
}

struct Mark {
    BendLine line;
    gp_Dir radial;
};

UnfoldStep openBend(const NamedShape& body, const SheetBend& bend, const std::string& fixed,
                    std::vector<Mark>& marks) {
    auto b = bend;
    auto spans = locate(body, b);
    const double width = spans.back().second;
    const auto key = b.inner.name + "/Developed";
    const auto round = sector(b, 0, b.allowance(), 0, width, key);
    auto halves = cut(body, round, nullptr, false);
    require(!halves.isNull(), "The bend cannot be separated from the adjoining walls.");
    NamedShape still, free;
    for (TopExp_Explorer it(halves.shape, TopAbs_SOLID); it.More(); it.Next()) {
        auto part = piece(halves, it.Current());
        auto& side = part.find(fixed).empty() ? free : still;
        require(side.isNull(), "The bend is interrupted. Choose a continuous strip.");
        side = std::move(part);
    }
    require(!still.isNull(), "The fixed face did not survive the cut. Choose another face.");
    double sample = spans.front().second / 2;
    if (!contains(still, onFlat(b, 0, sample, b.thickness / 2))) {
        reverse(b, width);
        sample = width - sample;
        for (auto& span : spans) {
            span = {width - span.second, width - span.first};
        }
    }
    require(contains(still, onFlat(b, 0, sample, b.thickness / 2)),
            "Pick a fixed face on one side of the bend.");
    const auto x = tangent(b);
    const auto length = b.allowance();
    gp_Trsf rotate, shift;
    rotate.SetRotation(b.axis, -b.angle);
    shift.SetTranslation(length * gp_Vec(x));
    const auto move = shift * rotate;
    // When a bend was opened on the moving side, its line travels with that side.
    if (!free.isNull()) {
        for (auto& mark : marks) {
            const gp_Pnt mid((mark.line.a.XYZ() + mark.line.b.XYZ()) * 0.5);
            if (contains(free, mid)) {
                mark.line.a.Transform(move);
                mark.line.b.Transform(move);
                mark.radial.Transform(move);
            }
        }
        free = moved(free, move);
    }
    marks.push_back({{b, onFlat(b, length / 2, 0), onFlat(b, length / 2, width), false}, b.start});
    auto opened = still;
    double material = 0;
    int index = 0;
    for (const auto& [lo, hi] : spans) {
        const gp_Ax2 frame(onFlat(b, 0, lo), b.start, x);
        auto strip = BRepPrimAPI_MakeBox(frame, length, hi - lo, b.thickness).Shape();
        opened = join(opened, namedImport(strip, key + "/" + std::to_string(++index)));
        material += (hi - lo) * b.thickness * (b.radius + b.thickness / 2) * b.angle;
    }
    require(std::abs(volume(body) - volume(halves) - material) < tol * material,
            "This bend has an interrupted profile. Make its cut between Unfold and Fold.");
    if (!free.isNull()) {
        opened = join(opened, free);
    }
    return {body, opened, free, b, width, move};
}

} // namespace

FlatPattern develop(const NamedShape& body, const SheetRules& rules, const FaceRef& fixed,
                    const std::vector<FaceRef>& selected, std::vector<UnfoldStep>* history) {
    const auto face = anchor(body, fixed);
    const auto ref = referenceTo(body, face);
    FlatPattern flat;
    flat.blank = body;
    const auto normal = planeOfFace(face)->Axis().Direction();
    const auto right = std::abs(normal.X()) < 0.99 ? gp_Dir(1, 0, 0) : gp_Dir(0, 1, 0);
    flat.axes = gp_Ax3(planeOfFace(face)->Location(), normal, right);
    std::vector<Mark> marks;
    const auto bends = sheetBends(body, rules);
    for (const auto& original : bends) {
        if (!selected.empty() && std::none_of(selected.begin(), selected.end(), [&](const FaceRef& pick) {
                return pick.name == original.inner.name;
            })) {
            continue;
        }
        const auto current = sheetBends(flat.blank, rules);
        const auto found = std::find_if(current.begin(), current.end(), [&](const auto& b) {
            return b.inner.name == original.inner.name;
        });
        require(found != current.end(), "A bend is missing. Check the bend selection.");
        auto step = openBend(flat.blank, *found, ref.name, marks);
        flat.blank = step.after;
        if (history) {
            history->push_back(std::move(step));
        }
    }
    require(selected.empty() || marks.size() == selected.size(), "A selected bend is no longer present.");
    for (auto& mark : marks) {
        mark.line.up = mark.radial.Dot(normal) < 0;
        flat.lines.push_back(mark.line);
    }
    return flat;
}

namespace {

NamedShape subtract(const NamedShape& body, const NamedShape& tool) {
    if (tool.isNull() || !hasSolid(tool.shape)) {
        return body;
    }
    auto result = cut(body, tool);
    require(!result.isNull(), "The cut could not be carried around the bend.");
    return result;
}

// Map the cutting contour into the cylinder's parameter plane. Its
// horizontal coordinate becomes an angle, its axial coordinate is unchanged.
// The map is affine on spline poles, including the weights of round cuts.
NamedShape wrapWindow(const SheetBend& b, const TopoDS_Shape& shape) {
    TopoDS_Face cap;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = planeOfFace(it.Current());
        if (plane && plane->Axis().Direction().IsEqual(b.start, tol)) {
            cap = TopoDS::Face(it.Current());
            break;
        }
    }
    require(!cap.IsNull() && std::abs(signatureOf(cap).area * b.thickness - volume({shape})) <
                tol * volume({shape}), "Use a through cut across the bend.");
    const double extra = std::min(b.radius, b.thickness) * 0.01;
    const gp_Ax3 axes(b.axis.Location(), b.axis.Direction(), b.start);
    Handle(Geom_CylindricalSurface) cylinder = new Geom_CylindricalSurface(axes, b.radius - extra);
    BRepBuilderAPI_MakeWire loop;
    for (BRepTools_WireExplorer it(BRepTools::OuterWire(cap), cap); it.More(); it.Next()) {
        const auto& edge = it.Current();
        double first, last;
        const auto curve = BRep_Tool::Curve(edge, first, last);
        const auto span = GeomConvert::CurveToBSplineCurve(new Geom_TrimmedCurve(curve, first, last));
        NCollection_Array1<gp_Pnt2d> poles(1, span->NbPoles());
        NCollection_Array1<double> weights(1, span->NbPoles());
        for (int i = 1; i <= span->NbPoles(); ++i) {
            const gp_Vec v(b.axis.Location(), span->Pole(i));
            poles.SetValue(i, gp_Pnt2d(v.Dot(tangent(b)) * b.angle / b.allowance(), v.Dot(b.axis.Direction())));
            weights.SetValue(i, span->Weight(i));
        }
        Handle(Geom2d_BSplineCurve) uv = new Geom2d_BSplineCurve(poles, weights, span->Knots(),
                                                                 span->Multiplicities(), span->Degree());
        auto mapped = BRepBuilderAPI_MakeEdge(uv, cylinder).Edge();
        if (edge.Orientation() == TopAbs_REVERSED) {
            mapped.Reverse();
        }
        loop.Add(mapped);
    }
    require(loop.IsDone(), "The cut does not form a closed loop on the bend.");
    auto face = BRepBuilderAPI_MakeFace(cylinder, loop.Wire(), true).Face();
    BRepLib::BuildCurves3d(face);
    BRepOffset_MakeSimpleOffset op(face, b.thickness + 2 * extra);
    op.SetBuildSolidFlag(true);
    op.Perform();
    require(op.IsDone() && !op.GetResultShape().IsNull() && isValid(op.GetResultShape()),
            "The cutting contour folds over on this radius.");
    TopExp_Explorer it(op.GetResultShape(), TopAbs_SOLID);
    require(it.More(), "The cutting contour must enclose an area.");
    auto tool = TopoDS::Solid(it.Current());
    require(BRepLib::OrientClosedSolid(tool), "The cutting contour is open.");
    return namedImport(tool, b.inner.name + "/Window");
}

NamedShape window(const SheetBend& b, const TopoDS_Shape& shape) {
    double x0 = b.allowance(), x1 = 0, y0 = kModelLimit, y1 = -kModelLimit;
    for (TopExp_Explorer it(shape, TopAbs_VERTEX); it.More(); it.Next()) {
        const gp_Vec v(b.axis.Location(), BRep_Tool::Pnt(TopoDS::Vertex(it.Current())));
        const double x = v.Dot(tangent(b)), y = v.Dot(b.axis.Direction());
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
        y0 = std::min(y0, y);
        y1 = std::max(y1, y);
    }
    const double size = (x1 - x0) * (y1 - y0) * b.thickness;
    if (size <= 0 || std::abs(volume({shape}) - size) >= tol * size) {
        return wrapWindow(b, shape);
    }
    return sector(b, x0, x1, y0, y1, b.inner.name + "/Slot", 0.01 * std::min(b.radius, b.thickness));
}

} // namespace

NamedShape refold(NamedShape sheet, const std::vector<UnfoldStep>& history) {
    require(!history.empty(), "Unfold the sheet before folding it.");
    for (auto it = history.rbegin(); it != history.rend(); ++it) {
        const auto& step = *it;
        if (step.after.shape.IsSame(sheet.shape)) {
            sheet = step.before;
            continue;
        }
        // Only the missing material moves. The original cylinders and the
        // uncut faces keep their exact geometry and persistent names.
        auto missing = cut(step.after, sheet);
        require(!missing.isNull() && std::abs(volume(sheet) + volume(missing) - volume(step.after)) <
                    tol * volume(step.after), "Only remove material between Unfold and Fold.");
        sheet = step.before;
        if (!step.moving.isNull()) {
            auto wall = common(missing, step.moving);
            if (!wall.isNull() && hasSolid(wall.shape)) {
                sheet = subtract(sheet, moved(wall, step.move.Inverted()));
                missing = subtract(missing, step.moving);
            }
        }
        const auto& b = step.bend;
        const gp_Ax2 axes(onFlat(b, 0, 0), b.start, tangent(b));
        const auto strip = namedImport(BRepPrimAPI_MakeBox(axes, b.allowance(), step.width,
                                                          b.thickness).Shape(), b.inner.name + "/Strip");
        const auto slots = common(missing, strip);
        if (!slots.isNull()) {
            int index = 0;
            for (TopExp_Explorer slot(slots.shape, TopAbs_SOLID); slot.More(); slot.Next()) {
                auto tool = window(b, slot.Current());
                for (auto& [face, name] : tool.faces) {
                    name += "/" + std::to_string(index);
                }
                sheet = subtract(sheet, tool);
                ++index;
            }
        }
        sheet = subtract(sheet, subtract(missing, strip));
    }
    return sheet;
}

// Work from the actual solid so holes and cut-outs in the walls survive.
// At each ripped corner leave room for both outside radii and the chosen gap.
NamedShape convertSheet(const NamedShape& source, const TopoDS_Face& fixed,
                        const std::vector<TopoDS_Edge>& rips, const SheetRules& rules,
                        double gap, const std::string& key) {
    checkRules(rules);
    const auto plane = planeOfFace(fixed);
    require(plane && hasSolid(source.shape) && gap >= 0, "Pick a flat face on a solid and a non-negative gap.");
    const auto n = plane->Axis().Direction();
    const auto t = rules.thickness;
    const double clearance = rules.radius + t + gap / 2;
    auto body = source;
    size_t rip = 0;
    for (const auto& edge : rips) {
        const auto line = edgeSignatureOf(edge);
        const auto walls = adjacentFaces(source.shape, edge);
        require(line.straight && line.direction.IsParallel(n, tol) && walls.size() == 2,
                "Rip straight corners perpendicular to the fixed face.");
        auto a = planeOfFace(walls[0]), b = planeOfFace(walls[1]);
        require(a && b && a->Axis().Direction().IsNormal(b->Axis().Direction(), tol),
                "Pick a square wall corner to rip.");
        auto x = a->Axis().Direction().Reversed(), y = b->Axis().Direction().Reversed();
        const auto axis = x.Crossed(y);
        const bool outside = contains(source, line.middle.Translated(0.25 * t * (gp_Vec(x) + gp_Vec(y))));
        const double reach = outside ? clearance : clearance - t;
        const double back = outside ? t : clearance;
        const double span = line.length + 2 * clearance;
        const auto origin = line.middle.Translated(-back * (gp_Vec(x) + gp_Vec(y)) - span * gp_Vec(axis));
        auto tool = BRepPrimAPI_MakeBox(gp_Ax2(origin, axis, x), reach + back, reach + back, 2 * span);
        body = subtract(body, namedImport(tool.Shape(), key + "/Rip" + std::to_string(++rip)));
    }
    // The concave and convex edges of a sharp bend are parallel, one
    // gauge apart in each of the two wall directions.
    struct Corner {
        TopoDS_Edge edge;
        EdgeSignature line;
        gp_Dir normal, wall;
    };
    const auto corners = [&](const NamedShape& part) {
        std::vector<Corner> list;
        for (TopExp_Explorer it(part.shape, TopAbs_EDGE); it.More(); it.Next()) {
            const auto e = TopoDS::Edge(it.Current());
            const auto sig = edgeSignatureOf(e);
            if (!sig.straight || !sig.direction.IsNormal(n, tol) || sig.length <= t ||
                std::any_of(list.begin(), list.end(), [&](const auto& c) { return c.edge.IsSame(e); })) {
                continue;
            }
            const auto sides = adjacentFaces(part.shape, e);
            if (sides.size() != 2) {
                continue;
            }
            auto a = planeOfFace(sides.front()), b = planeOfFace(sides.back());
            if (!a || !b) {
                continue;
            }
            if (b->Axis().Direction().IsParallel(n, tol)) {
                std::swap(a, b);
            }
            if (a->Axis().Direction().IsParallel(n, tol) && b->Axis().Direction().IsNormal(n, tol) &&
                plane->Distance(sig.middle) < t + tol) {
                list.push_back({e, sig, a->Axis().Direction(), b->Axis().Direction()});
            }
        }
        return list;
    };
    const auto all = corners(body);
    std::vector<TopoDS_Edge> inner;
    std::vector<gp_Pnt> outer;
    for (const auto& c : all) {
        const auto offset = t * (gp_Vec(c.wall) + gp_Vec(c.normal));
        const auto point = c.line.middle.Translated(-offset);
        for (const auto& other : all) {
            if (!c.wall.IsOpposite(other.wall, tol) || !c.normal.IsOpposite(other.normal, tol) ||
                point.Distance(other.line.middle) > tol) {
                continue;
            }
            const auto test = c.line.middle.Translated(0.1 * t * (gp_Vec(c.wall) - gp_Vec(c.normal)));
            if (contains(body, test)) {
                inner.push_back(c.edge);
                outer.push_back(point);
            }
        }
    }
    if (!inner.empty()) {
        body = fillet(body, inner, rules.radius, key + "/Inside");
        require(!body.isNull(), "Rip the adjoining wall edges or reduce the bend radius.");
        std::vector<TopoDS_Edge> outside;
        for (const auto& c : corners(body)) {
            if (std::any_of(outer.begin(), outer.end(), [&](const gp_Pnt& p) {
                    return p.Distance(c.line.middle) < tol;
                })) {
                outside.push_back(c.edge);
            }
        }
        require(outside.size() == inner.size(), "Check the thickness and corner reliefs.");
        body = fillet(body, outside, rules.radius + t, key + "/Outside");
        require(!body.isNull(), "Reduce the bend radius or enlarge the rip gap.");
    }
    if (sheetBends(body, rules).empty()) {
        require(std::abs(volume(body) - signatureOf(fixed).area * t) < tol * volume(body),
                "Check the sheet thickness and rip the corners where walls meet.");
    }
    return body;
}

} // namespace bl::kernel
