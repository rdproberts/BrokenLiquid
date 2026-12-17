#include "kernel/Setback.h"

#include "kernel/ShapeInfo.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeSolid.hxx>
#include <BRep_Builder.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepLib.hxx>
#include <BRepOffsetAPI_MakeFilling.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepTools_ReShape.hxx>
#include <BRep_Tool.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <ShapeAnalysis_FreeBounds.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_HSequenceOfShape.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Iterator.hxx>
#include <TopoDS_Shell.hxx>
#include <TopoDS_Vertex.hxx>

#include <algorithm>
#include <optional>

namespace bl::kernel {
namespace {

using ShapeList = NCollection_List<TopoDS_Shape>;
using AncestorMap = NCollection_IndexedDataMap<TopoDS_Shape, ShapeList, TopTools_ShapeMapHasher>;

void fail(std::string* error, const std::string& message) {
    if (error) {
        *error = message;
    }
}

bool contains(const std::vector<TopoDS_Face>& faces, const TopoDS_Shape& face) {
    return std::any_of(faces.begin(), faces.end(), [&](const TopoDS_Face& f) { return f.IsSame(face); });
}

// The names of the faces that meet at a vertex, as the fillet names its corner: "A^B^C".
std::string cornerKey(const NamedShape& body, const ShapeList& faces) {
    std::vector<TopoDS_Face> distinct;
    for (auto it = faces.cbegin(); it != faces.cend(); ++it) {
        if (!contains(distinct, *it)) {
            distinct.push_back(TopoDS::Face(*it));
        }
    }
    std::vector<std::string> names;
    for (const TopoDS_Face& f : distinct) {
        const std::vector<std::string> n = body.namesOf(f);
        names.push_back(n.empty() ? std::string("?") : n.front());
    }
    std::sort(names.begin(), names.end());
    std::string joined;
    for (const std::string& n : names) {
        joined += (joined.empty() ? "" : "^") + n;
    }
    return joined;
}

struct Corner {
    gp_Pnt centre;
    std::string key; // the names of the faces that met there
};

// Cut a ball out round every corner at once, close each opening with a patch tangent to every face
// along its rim, and sew the patches in place of the balls' faces.
NamedShape setBack(const NamedShape& body, const std::vector<Corner>& corners, double distance,
                   const std::string& feature, std::string* error) {
    // By position in the list: two corners between faces without names would share a key.
    const auto ballName = [&](const Corner& c) {
        return feature + "/SetbackBall#" + std::to_string(&c - corners.data());
    };
    NamedShape balls;
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    for (const Corner& c : corners) {
        const TopoDS_Shape ball = BRepPrimAPI_MakeSphere(c.centre, distance).Shape();
        builder.Add(compound, ball);
        for (TopExp_Explorer it(ball, TopAbs_FACE); it.More(); it.Next()) {
            balls.add(TopoDS::Face(it.Current()), ballName(c));
        }
    }
    balls.shape = compound;
    // The balls are apart, so the boolean splits its work over the cores (a quarter of the time on
    // a box's eight corners).
    BRepAlgoAPI_Cut op;
    op.SetRunParallel(true);
    NCollection_List<TopoDS_Shape> arguments, tools;
    arguments.Append(body.shape);
    for (TopoDS_Iterator it(compound); it.More(); it.Next()) {
        tools.Append(it.Value());
    }
    op.SetArguments(arguments);
    op.SetTools(tools);
    op.Build();
    if (!op.IsDone() || op.HasErrors() || op.Shape().IsNull()) {
        fail(error, "the corners could not be cut back");
        return {};
    }
    NamedShape opened;
    opened.shape = op.Shape();
    carryNames(op, body, opened);
    carryNames(op, balls, opened);
    AncestorMap edgeFaces;
    TopExp::MapShapesAndAncestors(opened.shape, TopAbs_EDGE, TopAbs_FACE, edgeFaces);
    std::vector<TopoDS_Face> removed;
    std::vector<std::pair<TopoDS_Face, std::string>> patches;
    double gap = 0.0;
    for (const Corner& c : corners) {
        if (!opened.find(feature + "/Corner(" + c.key + ")").empty()) {
            fail(error, "the setback must reach past the rounded corner: make it larger");
            return {};
        }
        const std::vector<TopoDS_Face> ballFaces = opened.find(ballName(c));
        if (ballFaces.empty()) {
            fail(error, "the setback does not reach the body at a corner");
            return {};
        }
        // The rim: every edge between this ball's faces and a face of the body, tangent to the latter.
        std::vector<std::pair<TopoDS_Edge, TopoDS_Face>> rim;
        Handle(TopTools_HSequenceOfShape) rimEdges = new TopTools_HSequenceOfShape;
        for (const TopoDS_Face& face : ballFaces) {
            for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
                const TopoDS_Edge edge = TopoDS::Edge(it.Current());
                const int i = edgeFaces.FindIndex(edge);
                if (i == 0 || BRep_Tool::Degenerated(edge) ||
                    std::any_of(rim.begin(), rim.end(), [&](const auto& r) { return r.first.IsSame(edge); })) {
                    continue;
                }
                TopoDS_Face support;
                for (auto f = edgeFaces(i).cbegin(); f != edgeFaces(i).cend(); ++f) {
                    if (!contains(ballFaces, *f)) {
                        support = TopoDS::Face(*f);
                    }
                }
                if (!support.IsNull()) {
                    rim.emplace_back(edge, support);
                    rimEdges->Append(edge);
                }
            }
        }
        Handle(TopTools_HSequenceOfShape) wires;
        ShapeAnalysis_FreeBounds::ConnectEdgesToWires(rimEdges, 1e-6, false, wires);
        if (rim.empty() || wires.IsNull() || wires->Length() != 1 || !BRep_Tool::IsClosed(wires->Value(1))) {
            fail(error, "the setback reaches other edges of the body: make it smaller");
            return {};
        }
        // Points on each rim edge and passes of the solver. The first suits a corner of three outside
        // (or three inside) edges, with seams within a quarter of a degree; a saddle where outside and
        // inside edges meet needs the finer ones to keep to its rim.
        std::optional<BRepOffsetAPI_MakeFilling> fill;
        for (const auto [points, passes] : {std::pair{10, 1}, std::pair{15, 2}, std::pair{20, 3}}) {
            fill.emplace(3, points, passes, false, 1e-5, 1e-4, 0.01, 0.1, 8, 9);
            for (const auto& [edge, support] : rim) {
                fill->Add(edge, support, GeomAbs_G1);
            }
            fill->Build();
            if (fill->IsDone() && fill->G0Error() <= 1e-3 && fill->G1Error() <= 0.05) {
                break;
            }
        }
        if (!fill->IsDone() || fill->G0Error() > 1e-3 || fill->G1Error() > 0.05) {
            fail(error, "no smooth patch closes a corner: try another setback");
            return {};
        }
        gap = std::max(gap, fill->G0Error());
        patches.emplace_back(TopoDS::Face(fill->Shape()), feature + "/Setback(" + c.key + ")");
        removed.insert(removed.end(), ballFaces.begin(), ballFaces.end());
    }

    // The body without the balls' faces, sewn to the patches.
    Handle(BRepTools_ReShape) reshape = new BRepTools_ReShape;
    for (const TopoDS_Face& f : removed) {
        reshape->Remove(f);
    }
    const TopoDS_Shape open = reshape->Apply(opened.shape);
    BRepBuilderAPI_Sewing sew(std::max(1e-4, 2.0 * gap));
    for (TopExp_Explorer it(open, TopAbs_FACE); it.More(); it.Next()) {
        sew.Add(it.Current());
    }
    for (const auto& [patch, name] : patches) {
        sew.Add(patch);
    }
    sew.Perform();
    const TopoDS_Shape sewn = sew.SewedShape();
    if (sewn.IsNull() || sewn.ShapeType() != TopAbs_SHELL || !BRep_Tool::IsClosed(sewn)) {
        fail(error, "the corner patches do not close the body");
        return {};
    }
    TopoDS_Solid solid = BRepBuilderAPI_MakeSolid(TopoDS::Shell(sewn)).Solid();
    if (!BRepLib::OrientClosedSolid(solid) || !isValid(solid)) {
        fail(error, "the corner patches made an invalid body: try another setback");
        return {};
    }
    NamedShape result;
    result.shape = solid;
    const auto image = [&](const TopoDS_Face& f) {
        return sew.IsModifiedSubShape(f) ? TopoDS::Face(sew.ModifiedSubShape(f)) : f;
    };
    for (const auto& [face, name] : opened.faces) {
        if (!contains(removed, face)) {
            result.add(image(face), name);
        }
    }
    for (const auto& [patch, name] : patches) {
        result.add(image(patch), name);
    }
    orientAsInShape(result);
    return result;
}

} // namespace

NamedShape setbackCorners(const NamedShape& original, const NamedShape& filleted,
                          const std::vector<TopoDS_Edge>& edges, double distance, const std::string& feature,
                          std::string* error) {
    // Vertices where three or more of the edges meet.
    NCollection_IndexedDataMap<TopoDS_Shape, int, TopTools_ShapeMapHasher> uses;
    const auto count = [&](const TopoDS_Vertex& v) {
        if (v.IsNull()) {
            return;
        }
        if (const int i = uses.FindIndex(v); i > 0) {
            ++uses(i);
        } else {
            uses.Add(v, 1);
        }
    };
    for (const TopoDS_Edge& e : edges) {
        TopoDS_Vertex a, b;
        TopExp::Vertices(e, a, b);
        count(a);
        if (!b.IsSame(a)) { // a closed edge meets itself once
            count(b);
        }
    }
    AncestorMap vertexFaces;
    TopExp::MapShapesAndAncestors(original.shape, TopAbs_VERTEX, TopAbs_FACE, vertexFaces);
    std::vector<Corner> corners;
    for (int i = 1; i <= uses.Extent(); ++i) {
        if (uses(i) >= 3) {
            const TopoDS_Vertex v = TopoDS::Vertex(uses.FindKey(i));
            const int at = vertexFaces.FindIndex(v);
            corners.push_back({BRep_Tool::Pnt(v), at > 0 ? cornerKey(original, vertexFaces(at)) : std::string("?")});
        }
    }
    if (corners.empty()) {
        return filleted;
    }
    for (size_t i = 0; i < corners.size(); ++i) {
        for (size_t j = i + 1; j < corners.size(); ++j) {
            if (corners[i].centre.Distance(corners[j].centre) < 2.0 * distance) {
                fail(error, "the setbacks of two corners overlap: make it less than half the distance between them");
                return {};
            }
        }
    }
    NamedShape result;
    try {
        result = setBack(filleted, corners, distance, feature, error);
    } catch (const Standard_Failure& e) {
        fail(error, std::string("the corners could not be set back (") + e.what() + ")");
        return {};
    }
    return result;
}

} // namespace bl::kernel
