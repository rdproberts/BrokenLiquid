#include "kernel/SplitScale.h"

#include "kernel/Curves.h"
#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepAlgoAPI_Splitter.hxx>
#include <BRepBuilderAPI_Copy.hxx>
#include <BRepBuilderAPI_GTransform.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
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

// A cylinder cut across its seam can leave two patches of one original
// surface even on the same piece. Keep those patches separately pickable.
void nameRegions(NamedShape& result, const SplitTool& tool, const std::string& prefix, bool piece) {
    std::map<std::string, std::vector<size_t>> groups;
    for (size_t i = 0; i < result.faces.size(); ++i) {
        groups[result.faces[i].second].push_back(i);
    }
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
        for (size_t i = 0; i < indices.size(); ++i) {
            result.faces[indices[i]].second = prefix + "/Region" + std::to_string(i + 1) + "(" + original + ")";
        }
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

static NCollection_List<TopoDS_Shape> cuttingShapes(const SplitTool& tool, NamedShape& cutter) {
    NCollection_List<TopoDS_Shape> tools;
    if (!tool.cutter.IsNull()) {
        tools.Append(tool.cutter);
    } else if (tool.edges.empty()) {
        const auto face = BRepBuilderAPI_MakeFace(gp_Pln(tool.plane)).Face();
        tools.Append(face);
        cutter.add(face, "Plane");
    } else {
        const gp_Vec reach = gp_Vec(tool.plane.Direction()) * (4 * kModelLimit);
        gp_Trsf back;
        back.SetTranslation(-reach);
        for (size_t i = 0; i < tool.edges.size(); ++i) {
            const auto edge = tool.edges[i].Moved(TopLoc_Location(back));
            const auto face = TopoDS::Face(BRepPrimAPI_MakePrism(edge, reach * 2).Shape());
            tools.Append(face);
            cutter.add(face, "Curve(" + std::to_string(tool.ids[i]) + ")");
        }
    }
    return tools;
}

std::vector<NamedShape> trimPieces(const NamedShape& body, const SplitTool& tool) {
    NamedShape cutter;
    BRepAlgoAPI_Splitter op;
    if (!split(op, body.shape, cuttingShapes(tool, cutter)) ||
        count(op.Shape(), TopAbs_FACE) <= count(body.shape, TopAbs_FACE)) {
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
    const auto order = [&](const NamedShape& piece) {
        GProp_GProps props;
        surfaceProperties(piece.shape, props);
        return std::pair{position(tool, props.CentreOfMass()), props.Mass()};
    };
    std::stable_sort(pieces.begin(), pieces.end(), [&](const auto& a, const auto& b) {
        return order(a) < order(b);
    });
    for (size_t i = 0; i < pieces.size(); ++i) {
        nameRegions(pieces[i], tool, tool.key + "/Piece" + std::to_string(i + 1), true);
    }
    return pieces;
}

std::vector<NamedShape> splitBody(const NamedShape& body, const SplitTool& tool, std::string& error) {
    NamedShape cutter;
    const auto tools = cuttingShapes(tool, cutter);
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
    for (size_t i = 0; i < pieces.size(); ++i) {
        nameRegions(pieces[i], tool, tool.key + "/Piece" + std::to_string(i + 1), true);
    }
    return pieces;
}

NamedShape splitFaces(const NamedShape& body, const std::vector<TopoDS_Face>& faces,
                      const SplitTool& tool, std::string& error) {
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
    nameRegions(result, tool, tool.key, false);
    return result;
}

NamedShape scaleBody(const NamedShape& body, const gp_Pnt& centre, double x, double y, double z,
                     std::string& error) {
    if (!(x > 0 && y > 0 && z > 0 && std::isfinite(x) && std::isfinite(y) && std::isfinite(z))) {
        error = "Enter a positive number for every scale factor.";
        return {};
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
