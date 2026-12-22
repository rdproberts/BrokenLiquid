#include "kernel/SplitScale.h"

#include "kernel/Curves.h"
#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRep_Tool.hxx>
#include <NCollection_List.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <IntTools_Context.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BOPTools_AlgoTools3D.hxx>
#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_GTransform.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopExp.hxx>
#include <TopoDS_Shell.hxx>
#include <TopExp_Explorer.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <stdexcept>
#include <tuple>

namespace bl::kernel {
namespace {

int count(const TopoDS_Shape& shape, TopAbs_ShapeEnum kind) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> map;
    TopExp::MapShapes(shape, kind, map);
    return map.Extent();
}

// Number pieces geometrically, independent of the order in the result.
// Planes run from the negative half to the positive half, sketches along their axes.
auto position(const SplitTool& tool, const gp_Pnt& centre) {
    const gp_Vec delta(tool.plane.Location(), centre);
    const auto along = [&](const gp_Dir& dir) { return std::round(delta.Dot(gp_Vec(dir)) * 1e7); };
    const double u = along(tool.plane.XDirection()), v = along(tool.plane.YDirection());
    const double w = along(tool.plane.Direction());
    return tool.edges.empty() ? std::array{w, u, v} : std::array{u, v, w};
}

double sizeOf(const TopoDS_Shape& shape) {
    Bnd_Box box;
    BRepBndLib::Add(shape, box);
    return box.IsVoid() ? 1.0 : std::max(1e-3, std::sqrt(box.SquareExtent()));
}

// Gives the pieces of `of` (in the order along the cutter) their numbers: each the one of the piece it was
// last time, the others the numbers after those. Their marks replace the old ones.
std::vector<int> numberPieces(PieceMarks& marks, const std::string& of, std::vector<PieceMark> now, double size) {
    std::vector<PieceMark> before;
    int highest = 0;
    for (const PieceMark& m : marks) {
        if (m.of == of) {
            before.push_back(m);
            highest = std::max(highest, m.number);
        }
    }
    std::erase_if(marks, [&](const PieceMark& m) { return m.of == of; });
    // How unlike two pieces are: what is round them, how big they are and where.
    const auto unlike = [size](const PieceMark& a, const PieceMark& b) {
        const auto shared = std::count_if(a.beside.begin(), a.beside.end(), [&](std::uint32_t h) { return std::find(b.beside.begin(), b.beside.end(), h) != b.beside.end(); });
        const auto all = static_cast<double>(a.beside.size() + b.beside.size()) - static_cast<double>(shared);
        return (all > 0.0 ? 1.0 - static_cast<double>(shared) / all : 0.0) +
               std::abs(a.size - b.size) / std::max({a.size, b.size, 1e-12}) + a.centre.Distance(b.centre) / size;
    };
    std::vector<std::tuple<double, size_t, size_t>> pairs;
    for (size_t i = 0; i < now.size(); ++i) {
        for (size_t j = 0; j < before.size(); ++j) {
            pairs.emplace_back(unlike(now[i], before[j]), i, j);
        }
    }
    std::sort(pairs.begin(), pairs.end());
    std::vector<bool> used(before.size());
    for (const auto& [cost, i, j] : pairs) {
        if (now[i].number == 0 && !used[j]) {
            now[i].number = before[j].number;
            now[i].overall = before[j].overall;
            used[j] = true;
        }
    }
    std::vector<int> numbers;
    for (PieceMark& m : now) {
        m.of = of;
        if (m.number == 0) {
            m.number = ++highest;
        }
        numbers.push_back(m.number);
        marks.push_back(m);
    }
    return numbers;
}

std::vector<std::uint32_t> hashesOf(std::vector<std::string> names) {
    std::sort(names.begin(), names.end());
    names.erase(std::unique(names.begin(), names.end()), names.end());
    std::vector<std::uint32_t> out;
    for (const std::string& n : names) {
        out.push_back(nameHash(n));
    }
    return out;
}

// Puts whole pieces in the order of their numbers and names their faces after them.
void numberAndName(std::vector<NamedShape>& pieces, const SplitTool& tool, PieceMarks& marks, double size, bool sheet);

// A cylinder cut across its seam can leave two patches of one original
// surface even on the same piece. Keep those patches separately pickable.
void nameRegions(NamedShape& result, const SplitTool& tool, const std::string& prefix, bool piece, PieceMarks* marks = nullptr) {
    std::map<std::string, std::vector<size_t>> groups;
    for (size_t i = 0; i < result.faces.size(); ++i) {
        groups[result.faces[i].second].push_back(i);
    }
    std::vector<std::pair<size_t, std::string>> renamed; // at the end: what is round a face goes by the old names
    for (auto& [original, indices] : groups) {
        if (indices.size() == 1) {
            if (piece) {
                result.faces[indices.front()].second = prefix + "(" + original + ")";
            }
            continue;
        }
        const auto order = [&](size_t i) {
            const auto sig = signatureOf(result.faces[i].first);
            return std::pair{position(tool, sig.centroid), sig.area};
        };
        std::stable_sort(indices.begin(), indices.end(), [&](size_t a, size_t b) { return order(a) < order(b); });
        std::vector<int> numbers;
        if (marks) {
            std::vector<PieceMark> now;
            for (const size_t i : indices) {
                const auto sig = signatureOf(result.faces[i].first);
                now.push_back({{}, 0, 0, hashesOf(namesRound(result, result.faces[i].first)), sig.centroid, sig.area});
            }
            numbers = numberPieces(*marks, original, std::move(now), sizeOf(result.shape));
        }
        std::vector<std::string> names;
        for (size_t i = 0; i < indices.size(); ++i) {
            const int number = marks ? numbers[i] : static_cast<int>(i) + 1;
            names.push_back(prefix + "/Region" + std::to_string(number) + "(" + original + ")");
        }
        for (size_t i = 0; i < indices.size(); ++i) {
            renamed.emplace_back(indices[i], std::move(names[i]));
        }
    }
    for (auto& [i, name] : renamed) {
        result.faces[i].second = std::move(name);
    }
}

void numberAndName(std::vector<NamedShape>& pieces, const SplitTool& tool, PieceMarks& marks, double size, bool sheet) {
    std::vector<PieceMark> now;
    for (const NamedShape& piece : pieces) {
        GProp_GProps props;
        sheet ? surfaceProperties(piece.shape, props) : volumeProperties(piece.shape, props);
        std::vector<std::string> names;
        for (const auto& [face, name] : piece.faces) {
            names.push_back(name);
        }
        now.push_back({{}, 0, 0, hashesOf(std::move(names)), props.CentreOfMass(), props.Mass()});
    }
    const std::vector<int> numbers = numberPieces(marks, tool.key, std::move(now), size);
    std::vector<std::pair<int, NamedShape>> sorted;
    for (size_t i = 0; i < pieces.size(); ++i) {
        nameRegions(pieces[i], tool, tool.key + "/Piece" + std::to_string(numbers[i]), true);
        sorted.emplace_back(numbers[i], std::move(pieces[i]));
    }
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    std::sort(marks.begin(), marks.end(), [](const PieceMark& a, const PieceMark& b) { return std::tie(a.of, a.number) < std::tie(b.of, b.number); });
    for (size_t i = 0; i < pieces.size(); ++i) {
        pieces[i] = std::move(sorted[i].second);
    }
}

bool split(BRepAlgoAPI_Splitter& op, const TopoDS_Shape& body, const NCollection_List<TopoDS_Shape>& tools) {
    NCollection_List<TopoDS_Shape> inputs;
    inputs.Append(body);
    op.SetNonDestructive(true);
    op.SetArguments(inputs);
    op.SetTools(tools);
    op.Build();
    return op.IsDone() && !op.HasErrors() && !op.Shape().IsNull();
}

} // namespace

// What cuts `body`, with the names of its faces in `cutter`.
static NCollection_List<TopoDS_Shape> cuttingShapes(const SplitTool& tool, const TopoDS_Shape& body, NamedShape& cutter) {
    NCollection_List<TopoDS_Shape> tools;
    if (!tool.cutter.IsNull()) {
        tools.Append(tool.cutter);
    } else if (tool.edges.empty()) {
        const auto face = BRepBuilderAPI_MakeFace(gp_Pln(tool.plane)).Face();
        tools.Append(face);
        cutter.add(face, "Plane");
    } else {
        // Past the body on either side, and no longer: where walls of kilometres cross is not known exactly enough.
        Bnd_Box box;
        BRepBndLib::Add(body, box);
        const gp_Pnt lo = box.CornerMin(), hi = box.CornerMax();
        const gp_Dir& up = tool.plane.Direction();
        double least = 0.0, most = 0.0;
        for (int k = 0; k < 8; ++k) {
            const gp_Pnt corner(k & 1 ? hi.X() : lo.X(), k & 2 ? hi.Y() : lo.Y(), k & 4 ? hi.Z() : lo.Z());
            const double at = gp_Vec(tool.plane.Location(), corner).Dot(gp_Vec(up));
            least = k == 0 ? at : std::min(least, at);
            most = k == 0 ? at : std::max(most, at);
        }
        const double past = 1.0 + 0.1 * lo.Distance(hi);
        const gp_Vec reach = gp_Vec(up) * (most - least + 2.0 * past);
        gp_Trsf back;
        back.SetTranslation(gp_Vec(up) * (least - past));
        for (size_t i = 0; i < tool.edges.size(); ++i) {
            const auto edge = tool.edges[i].Moved(TopLoc_Location(back));
            const auto face = TopoDS::Face(BRepPrimAPI_MakePrism(edge, reach).Shape());
            tools.Append(face);
            cutter.add(face, "Curve(" + std::to_string(tool.ids[i]) + ")");
        }
    }
    return tools;
}

using ShapeMap = NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher>;

// Takes the edges the sheet had already out of `seams` where a cutter runs along them from one side of the
// sheet to the other: the seam of a tube, the join of two sheets.
static void separateAlong(const TopoDS_Shape& sheet, const NCollection_List<TopoDS_Shape>& tools, ShapeMap& seams) {
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> uses;
    TopExp::MapShapesAndAncestors(sheet, TopAbs_EDGE, TopAbs_FACE, uses);
    std::vector<std::pair<TopoDS_Face, Bnd_Box>> cutters;
    for (const TopoDS_Shape& tool : tools) {
        for (TopExp_Explorer it(tool, TopAbs_FACE); it.More(); it.Next()) {
            Bnd_Box box;
            BRepBndLib::Add(it.Current(), box);
            box.Enlarge(1e-3);
            cutters.emplace_back(TopoDS::Face(it.Current()), box);
        }
    }
    const Handle(IntTools_Context) context = new IntTools_Context;
    for (int i = 1; i <= uses.Extent(); ++i) {
        const TopoDS_Edge& edge = TopoDS::Edge(uses.FindKey(i));
        if (uses(i).Extent() != 2 || BRep_Tool::Degenerated(edge) || !seams.Contains(edge)) {
            continue;
        }
        const BRepAdaptor_Curve curve(edge);
        const double a = curve.FirstParameter(), b = curve.LastParameter();
        for (const auto& [cutter, box] : cutters) {
            const auto lies = [&](double t) {
                const gp_Pnt p = curve.Value(a + (b - a) * t);
                return !box.IsOut(p) && context->IsValidPointForFace(p, cutter, 1e-5);
            };
            if (!lies(0.5) || !lies(0.13) || !lies(0.37) || !lies(0.71) || !lies(0.93)) {
                continue;
            }
            // Which side of the cutter each face sets off to.
            const double t = a + (b - a) * 0.5;
            const gp_Pnt at = curve.Value(t);
            const GeomAPI_ProjectPointOnSurf on(at, BRep_Tool::Surface(cutter));
            double u = 0.0, v = 0.0;
            on.LowerDistanceParameters(u, v);
            gp_Pnt p;
            gp_Vec du, dv;
            BRep_Tool::Surface(cutter)->D1(u, v, p, du, dv);
            const gp_Vec normal = du.Crossed(dv);
            std::vector<double> sides;
            for (const TopoDS_Shape& face : uses(i)) {
                // Both uses of a seam count, each on its own side of the edge.
                for (TopExp_Explorer it(face, TopAbs_EDGE); it.More() && sides.size() < 2; it.Next()) {
                    if (it.Current().IsSame(edge)) {
                        gp_Pnt2d uv;
                        gp_Pnt inside;
                        BOPTools_AlgoTools3D::PointNearEdge(TopoDS::Edge(it.Current()), TopoDS::Face(face), t, uv, inside, context);
                        sides.push_back(gp_Vec(at, inside).Dot(normal));
                    }
                }
            }
            if (sides.size() == 2 && sides[0] * sides[1] < 0.0) {
                seams.RemoveKey(edge);
                break;
            }
        }
    }
}

std::vector<NamedShape> trimPieces(const NamedShape& body, const SplitTool& tool, PieceMarks& marks) {
    NamedShape cutter;
    BRepAlgoAPI_Splitter op;
    const auto tools = cuttingShapes(tool, body.shape, cutter);
    if (!split(op, body.shape, tools)) {
        throw std::runtime_error("Choose a cutter that crosses the sheet or makes a closed outline on it.");
    }

    // Walk across old seams but stop at the new cut, so a folded sheet
    // cut in half gives two choices even when each half has many faces.
    // A cutter flush with the sheet can leave an imprint which the
    // splitter does not list among the transverse section edges.
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> seams;
    for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
        seams.Add(it.Current());
        for (const auto& edge : op.Modified(it.Current())) {
            seams.Add(edge);
        }
    }
    for (const auto& edge : op.SectionEdges()) {
        if (seams.Contains(edge)) {
            seams.RemoveKey(edge);
        }
    }
    separateAlong(op.Shape(), tools, seams);
    std::vector<TopoDS_Face> remaining;
    for (TopExp_Explorer it(op.Shape(), TopAbs_FACE); it.More(); it.Next()) {
        remaining.push_back(TopoDS::Face(it.Current()));
    }
    std::vector<NamedShape> pieces;
    while (!remaining.empty()) {
        BRep_Builder builder;
        TopoDS_Shell shell;
        builder.MakeShell(shell);
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> seen;
        auto add = [&](const TopoDS_Face& face) {
            builder.Add(shell, face);
            TopExp::MapShapes(face, TopAbs_EDGE, seen);
        };
        add(remaining.back());
        remaining.pop_back();
        while (std::erase_if(remaining, [&](const TopoDS_Face& face) {
            for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
                if (seen.Contains(it.Current()) && seams.Contains(it.Current())) {
                    add(face);
                    return true;
                }
            }
            return false;
        })) {
        }
        auto& piece = pieces.emplace_back();
        piece.shape = shell;
        carryNames(op, body, piece);
    }
    if (pieces.size() < 2) {
        throw std::runtime_error("Choose a cutter that crosses the sheet or makes a closed outline on it.");
    }
    const auto order = [&](const NamedShape& piece) {
        GProp_GProps props;
        surfaceProperties(piece.shape, props);
        return std::pair{position(tool, props.CentreOfMass()), props.Mass()};
    };
    std::stable_sort(pieces.begin(), pieces.end(), [&](const auto& a, const auto& b) {
        return order(a) < order(b);
    });
    numberAndName(pieces, tool, marks, sizeOf(body.shape), true);
    return pieces;
}

std::vector<NamedShape> splitBody(const NamedShape& body, const SplitTool& tool, PieceMarks& marks, std::string& error) {
    NamedShape cutter;
    const auto tools = cuttingShapes(tool, body.shape, cutter);
    BRepAlgoAPI_Splitter op;
    if (!split(op, body.shape, tools)) {
        error = "The cutter could not split this body. Check where it meets the body.";
        return {};
    }
    if (count(op.Shape(), TopAbs_SOLID) <= count(body.shape, TopAbs_SOLID)) {
        return {};
    }
    std::vector<NamedShape> pieces;
    for (TopExp_Explorer it(op.Shape(), TopAbs_SOLID); it.More(); it.Next()) {
        auto& piece = pieces.emplace_back();
        piece.shape = it.Current();
        if (!isValid(piece.shape)) {
            error = "The cut left an invalid piece. Move the cutter away from a tangent edge.";
            return {};
        }
        carryNames(op, body, piece);
        carryNames(op, cutter, piece);
        // Adjacent solids share the same cut face in the splitter. Give each
        // piece its own topology so a pick on one cannot resolve to its neighbour.
        BRepBuilderAPI_Copy copy(piece.shape, false);
        NamedShape separate;
        separate.shape = copy.Shape();
        carryNames(copy, piece, separate);
        piece = std::move(separate);
    }
    const auto centre = [&](const NamedShape& piece) {
        GProp_GProps props;
        volumeProperties(piece.shape, props);
        return position(tool, props.CentreOfMass());
    };
    std::stable_sort(pieces.begin(), pieces.end(), [&](const auto& a, const auto& b) {
        return centre(a) < centre(b);
    });
    numberAndName(pieces, tool, marks, sizeOf(body.shape), false);
    return pieces;
}

NamedShape splitFaces(const NamedShape& body, const std::vector<TopoDS_Face>& faces,
                      const SplitTool& tool, PieceMarks& marks, std::string& error) {
    const auto lines = tool.edges.empty() ? intersection(faces, gp_Pln(tool.plane), {}, error)
                                         : projectOnto(tool.edges, faces, tool.plane.Direction(), error);
    if (lines.IsNull()) {
        return {};
    }
    // Only use edges on the picked faces. The whole cutting surface would
    // also divide the solid or leave marks on the far side.
    NCollection_List<TopoDS_Shape> tools;
    for (TopExp_Explorer it(lines, TopAbs_EDGE); it.More(); it.Next()) {
        tools.Append(it.Current());
    }
    BRepAlgoAPI_Splitter op;
    if (tools.IsEmpty() || !split(op, body.shape, tools) ||
        count(op.Shape(), TopAbs_FACE) <= count(body.shape, TopAbs_FACE) || !isValid(op.Shape())) {
        error = "Use a closed outline or a cut that crosses the selected face.";
        return {};
    }
    NamedShape result;
    result.shape = op.Shape();
    carryNames(op, body, result);
    nameRegions(result, tool, tool.key, false, &marks);
    return result;
}

NamedShape scaleBody(const NamedShape& body, const gp_Pnt& centre, double x, double y, double z,
                     std::string& error) {
    if (!(x > 0 && y > 0 && z > 0 && std::isfinite(x) && std::isfinite(y) && std::isfinite(z))) {
        error = "Enter a positive number for every scale factor.";
        return {};
    }
    Bnd_Box box;
    BRepBndLib::Add(body.shape, box);
    if (!box.IsVoid()) {
        const gp_XYZ size = box.CornerMax().XYZ() - box.CornerMin().XYZ();
        if (std::min({size.X() * x, size.Y() * y, size.Z() * z}) < 1e-4 && std::min({size.X(), size.Y(), size.Z()}) >= 1e-4) {
            error = "The body would be smaller than 0.0001 mm. Use a larger factor.";
            return {};
        }
    }
    if (x == y && y == z) {
        gp_Trsf stretch;
        stretch.SetScale(centre, x);
        return transformed(body, stretch, [](const auto& name) { return name; }, &error);
    }
    gp_Mat factors;
    factors.SetDiagonal(x, y, z);
    const gp_XYZ offset = centre.XYZ() - factors * centre.XYZ();
    BRepBuilderAPI_GTransform stretch(body.shape, gp_GTrsf(factors, offset), true);
    if (!stretch.IsDone() || !isValid(stretch.Shape())) {
        error = "The scale leaves an invalid body. Try factors closer to one.";
        return {};
    }
    NamedShape result;
    result.shape = stretch.Shape();
    carryNames(stretch, body, result);
    return result;
}

} // namespace bl::kernel
