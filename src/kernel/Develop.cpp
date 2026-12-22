#include "kernel/SheetMetal.h"

#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepFill.hxx>
#include <BRepLib.hxx>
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
#include <BOPTools_AlgoTools3D.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <Geom2dAdaptor_Curve.hxx>
#include <Geom2dConvert.hxx>
#include <Geom2d_TrimmedCurve.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <IntTools_Context.hxx>
#include <NCollection_Array1.hxx>
#include <NCollection_List.hxx>
#include <ShapeFix_Face.hxx>
#include <TopoDS_Compound.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <numbers>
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

// Bends that are not plain strips, cut across or mitred. The strip comes off along the lines where the round
// skins end, and its skins are rolled flat.
gp_Pnt2d onSkin(const SheetBend& b, const gp_Pnt& p) { // angle from the start, place along the axis
    const gp_Vec v(b.axis.Location(), p);
    const double angle = std::atan2(v.Dot(gp_Vec(tangent(b))), v.Dot(gp_Vec(b.start)));
    return {angle < -0.5 * (2.0 * std::numbers::pi - b.angle) ? angle + 2.0 * std::numbers::pi : angle, v.Dot(gp_Vec(b.axis.Direction()))};
}

std::vector<TopoDS_Face> skinsOf(const NamedShape& sheet, const SheetBend& b, bool outer) {
    std::vector<TopoDS_Face> skins;
    for (TopExp_Explorer it(sheet.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto face = TopoDS::Face(it.Current());
        const BRepAdaptor_Surface s(face);
        const auto& names = sheet.namesOf(face);
        if (s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - b.radius - (outer ? b.thickness : 0)) < tol &&
            std::find(names.begin(), names.end(), outer ? b.outer.name : b.inner.name) != names.end()) {
            skins.push_back(face);
        }
    }
    require(!skins.empty(), "A bend face disappeared. Pick the bend again.");
    return skins;
}

// Where the skins end at `angle` from the start: from .. to along the axis, in order.
std::vector<std::pair<double, double>> endsAt(const std::vector<TopoDS_Face>& skins, const SheetBend& b, double angle) {
    std::vector<std::pair<double, double>> ends;
    for (const auto& skin : skins) {
        for (TopExp_Explorer it(skin, TopAbs_EDGE); it.More(); it.Next()) {
            const BRepAdaptor_Curve curve(TopoDS::Edge(it.Current()));
            const double from = curve.FirstParameter(), to = curve.LastParameter();
            const auto a = onSkin(b, curve.Value(from)), m = onSkin(b, curve.Value((from + to) / 2)), c = onSkin(b, curve.Value(to));
            if (std::abs(a.X() - angle) < 1e-5 && std::abs(m.X() - angle) < 1e-5 && std::abs(c.X() - angle) < 1e-5 &&
                std::abs(a.Y() - c.Y()) > tol) {
                ends.emplace_back(std::min(a.Y(), c.Y()), std::max(a.Y(), c.Y()));
            }
        }
    }
    std::sort(ends.begin(), ends.end());
    return ends;
}

// The outline of a round skin on the flat, as material of the thickness of the sheet.
TopoDS_Shape rolledOut(const TopoDS_Face& skin, const SheetBend& b) {
    const double rate = b.allowance() / b.angle;
    const auto face = TopoDS::Face(skin.Oriented(TopAbs_FORWARD));
    const Handle(Geom_Surface) surface = BRep_Tool::Surface(face);
    // Angle and place along the axis go evenly with the parameters of the skin.
    double u0 = 0, u1 = 0, v0 = 0, v1 = 0;
    BRepTools::UVBounds(face, u0, u1, v0, v1);
    const double um = (u0 + u1) / 2, vm = (v0 + v1) / 2;
    const auto mid = onSkin(b, surface->Value(um, vm)), side = onSkin(b, surface->Value(um + (u1 - u0) / 8, vm)),
               up = onSkin(b, surface->Value(um, vm + (v1 - v0) / 8));
    const double du = std::copysign(1.0, side.X() - mid.X()), dv = std::copysign(1.0, up.Y() - mid.Y());
    const auto flat = [&](const gp_Pnt2d& uv) {
        return onFlat(b, (mid.X() + du * (uv.X() - um)) * rate, mid.Y() + dv * (uv.Y() - vm));
    };
    const auto wireOf = [&](const TopoDS_Wire& loop) {
        NCollection_List<TopoDS_Shape> edges;
        for (BRepTools_WireExplorer it(loop, face); it.More(); it.Next()) {
            double first = 0, last = 0;
            const auto line = BRep_Tool::CurveOnSurface(it.Current(), face, first, last);
            require(!line.IsNull(), "The bend has a damaged edge.");
            TopoDS_Edge edge;
            if (Geom2dAdaptor_Curve(line, first, last).GetType() == GeomAbs_Line) {
                edge = BRepBuilderAPI_MakeEdge(flat(line->Value(first)), flat(line->Value(last))).Edge();
            } else {
                const auto spline = Geom2dConvert::CurveToBSplineCurve(new Geom2d_TrimmedCurve(line, first, last));
                NCollection_Array1<gp_Pnt> poles(1, spline->NbPoles());
                NCollection_Array1<double> weights(1, spline->NbPoles());
                for (int i = 1; i <= spline->NbPoles(); ++i) {
                    poles.SetValue(i, flat(spline->Pole(i)));
                    weights.SetValue(i, spline->Weight(i));
                }
                edge = BRepBuilderAPI_MakeEdge(new Geom_BSplineCurve(poles, weights, spline->Knots(), spline->Multiplicities(), spline->Degree())).Edge();
            }
            for (TopExp_Explorer corner(edge, TopAbs_VERTEX); corner.More(); corner.Next()) {
                BRep_Builder().UpdateVertex(TopoDS::Vertex(corner.Current()), 1e-5);
            }
            edges.Append(edge);
        }
        BRepBuilderAPI_MakeWire wire;
        wire.Add(edges);
        require(wire.IsDone(), "The outline of the bend does not close on the flat.");
        return wire.Wire();
    };
    const auto outer = BRepTools::OuterWire(face);
    BRepBuilderAPI_MakeFace made(gp_Pln(onFlat(b, 0, 0), b.start), wireOf(outer), true);
    require(made.IsDone(), "The outline of the bend does not close on the flat.");
    for (TopExp_Explorer it(face, TopAbs_WIRE); it.More(); it.Next()) {
        if (!it.Current().IsSame(outer)) {
            made.Add(wireOf(TopoDS::Wire(it.Current())));
        }
    }
    ShapeFix_Face fix(made.Face());
    fix.FixOrientation();
    TopoDS_Shape solid = BRepPrimAPI_MakePrism(fix.Face(), gp_Vec(b.start) * b.thickness).Shape();
    require(isValid(solid), "The outline of the bend crosses itself on the flat.");
    return solid;
}

UnfoldStep openCutBend(const NamedShape& body, const SheetBend& bend, const std::string& fixed, std::vector<Mark>& marks) {
    auto b = bend;
    const auto inner = skinsOf(body, b, false), outer = skinsOf(body, b, true);
    // The axis from the lowest place either skin reaches.
    double lo = kModelLimit, hi = -kModelLimit;
    for (const auto* skins : {&inner, &outer}) {
        for (const auto& skin : *skins) {
            const BRepAdaptor_Surface s(skin);
            for (const double v : {s.FirstVParameter(), s.LastVParameter()}) {
                const double at = onSkin(b, s.Value(s.FirstUParameter(), v)).Y();
                lo = std::min(lo, at);
                hi = std::max(hi, at);
            }
        }
    }
    b.axis.SetLocation(b.axis.Location().Translated(gp_Vec(b.axis.Direction()) * lo));
    const double width = hi - lo;

    // Cut the strip off where its skins end.
    NCollection_List<TopoDS_Shape> knives, whole;
    double sample = -1;
    for (const double angle : {0.0, b.angle}) {
        const auto in = endsAt(inner, b, angle), out = endsAt(outer, b, angle);
        require(!in.empty() && in.size() == out.size(), "The cut across this bend goes in at a slant. Make it between Unfold and Fold.");
        for (size_t i = 0; i < in.size(); ++i) {
            BRepBuilderAPI_MakePolygon loop;
            for (const auto& [y, z] : {std::pair{in[i].first, 0.0}, std::pair{in[i].second, 0.0},
                                       std::pair{out[i].second, b.thickness}, std::pair{out[i].first, b.thickness}}) {
                loop.Add(onFlat(b, 0, y, z).Rotated(b.axis, angle));
            }
            loop.Close();
            knives.Append(BRepBuilderAPI_MakeFace(loop.Wire()).Face());
        }
        if (angle == 0.0) {
            sample = (std::max(in.front().first, out.front().first) + std::min(in.front().second, out.front().second)) / 2;
        }
    }
    whole.Append(body.shape);
    BRepAlgoAPI_Splitter op;
    op.SetNonDestructive(true);
    op.SetArguments(whole);
    op.SetTools(knives);
    op.Build();
    require(op.IsDone() && !op.HasErrors(), "The bend cannot be separated from the adjoining walls.");
    NamedShape parts{op.Shape()};
    carryNames(op, body, parts);
    NamedShape still;
    std::vector<NamedShape> strips, walls;
    for (TopExp_Explorer it(parts.shape, TopAbs_SOLID); it.More(); it.Next()) {
        auto part = piece(parts, it.Current());
        const auto bent = part.find(b.inner.name);
        if (std::any_of(bent.begin(), bent.end(), [](const auto& f) { return BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder; })) {
            strips.push_back(std::move(part));
        } else if (!part.find(fixed).empty()) {
            require(still.isNull(), "The bend is interrupted. Choose a continuous strip.");
            still = std::move(part);
        } else {
            walls.push_back(std::move(part));
        }
    }
    require(!still.isNull() && !strips.empty(), "The fixed face did not survive the cut. Choose another face.");
    NamedShape free;
    if (!walls.empty()) {
        TopoDS_Compound all;
        BRep_Builder().MakeCompound(all);
        for (const auto& wall : walls) {
            BRep_Builder().Add(all, wall.shape);
            free.faces.insert(free.faces.end(), wall.faces.begin(), wall.faces.end());
        }
        free.shape = walls.size() == 1 ? walls.front().shape : TopoDS_Shape(all);
    }
    if (!contains(still, onFlat(b, 0, sample, b.thickness / 2))) {
        reverse(b, width);
        const auto in = endsAt(inner, b, 0), out = endsAt(outer, b, 0);
        require(!in.empty() && !out.empty(), "Pick a fixed face on one side of the bend.");
        sample = (std::max(in.front().first, out.front().first) + std::min(in.front().second, out.front().second)) / 2;
    }
    require(contains(still, onFlat(b, 0, sample, b.thickness / 2)), "Pick a fixed face on one side of the bend.");

    const double length = b.allowance();
    gp_Trsf rotate, shift;
    rotate.SetRotation(b.axis, -b.angle);
    shift.SetTranslation(length * gp_Vec(tangent(b)));
    const auto move = shift * rotate;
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
    auto opened = still;
    double from = width, to = 0;
    int index = 0;
    for (const auto& strip : strips) {
        const auto flat = [&](bool out) {
            NamedShape all;
            for (const auto& skin : skinsOf(strip, b, out)) {
                const NamedShape one{rolledOut(skin, b)};
                all = all.isNull() ? one : fuse(all, one);
                require(!all.isNull(), "The bend cannot be laid flat.");
            }
            return all;
        };
        // Where the cut is not square to the skins, the sheet is no larger than fits either.
        NamedShape made = flat(false);
        const NamedShape under = flat(true), both = common(made, under);
        require(!both.isNull(), "The bend cannot be laid flat.");
        if (volume(made) - volume(both) > 1e-6 * volume(made)) {
            made = both;
        }
        const double folded = volume(made) / length * b.angle * (b.radius + b.thickness / 2);
        require(volume(strip) > folded * (1 - 1e-3), "This bend has a pocket that does not go through the sheet. Suppress it for the flat pattern.");
        // The middle line only as long as there is sheet under it.
        const TopoDS_Edge middle = BRepBuilderAPI_MakeEdge(onFlat(b, length / 2, -1, b.thickness / 2), onFlat(b, length / 2, width + 1, b.thickness / 2)).Edge();
        for (TopExp_Explorer it(BRepAlgoAPI_Common(middle, made.shape).Shape(), TopAbs_VERTEX); it.More(); it.Next()) {
            const double y = gp_Vec(b.axis.Location(), BRep_Tool::Pnt(TopoDS::Vertex(it.Current()))).Dot(gp_Vec(b.axis.Direction()));
            from = std::min(from, y);
            to = std::max(to, y);
        }
        opened = join(opened, namedImport(made.shape, b.inner.name + "/Developed/Cut" + std::to_string(++index)));
    }
    if (from >= to) { // cut away in the middle
        from = 0;
        to = width;
    }
    marks.push_back({{b, onFlat(b, length / 2, from), onFlat(b, length / 2, to), false}, b.start});
    if (!free.isNull()) {
        opened = join(opened, free);
    }
    return {body, opened, free, b, width, move};
}

UnfoldStep openPlainBend(const NamedShape& body, const SheetBend& bend, const std::string& fixed,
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

UnfoldStep openBend(const NamedShape& body, const SheetBend& bend, const std::string& fixed, std::vector<Mark>& marks) {
    const auto before = marks;
    try {
        return openPlainBend(body, bend, fixed, marks);
    } catch (const std::runtime_error&) {
        marks = before;
        return openCutBend(body, bend, fixed, marks);
    }
}

} // namespace

FlatPattern develop(const NamedShape& body, const SheetRules& rules, const FaceRef& fixed,
                    const std::vector<FaceRef>& selected, std::vector<UnfoldStep>* history) {
    const auto face = anchor(body, fixed);
    const auto ref = referenceTo(body, face);
    FlatPattern flat;
    flat.blank = body;
    flat.folded = body.shape;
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
    Handle(Geom_CylindricalSurface) cylinders[2] = {new Geom_CylindricalSurface(axes, b.radius - extra),
                                                    new Geom_CylindricalSurface(axes, b.radius + b.thickness + extra)};
    BRepBuilderAPI_MakeWire loops[2];
    std::vector<std::array<TopoDS_Edge, 2>> rims;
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
        auto& rim = rims.emplace_back();
        for (int side : {0, 1}) {
            auto mapped = BRepBuilderAPI_MakeEdge(uv, cylinders[side]).Edge();
            BRepLib::BuildCurves3d(mapped);
            if (edge.Orientation() == TopAbs_REVERSED) {
                mapped.Reverse();
            }
            loops[side].Add(mapped);
            require(loops[side].IsDone(), "The cut does not form a closed loop on the bend.");
            rim[side] = loops[side].Edge();
        }
    }
    // The two skins and, between them, what each edge sweeps through the thickness.
    BRepBuilderAPI_Sewing sewing(1e-5);
    for (int side : {0, 1}) {
        sewing.Add(BRepBuilderAPI_MakeFace(cylinders[side], loops[side].Wire(), true).Face());
    }
    for (const auto& rim : rims) {
        sewing.Add(BRepFill::Face(TopoDS::Edge(rim[0].Oriented(TopAbs_FORWARD)), TopoDS::Edge(rim[1].Oriented(TopAbs_FORWARD))));
    }
    sewing.Perform();
    TopExp_Explorer it(sewing.SewedShape(), TopAbs_SHELL);
    require(it.More() && sewing.NbFreeEdges() == 0, "The cutting contour must enclose an area.");
    auto tool = BRepBuilderAPI_MakeSolid(TopoDS::Shell(it.Current())).Solid();
    require(BRepLib::OrientClosedSolid(tool), "The cutting contour is open.");
    require(isValid(tool), "The cutting contour folds over on this radius.");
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

// Every flat face is a skin, with the thickness of the sheet behind it, or an end, as wide as that.
static void checkWalls(const NamedShape& body, double t) {
    IntCurvesFace_ShapeIntersector ray;
    ray.Load(body.shape, 1e-7);
    // How far it is through the material at `p`, both ways along `d`.
    const auto through = [&](const gp_Pnt& p, const gp_Dir& d) {
        ray.Perform(gp_Lin(p, d), -2 * kModelLimit, 2 * kModelLimit);
        double ahead = kModelLimit, behind = kModelLimit;
        for (int i = 1; ray.IsDone() && i <= ray.NbPnt(); ++i) {
            const double at = ray.WParameter(i);
            (at > 0 ? ahead : behind) = std::min(at > 0 ? ahead : behind, std::abs(at));
        }
        return ahead + behind;
    };
    const Handle(IntTools_Context) context = new IntTools_Context;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto face = TopoDS::Face(it.Current());
        const auto plane = planeOfFace(face);
        gp_Pnt on;
        gp_Pnt2d uv;
        if (!plane || BOPTools_AlgoTools3D::PointInFace(face, on, uv, context) != 0) {
            continue;
        }
        const gp_Dir n = plane->Axis().Direction();
        const double deep = 0.01 * t;
        const gp_Pnt p = on.Translated(-deep * gp_Vec(n));
        double nearest = through(p, n);
        bool good = std::abs(nearest - t) < 1e-4;
        for (TopExp_Explorer e(face, TopAbs_EDGE); e.More() && !good; e.Next()) {
            const auto line = edgeSignatureOf(TopoDS::Edge(e.Current()));
            if (line.straight) {
                const double wide = through(p, line.direction.Crossed(n));
                good = std::abs(wide - t) < 1e-4;
                nearest = std::abs(wide - t) < std::abs(nearest - t) ? wide : nearest;
            }
        }
        if (!good) {
            char text[160];
            std::snprintf(text, sizeof text, "One wall is %.4g mm thick, not %.4g mm as the sheet. All walls have to be the same.", nearest, t);
            throw std::runtime_error(text);
        }
    }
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
    checkWalls(body, t);
    if (sheetBends(body, rules).empty()) {
        require(std::abs(volume(body) - signatureOf(fixed).area * t) < tol * volume(body),
                "Check the sheet thickness and rip the corners where walls meet.");
    }
    return body;
}

} // namespace bl::kernel
