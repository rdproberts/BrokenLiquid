#include "kernel/FaceEdit.h"

#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BOPAlgo_MakerVolume.hxx>
#include <BOPTools_AlgoTools3D.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Defeaturing.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepLib.hxx>
#include <BRepOffsetAPI_MakeOffsetShape.hxx>
#include <BRepPrimAPI_MakeHalfSpace.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools_ReShape.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <GeomAPI_ProjectPointOnSurf.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Geom_SphericalSurface.hxx>
#include <IntTools_Context.hxx>
#include <NCollection_DataMap.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <NCollection_List.hxx>
#include <NCollection_Map.hxx>
#include <ShapeFix_ShapeTolerance.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <TopoDS_Iterator.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace bl::kernel {
namespace {

using Kind = FaceEditKind;

void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

bool picked(const std::vector<TopoDS_Face>& faces, const TopoDS_Shape& face) {
    return std::any_of(faces.begin(), faces.end(), [&](const auto& f) { return f.IsSame(face); });
}

// The faces beside `picked` in the body, without them.
std::vector<TopoDS_Face> facesBeside(const TopoDS_Shape& body, const std::vector<TopoDS_Face>& faces) {
    std::vector<TopoDS_Face> beside;
    for (const TopoDS_Face& face : faces) {
        for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
            for (const TopoDS_Face& side : adjacentFaces(body, TopoDS::Edge(it.Current()))) {
                if (!picked(faces, side) && !picked(beside, side)) {
                    beside.push_back(side);
                }
            }
        }
    }
    return beside;
}

NamedShape removeFaces(const NamedShape& body, const std::vector<TopoDS_Face>& faces, bool heal) {
    NamedShape result;
    if (heal) {
        BRepAlgoAPI_Defeaturing op;
        op.SetShape(body.shape);
        for (const auto& face : faces) {
            op.AddFaceToRemove(face);
        }
        op.SetToFillHistory(true);
        op.Build();
        require(op.IsDone() && !op.HasErrors() && !op.Shape().IsNull() && isValid(op.Shape()) &&
                    hasSolid(op.Shape()) && std::all_of(faces.begin(), faces.end(),
                        [&](const auto& face) { return op.IsDeleted(face); }),
                "The surrounding faces cannot close this gap. Pick the whole detail or turn off healing.");
        result.shape = op.Shape();
        carryNames(op, body, result);
        // The gap closes between the faces beside it. When another one changes, the library went about it
        // the long way round: a rib without its top became a slot through the plate it stands on.
        const std::vector<TopoDS_Face> beside = facesBeside(body.shape, faces);
        for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
            const TopoDS_Face face = TopoDS::Face(it.Current());
            const auto& images = op.Modified(face);
            if (picked(faces, face) || picked(beside, face) || images.IsEmpty()) {
                continue;
            }
            const FaceSignature was = signatureOf(face);
            double area = 0;
            for (const TopoDS_Shape& image : images) {
                area += signatureOf(TopoDS::Face(image)).area;
            }
            require(std::abs(area - was.area) <= 1e-6 * std::max(1.0, was.area),
                    "The surrounding faces cannot close this gap. Pick the whole detail or turn off healing.");
        }
    } else {
        BRepBuilderAPI_Sewing sew;
        for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
            if (!picked(faces, it.Current())) {
                sew.Add(it.Current());
            }
        }
        sew.Perform();
        result.shape = sew.SewedShape();
        require(!result.isNull() && isSurface(result.shape) && isValid(result.shape),
                "Leave at least one face to make an open body.");
        for (const auto& [face, name] : body.faces) {
            if (!picked(faces, face)) {
                result.add(sew.IsModifiedSubShape(face) ? TopoDS::Face(sew.ModifiedSubShape(face)) : face, name);
            }
        }
    }
    orientAsInShape(result);
    return result;
}

TopoDS_Face extended(const TopoDS_Face& face, double reach) {
    TopoDS_Face result;
    BRepLib::ExtendFace(face, reach, true, true, true, true, result);
    require(!result.IsNull(), "A neighbouring face cannot be extended that far.");
    result.Orientation(face.Orientation());
    return result;
}

constexpr auto kNotClosed = "The neighbours cannot close the solid. Check for crossing faces or reduce the change.";

// A point inside the face and the way out of the body there.
struct Spot {
    gp_Pnt at;
    gp_Dir out;
};
std::optional<Spot> spotOn(const TopoDS_Face& face) {
    gp_Pnt at;
    gp_Pnt2d uv;
    Handle(IntTools_Context) context = new IntTools_Context;
    if (BOPTools_AlgoTools3D::PointInFace(face, at, uv, context) != 0) {
        return std::nullopt;
    }
    gp_Pnt p;
    gp_Vec du, dv;
    BRepAdaptor_Surface(face).D1(uv.X(), uv.Y(), p, du, dv);
    const gp_Vec normal = du.Crossed(dv) * (face.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0);
    return normal.Magnitude() < 1e-12 ? std::nullopt : std::optional<Spot>({p, gp_Dir(normal)});
}

// The way out of the body on the surface `face` lies on, where it passes `at`; nothing if it does not.
std::optional<gp_Dir> outAt(const TopoDS_Face& face, const gp_Pnt& at, double tolerance) {
    const Handle(Geom_Surface) surface = BRep_Tool::Surface(face);
    const GeomAPI_ProjectPointOnSurf nearest(at, surface);
    if (nearest.NbPoints() == 0 || nearest.LowerDistance() > tolerance) {
        return std::nullopt;
    }
    double u = 0, v = 0;
    nearest.LowerDistanceParameters(u, v);
    gp_Pnt p;
    gp_Vec du, dv;
    surface->D1(u, v, p, du, dv);
    const gp_Vec normal = du.Crossed(dv) * (face.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0);
    return normal.Magnitude() < 1e-12 ? std::nullopt : std::optional<gp_Dir>(gp_Dir(normal));
}

// Turns `moved` the way `face` faces, and says whether it lies `distance` off it (the library counts
// from the side a surface was made with, whichever side of the face the body is on).
bool facesOut(const TopoDS_Face& face, TopoDS_Face& moved, double distance) {
    const auto spot = spotOn(face);
    require(spot.has_value(), kNotClosed);
    const gp_Pnt there = spot->at.Translated(distance * gp_Vec(spot->out));
    const auto way = outAt(moved, there, std::max(1e-5, 1e-3 * std::abs(distance)));
    if (!way) {
        return false;
    }
    if (way->Dot(spot->out) < 0.0) {
        moved.Reverse();
    }
    return true;
}

TopoDS_Face offset(const TopoDS_Face& face, double distance, double reach) {
    if (const auto plane = planeOfFace(face)) {
        gp_Trsf translation;
        translation.SetTranslation(distance * gp_Vec(plane->Axis().Direction()));
        return TopoDS::Face(extended(face, reach).Moved(TopLoc_Location(translation)));
    }
    // Keep round surfaces analytic and stop before the inside collapses.
    const BRepAdaptor_Surface s(face);
    const bool reversed = face.Orientation() == TopAbs_REVERSED;
    if (s.GetType() == GeomAbs_Cylinder || s.GetType() == GeomAbs_Sphere) {
        const bool cylinder = s.GetType() == GeomAbs_Cylinder;
        const auto axes = cylinder ? s.Cylinder().Position() : s.Sphere().Position();
        const double r = (cylinder ? s.Cylinder().Radius() : s.Sphere().Radius()) +
                         (axes.Direct() != reversed ? distance : -distance);
        require(r > Precision::Confusion(), "The offset closes the radius. Reduce the distance.");
        TopoDS_Face moved;
        if (cylinder) {
            moved = BRepBuilderAPI_MakeFace(gp_Cylinder(axes, r), 0, 2 * std::numbers::pi,
                                            s.FirstVParameter() - reach, s.LastVParameter() + reach).Face();
        } else {
            moved = BRepBuilderAPI_MakeFace(gp_Sphere(axes, r)).Face();
        }
        moved.Orientation(face.Orientation());
        return moved;
    }
    const TopoDS_Face whole = extended(face, reach);
    for (const double by : {distance, -distance}) {
        BRepOffsetAPI_MakeOffsetShape op;
        op.PerformBySimple(whole, by);
        if (op.IsDone() && op.Shape().ShapeType() == TopAbs_FACE) {
            TopoDS_Face moved = TopoDS::Face(op.Shape());
            if (facesOut(face, moved, distance)) {
                return moved;
            }
        }
    }
    throw std::runtime_error("The offset folds over on this face. Reduce the distance.");
}

int solidsIn(const TopoDS_Shape& shape) {
    int n = 0;
    for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
        ++n;
    }
    return n;
}

// `now`, made of `before`, with the pieces of a face joined where it has more faces.
NamedShape asWhole(const NamedShape& before, NamedShape now) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> were, are;
    TopExp::MapShapes(before.shape, TopAbs_FACE, were);
    TopExp::MapShapes(now.shape, TopAbs_FACE, are);
    return are.Extent() > were.Extent() ? joinedFaces(now) : now;
}

// The body with `faces` where `walls` are. The room between the two, up to the neighbours carried on past
// their edges, is added to the body or cut from it, so that nothing else on the body is touched.
//   `exact`: the walls end on the neighbours already, and are complete; else they are carried on too, and
//   only what lies against the old faces counts.
NamedShape moveWalls(const NamedShape& body, const std::vector<TopoDS_Face>& faces, const std::vector<TopoDS_Face>& walls,
                     bool exact, double reach, const std::string& key) {
    const std::vector<TopoDS_Face> neighbours = facesBeside(body.shape, faces);
    enum class From { Old, New, Beside };
    struct Source {
        From from;
        TopoDS_Face face; // facing out of the body, before or after
        std::vector<std::string> names;
    };
    std::vector<Source> sources;
    NCollection_DataMap<TopoDS_Shape, std::vector<size_t>, TopTools_ShapeMapHasher> origin;
    BOPAlgo_MakerVolume op;
    op.SetNonDestructive(true);
    op.SetAvoidInternalShapes(true);
    std::vector<TopoDS_Face> arguments;
    const auto add = [&](From from, const TopoDS_Face& face, std::vector<std::string> names) {
        sources.push_back({from, face, std::move(names)});
        arguments.push_back(face);
        op.AddArgument(face);
    };
    for (const TopoDS_Face& face : faces) {
        add(From::Old, face, body.namesOf(face));
    }
    for (size_t i = 0; i < walls.size(); ++i) {
        const TopoDS_Face& was = faces[std::min(i, faces.size() - 1)];
        std::vector<std::string> names = body.namesOf(was);
        if (!names.empty()) {
            names.push_back(key + "/Edited(" + names.front() + ")");
        }
        add(From::New, walls[i], std::move(names));
    }
    for (const TopoDS_Face& face : neighbours) {
        add(From::Beside, extended(face, reach), body.namesOf(face));
    }
    op.Perform();
    require(!op.HasErrors() && !op.Shape().IsNull(), "The edited surfaces do not intersect cleanly.");
    for (size_t i = 0; i < arguments.size(); ++i) {
        const auto note = [&](const TopoDS_Shape& image) {
            if (!origin.IsBound(image)) {
                origin.Bind(image, {});
            }
            origin.ChangeFind(image).push_back(i);
        };
        const auto& images = op.Modified(arguments[i]);
        for (const TopoDS_Shape& image : images) {
            note(image);
        }
        if (images.IsEmpty() && !op.IsDeleted(arguments[i])) {
            note(arguments[i]);
        }
    }

    // The whole of the old faces has to be there. What is missing has no room beside it that the neighbours
    // close, so nothing would be added or cut there.
    if (!exact) {
        for (size_t i = 0; i < faces.size(); ++i) {
            double left = signatureOf(faces[i]).area;
            const double small = 1e-6 * left;
            for (NCollection_DataMap<TopoDS_Shape, std::vector<size_t>, TopTools_ShapeMapHasher>::Iterator it(origin); it.More(); it.Next()) {
                const std::vector<size_t>& of = it.Value();
                left -= std::find(of.begin(), of.end(), i) != of.end() ? signatureOf(TopoDS::Face(it.Key())).area : 0.0;
            }
            require(left <= small, kNotClosed);
        }
    }

    // What each cell is to be: material or not. The new walls say so on both of their sides; the old
    // faces are no more, so what is on either side of one is the same.
    enum class State { Open, Material, Air };
    struct Cell {
        NamedShape part;
        State now = State::Open, next = State::Open;
        bool atOld = false, atNew = false;
    };
    struct Side {
        int inner = -1, outer = -1;
    };
    std::vector<Cell> cells;
    NCollection_DataMap<TopoDS_Shape, Side, TopTools_ShapeMapHasher> oldPieces;
    const auto settle = [](State& state, State to) {
        require(state == State::Open || state == to, kNotClosed);
        state = to;
    };
    for (TopExp_Explorer solid(op.Shape(), TopAbs_SOLID); solid.More(); solid.Next()) {
        const int index = static_cast<int>(cells.size());
        Cell& cell = cells.emplace_back();
        cell.part.shape = solid.Current();
        struct Bound {
            State next;
        };
        std::vector<Bound> bounds;
        for (TopExp_Explorer it(cell.part.shape, TopAbs_FACE); it.More(); it.Next()) {
            const TopoDS_Face piece = TopoDS::Face(it.Current());
            const auto* from = origin.Seek(piece);
            if (!from) {
                continue;
            }
            const std::optional<Spot> spot = spotOn(piece);
            for (const size_t i : *from) {
                const Source& source = sources[i];
                for (const std::string& name : source.names) {
                    cell.part.add(piece, name);
                }
                if (source.from == From::Beside) {
                    continue;
                }
                require(spot.has_value(), kNotClosed);
                const auto out = outAt(source.face, spot->at, 1e-3);
                require(out.has_value(), kNotClosed);
                const bool inner = out->Dot(spot->out) > 0.0; // the cell is on the body's side of it
                if (source.from == From::New) {
                    cell.atNew = true;
                    bounds.push_back({inner ? State::Material : State::Air});
                } else {
                    cell.atOld = true;
                    settle(cell.now, inner ? State::Material : State::Air);
                    if (!oldPieces.IsBound(piece)) {
                        oldPieces.Bind(piece, {});
                    }
                    (inner ? oldPieces.ChangeFind(piece).inner : oldPieces.ChangeFind(piece).outer) = index;
                }
            }
        }
        if (cell.atOld || exact) {
            for (const Bound& bound : bounds) {
                settle(cell.next, bound.next);
            }
        }
    }
    // Every piece of the old faces, also those no cell lies against: there it is open on both sides. Not
    // where a new wall lies on it, as the top of a boss moved along: there it stays a boundary.
    for (NCollection_DataMap<TopoDS_Shape, std::vector<size_t>, TopTools_ShapeMapHasher>::Iterator it(origin); it.More(); it.Next()) {
        bool old = false, stays = false;
        for (const size_t i : it.Value()) {
            old = old || sources[i].from == From::Old;
            stays = stays || sources[i].from == From::New;
        }
        if (stays) {
            oldPieces.UnBind(it.Key());
        } else if (old && !oldPieces.IsBound(it.Key())) {
            oldPieces.Bind(it.Key(), {});
        }
    }
    for (bool more = true; more;) {
        more = false;
        for (NCollection_DataMap<TopoDS_Shape, Side, TopTools_ShapeMapHasher>::Iterator it(oldPieces); it.More(); it.Next()) {
            const Side side = it.Value();
            State inner = side.inner < 0 ? State::Material : cells[static_cast<size_t>(side.inner)].next;
            State outer = side.outer < 0 ? State::Air : cells[static_cast<size_t>(side.outer)].next;
            if (inner == outer) {
                continue;
            }
            require(inner == State::Open || outer == State::Open, kNotClosed);
            State& open = cells[static_cast<size_t>(inner == State::Open ? side.inner : side.outer)].next;
            open = inner == State::Open ? outer : inner;
            more = true;
        }
    }
    std::vector<NamedShape> added, removed;
    for (Cell& cell : cells) {
        if (cell.next == State::Open || cell.next == cell.now || !(cell.atOld || cell.atNew)) {
            continue;
        }
        (cell.next == State::Material ? added : removed).push_back(std::move(cell.part));
    }
    require(!added.empty() || !removed.empty(), kNotClosed);
    NamedShape result = body;
    std::string why;
    if (!added.empty()) {
        added.insert(added.begin(), result);
        result = fuseInPairs(std::move(added), &why);
        require(!result.isNull(), kNotClosed);
    }
    if (!removed.empty()) {
        const NamedShape tool = removed.size() == 1 ? removed.front() : fuseInPairs(std::move(removed), &why);
        require(!tool.isNull(), kNotClosed);
        result = cut(result, tool, &why);
        require(!result.isNull(), kNotClosed);
    }
    require(hasSolid(result.shape), "The edit would collapse the body or move it too far.");
    require(solidsIn(result.shape) == solidsIn(body.shape) && isValid(result.shape), kNotClosed);
    result = asWhole(body, std::move(result));

    // The faces are where they should be, and the neighbours the right way round.
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> after;
    TopExp::MapShapes(result.shape, TopAbs_FACE, after);
    const auto lies = [&](const TopoDS_Face& face, From from) {
        const auto& names = result.namesOf(face);
        bool named = false, fits = false;
        for (const Source& source : sources) {
            if (source.from != from || std::none_of(source.names.begin(), source.names.end(), [&](const std::string& name) {
                    return std::find(names.begin(), names.end(), name) != names.end();
                })) {
                continue;
            }
            named = true;
            const auto spot = fits ? std::nullopt : spotOn(face);
            const auto out = spot ? outAt(source.face, spot->at, 1e-3) : std::nullopt;
            fits = fits || (out && out->Dot(spot->out) > 0.0);
        }
        return !named || fits;
    };
    for (int i = 1; i <= after.Extent(); ++i) {
        const TopoDS_Face& face = TopoDS::Face(after(i));
        require(lies(face, From::New) || lies(face, From::Beside), kNotClosed);
    }
    for (const auto& [face, name] : body.faces) {
        if (result.find(name).empty()) {
            throw FaceInTheWay("The edit would take other faces of the body away. Reduce the change or delete them first.", name);
        }
    }
    return result;
}

// The body without what is beyond the flat `wall`, where all of `face` is beyond it: for a face that runs
// smoothly into its neighbours and moves into the body.
NamedShape trimmedAt(const NamedShape& body, const TopoDS_Face& face, const TopoDS_Face& wall, const std::string& key) {
    const auto plane = planeOfFace(wall);
    const auto spot = spotOn(face);
    require(plane && spot, kNotClosed);
    const gp_Dir out = wall.Orientation() == TopAbs_REVERSED ? plane->Axis().Direction().Reversed() : plane->Axis().Direction();
    const auto beyond = [&](const gp_Pnt& p) { return gp_Vec(plane->Location(), p).Dot(out) > Precision::Confusion(); };
    require(beyond(spot->at), kNotClosed);
    NamedShape space;
    space.shape = BRepPrimAPI_MakeHalfSpace(wall, plane->Location().Translated(gp_Vec(out))).Solid();
    std::vector<std::string> names = body.namesOf(face);
    if (!names.empty()) {
        names.push_back(key + "/Edited(" + names.front() + ")");
    }
    for (TopExp_Explorer it(space.shape, TopAbs_FACE); it.More(); it.Next()) {
        for (const std::string& name : names) {
            space.add(TopoDS::Face(it.Current()), name);
        }
    }
    const NamedShape off = common(body, space);
    require(!off.isNull(), kNotClosed);
    std::vector<NamedShape> pieces;
    double covered = 0.0;
    for (TopExp_Explorer solid(off.shape, TopAbs_SOLID); solid.More(); solid.Next()) {
        NamedShape piece;
        piece.shape = solid.Current();
        bool here = false;
        for (TopExp_Explorer it(piece.shape, TopAbs_FACE); it.More(); it.Next()) {
            const TopoDS_Face side = TopoDS::Face(it.Current());
            for (const std::string& name : off.namesOf(side)) {
                piece.add(side, name);
            }
            const auto at = spotOn(side);
            const auto way = at ? outAt(face, at->at, 1e-5) : std::nullopt;
            if (way && way->Dot(at->out) > 0.0) {
                here = true;
                covered += signatureOf(side).area;
            }
        }
        if (here) {
            pieces.push_back(std::move(piece));
        }
    }
    const double area = signatureOf(face).area;
    require(!pieces.empty() && std::abs(covered - area) <= 1e-6 * area, kNotClosed);
    NamedShape result = cut(body, pieces.size() == 1 ? pieces.front() : fuseInPairs(std::move(pieces)));
    require(!result.isNull() && hasSolid(result.shape), "The edit would collapse the body or move it too far.");
    require(solidsIn(result.shape) == solidsIn(body.shape), kNotClosed);
    for (const auto& [other, name] : body.faces) {
        if (result.find(name).empty()) {
            throw FaceInTheWay("The edit would take other faces of the body away. Reduce the change or delete them first.", name);
        }
    }
    return result;
}

// The body without edges that only lie on a face and bound nothing: what the neighbours, carried on past
// their ends, leave behind where they cross the new walls. A mesh of the face would follow them.
NamedShape withoutLooseEdges(const NamedShape& body) {
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> uses;
    TopExp::MapShapesAndAncestors(body.shape, TopAbs_EDGE, TopAbs_FACE, uses);
    const auto bounds = [](const TopoDS_Shape& edge) {
        return edge.Orientation() == TopAbs_FORWARD || edge.Orientation() == TopAbs_REVERSED;
    };
    NCollection_Map<TopoDS_Shape, TopTools_ShapeMapHasher> edges; // the ones that bound a face
    for (TopExp_Explorer face(body.shape, TopAbs_FACE); face.More(); face.Next()) {
        for (TopExp_Explorer it(face.Current(), TopAbs_EDGE); it.More(); it.Next()) {
            if (bounds(it.Current())) {
                edges.Add(it.Current());
            }
        }
    }
    if (edges.Extent() == uses.Extent()) {
        return body;
    }
    const Handle(BRepTools_ReShape) change = new BRepTools_ReShape;
    for (TopExp_Explorer wire(body.shape, TopAbs_WIRE); wire.More(); wire.Next()) {
        std::vector<TopoDS_Shape> loose;
        bool all = true;
        for (TopoDS_Iterator it(wire.Current()); it.More(); it.Next()) {
            if (edges.Contains(it.Value())) {
                all = false;
            } else {
                loose.push_back(it.Value());
            }
        }
        if (all) {
            change->Remove(wire.Current());
        } else {
            for (const TopoDS_Shape& edge : loose) {
                change->Remove(edge);
            }
        }
    }
    NamedShape result;
    result.shape = change->Apply(body.shape);
    if (result.shape.IsNull() || !isValid(result.shape)) {
        return body;
    }
    // The faces are the same ones in the same order.
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> were, are;
    TopExp::MapShapes(body.shape, TopAbs_FACE, were);
    TopExp::MapShapes(result.shape, TopAbs_FACE, are);
    if (are.Extent() != were.Extent()) {
        return body;
    }
    for (const auto& [face, name] : body.faces) {
        if (const int i = were.FindIndex(face); i > 0) {
            result.add(TopoDS::Face(are(i)), name);
        }
    }
    return result;
}

// The walls of the faces moved along the surfaces of all their neighbours, as a boss along the plate it
// stands on: they stay complete. Empty when they leave them.
std::vector<TopoDS_Face> alongNeighbours(const NamedShape& body, const std::vector<TopoDS_Face>& faces, const FaceChange& change) {
    std::vector<TopoDS_Face> walls;
    if (change.kind == Kind::Move) {
        const TopLoc_Location moved(change.motion); // one for all, or edges the faces share are not the same any more
        for (const TopoDS_Face& face : faces) {
            walls.push_back(TopoDS::Face(face.Moved(moved)));
        }
    } else if (faces.size() > 1 && change.kind == Kind::Offset) {
        BRepBuilderAPI_Sewing sew;
        for (const TopoDS_Face& face : faces) {
            sew.Add(face);
        }
        sew.Perform();
        if (sew.SewedShape().IsNull()) {
            return {};
        }
        for (const double by : {change.distance, -change.distance}) {
            BRepOffsetAPI_MakeOffsetShape op;
            op.PerformBySimple(sew.SewedShape(), by);
            walls.clear();
            for (const TopoDS_Face& face : faces) {
                const TopoDS_Shape sewn = sew.IsModifiedSubShape(face) ? sew.ModifiedSubShape(face) : TopoDS_Shape(face);
                const auto made = op.IsDone() ? op.Generated(sewn) : NCollection_List<TopoDS_Shape>();
                if (made.Extent() != 1 || made.First().ShapeType() != TopAbs_FACE) {
                    break;
                }
                TopoDS_Face moved = TopoDS::Face(made.First());
                if (!facesOut(face, moved, change.distance)) {
                    break;
                }
                walls.push_back(moved);
            }
            if (walls.size() == faces.size()) {
                break;
            }
        }
        if (walls.size() != faces.size()) {
            return {};
        }
    } else {
        return {};
    }
    // Their outline has to lie on the neighbours' surfaces.
    std::vector<Handle(Geom_Surface)> beside;
    for (const TopoDS_Face& face : facesBeside(body.shape, faces)) {
        beside.push_back(BRep_Tool::Surface(face));
    }
    NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> uses;
    for (const TopoDS_Face& wall : walls) {
        TopExp::MapShapesAndAncestors(wall, TopAbs_EDGE, TopAbs_FACE, uses);
    }
    for (int i = 1; i <= uses.Extent(); ++i) {
        const TopoDS_Edge& edge = TopoDS::Edge(uses.FindKey(i));
        if (uses(i).Extent() != 1 || BRep_Tool::Degenerated(edge) || BRep_Tool::IsClosed(edge, TopoDS::Face(uses(i).First()))) {
            continue;
        }
        const BRepAdaptor_Curve curve(edge);
        const bool on = std::any_of(beside.begin(), beside.end(), [&](const Handle(Geom_Surface)& surface) {
            for (const double t : {0.0, 0.31, 0.5, 0.77, 1.0}) {
                const gp_Pnt p = curve.Value(curve.FirstParameter() + t * (curve.LastParameter() - curve.FirstParameter()));
                const GeomAPI_ProjectPointOnSurf nearest(p, surface);
                if (nearest.NbPoints() == 0 || nearest.LowerDistance() > 1e-5) {
                    return false;
                }
            }
            return true;
        });
        if (!on) {
            return {};
        }
    }
    return walls;
}

// Whether a move that way leaves the face in its own surface, as the sides next to a face pushed along its
// normal: they only get longer or shorter.
bool runsAlong(const TopoDS_Face& face, const gp_Dir& way) {
    const BRepAdaptor_Surface s(face);
    switch (s.GetType()) {
    case GeomAbs_Plane: return s.Plane().Axis().Direction().IsNormal(way, 1e-9);
    case GeomAbs_Cylinder: return s.Cylinder().Axis().Direction().IsParallel(way, 1e-7);
    case GeomAbs_SurfaceOfExtrusion: return s.Direction().IsParallel(way, 1e-7);
    default: return false;
    }
}

// The flat `face` pushed or pulled where all the faces round it run that way: what is added or cut off is
// the face drawn out straight, so none of them has to be carried on and crossed with the others.
NamedShape drawnOut(const NamedShape& body, const TopoDS_Face& face, double distance, const std::string& key) {
    const gp_Dir way = planeOfFace(face)->Axis().Direction();
    BRepPrimAPI_MakePrism prism(face, distance * gp_Vec(way), true); // a copy: the body's edges stay as they are
    require(prism.IsDone(), kNotClosed);
    NamedShape room;
    room.shape = prism.Shape();
    if (!isValid(room.shape)) { // the outline of a face read from a mesh meets less exactly than one made here
        double loose = 0.0;
        for (TopExp_Explorer it(face, TopAbs_VERTEX); it.More(); it.Next()) {
            loose = std::max(loose, BRep_Tool::Tolerance(TopoDS::Vertex(it.Current())));
        }
        ShapeFix_ShapeTolerance().LimitTolerance(room.shape, 3.0 * loose);
    }
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
        const std::vector<TopoDS_Face> sides = adjacentFaces(body.shape, edge);
        require(sides.size() == 2, kNotClosed);
        const TopoDS_Face& beside = sides[sides[0].IsSame(face) ? 1 : 0];
        require(runsAlong(beside, way), kNotClosed);
        for (const TopoDS_Shape& made : prism.Generated(edge)) {
            for (const std::string& name : made.ShapeType() == TopAbs_FACE ? body.namesOf(beside) : std::vector<std::string>()) {
                room.add(TopoDS::Face(made), name);
            }
        }
    }
    std::vector<std::string> names = body.namesOf(face);
    if (!names.empty()) {
        names.push_back(key + "/Edited(" + names.front() + ")");
    }
    for (const std::string& name : names) {
        room.add(TopoDS::Face(prism.LastShape()), name);
    }
    std::string why;
    NamedShape result = distance > 0.0 ? fuse(body, room, &why) : cut(body, room, &why);
    require(!result.isNull() && hasSolid(result.shape) && solidsIn(result.shape) == solidsIn(body.shape), kNotClosed);
    result = asWhole(body, std::move(result));
    // The face is where it should be, all of it, and the others are still there.
    const auto spot = spotOn(face);
    require(spot.has_value(), kNotClosed);
    const gp_Pln now(spot->at.Translated(distance * gp_Vec(way)), way);
    double area = 0.0;
    for (const TopoDS_Face& moved : names.empty() ? std::vector<TopoDS_Face>() : result.find(names.back())) {
        const auto plane = planeOfFace(moved);
        require(plane && plane->Axis().Direction().IsEqual(way, 1e-7) && plane->Distance(now.Location()) < 1e-6, kNotClosed);
        area += signatureOf(moved).area;
    }
    require(area >= signatureOf(face).area * (1.0 - 1e-6), kNotClosed);
    for (const auto& [other, name] : body.faces) {
        if (result.find(name).empty()) {
            throw FaceInTheWay("The edit would take other faces of the body away. Reduce the change or delete them first.", name);
        }
    }
    return result;
}

// The flat `face` with the rounds that run smoothly into it, and those that close their corners: what has to
// move with it to stay smooth. Faces that a move along its normal leaves in their own surface (the sides
// next to it, rounds that run that way) are no part of it: they only get longer or shorter.
std::vector<TopoDS_Face> withRounds(const NamedShape& body, const TopoDS_Face& face) {
    const gp_Dir way = planeOfFace(face)->Axis().Direction();
    const auto stays = [&way](const TopoDS_Face& f) {
        const BRepAdaptor_Surface s(f);
        switch (s.GetType()) {
        case GeomAbs_Plane: return true; // sides are carried on; a slanted one then says that it does not fit
        case GeomAbs_Cylinder: return s.Cylinder().Axis().Direction().IsParallel(way, 1e-7);
        case GeomAbs_SurfaceOfExtrusion: return s.Direction().IsParallel(way, 1e-7);
        default: return false;
        }
    };
    std::vector<TopoDS_Face> all{face};
    for (size_t i = 0; i < all.size() && all.size() < 200; ++i) {
        for (TopExp_Explorer it(all[i], TopAbs_EDGE); it.More(); it.Next()) {
            const TopoDS_Edge edge = TopoDS::Edge(it.Current());
            if (BRep_Tool::Degenerated(edge) || sharpEdge(body.shape, edge)) {
                continue;
            }
            for (const TopoDS_Face& next : adjacentFaces(body.shape, edge)) {
                if (!picked(all, next) && !stays(next)) {
                    all.push_back(next);
                }
            }
        }
    }
    return all;
}

// How far any point of the face can get by the change.
double travel(const TopoDS_Face& face, const FaceChange& change, double all) {
    if (change.kind == Kind::Push || change.kind == Kind::Offset) {
        return std::abs(change.distance);
    }
    if (change.kind == Kind::Replace) {
        return all;
    }
    Bnd_Box box;
    BRepBndLib::Add(face, box);
    const gp_Pnt lo = box.CornerMin(), hi = box.CornerMax();
    double most = 0.0;
    for (int k = 0; k < 8; ++k) {
        const gp_Pnt p(k & 1 ? hi.X() : lo.X(), k & 2 ? hi.Y() : lo.Y(), k & 4 ? hi.Z() : lo.Z());
        most = std::max(most, p.Distance(p.Transformed(change.motion)));
    }
    return most;
}

struct Support {
    TopoDS_Face original;
    TopoDS_Face surface;
    bool changed;
};

// The extensions can cut a solid into cells. A bore encloses an empty
// cell, but the same cylinder extended down from a boss cuts through
// material. Start with cells required by a unique outward face. Where
// one of their walls faces inwards, its other side must be material too.
struct Cell {
    NamedShape part;
    std::vector<TopoDS_Face> inward;
    bool material = false;
};

NamedShape rebuildSolid(const NamedShape& body, const std::vector<Support>& supports, const std::string& key) {
    BOPAlgo_MakerVolume op;
    op.SetNonDestructive(true);
    op.SetAvoidInternalShapes(true);
    for (const auto& support : supports) {
        op.AddArgument(support.surface);
    }
    op.Perform();
    require(!op.HasErrors() && !op.Shape().IsNull(), "The edited surfaces do not intersect cleanly.");
    std::vector<Cell> cells;
    for (TopExp_Explorer solid(op.Shape(), TopAbs_SOLID); solid.More(); solid.Next()) {
        cells.emplace_back().part.shape = solid.Current();
    }
    constexpr auto failure = "The neighbours cannot close the solid. Check for crossing faces or reduce the change.";
    for (const auto& support : supports) {
        const auto& history = op.Modified(support.surface);
        const auto names = body.namesOf(support.original);
        std::vector<Cell*> outside;
        for (auto& cell : cells) {
            bool found = false;
            for (TopExp_Explorer it(cell.part.shape, TopAbs_FACE); it.More(); it.Next()) {
                const auto face = TopoDS::Face(it.Current());
                if (!face.IsSame(support.surface) && std::none_of(history.begin(), history.end(),
                        [&](const auto& image) { return face.IsSame(image); })) {
                    continue;
                }
                if (face.Orientation() != support.surface.Orientation()) {
                    cell.inward.push_back(face);
                    continue;
                }
                found = true;
                for (const auto& name : names) {
                    cell.part.add(face, name);
                }
                if (support.changed && !names.empty()) {
                    cell.part.add(face, key + "/Edited(" + names.front() + ")");
                }
            }
            if (found) {
                outside.push_back(&cell);
            }
        }
        require(!outside.empty(), failure);
        if (outside.size() == 1) {
            outside.front()->material = true;
        }
    }
    std::vector<Cell*> pending;
    for (auto& cell : cells) {
        if (cell.material) {
            pending.push_back(&cell);
        }
    }
    while (!pending.empty()) {
        const auto* cell = pending.back();
        pending.pop_back();
        for (const auto& wall : cell->inward) {
            auto other = std::find_if(cells.begin(), cells.end(), [&](const auto& neighbour) {
                if (&neighbour != cell) {
                    for (TopExp_Explorer it(neighbour.part.shape, TopAbs_FACE); it.More(); it.Next()) {
                        if (it.Current().IsSame(wall)) {
                            return true;
                        }
                    }
                }
                return false;
            });
            require(other != cells.end(), failure);
            if (!other->material) {
                other->material = true;
                pending.push_back(&*other);
            }
        }
    }
    std::vector<NamedShape> material;
    for (auto& cell : cells) {
        if (cell.material) {
            material.push_back(std::move(cell.part));
        }
    }
    auto result = fuseInPairs(std::move(material));
    require(!result.isNull() && result.shape.ShapeType() == TopAbs_SOLID && isValid(result.shape), failure);
    // Refuse solutions that lose a wall, for example when a moved boss runs off the stock.
    for (const auto& support : supports) {
        const auto names = body.namesOf(support.original);
        require(names.empty() || !result.find(names.front()).empty(), failure);
    }
    return result;
}

} // namespace

NamedShape editFaces(const NamedShape& body, const std::vector<TopoDS_Face>& faces,
                     const FaceChange& change, const std::string& key) {
    require(!faces.empty(), "Pick the faces to edit.");
    if (change.kind == Kind::Delete) {
        return removeFaces(body, faces, change.heal);
    }
    const bool push = change.kind == Kind::Push;
    require(!push || (faces.size() == 1 && planeOfFace(faces.front())), "Push or pull one flat face.");
    const bool shifting = push || change.kind == Kind::Offset;
    require(!shifting || (std::abs(change.distance) > Precision::Confusion() &&
                          std::abs(change.distance) < kModelLimit), "Enter a non-zero distance within the model.");
    require(change.kind != Kind::Replace || !change.replacement.IsNull(), "Pick a replacement face, plane or sheet.");
    if (change.kind == Kind::Move) {
        require(std::any_of(faces.begin(), faces.end(), [&](const TopoDS_Face& face) {
            const auto plane = planeOfFace(face);
            const auto next = plane ? std::optional(plane->Transformed(change.motion)) : std::nullopt;
            return !plane || !plane->Axis().IsParallel(next->Axis(), 1e-9) ||
                   plane->Distance(next->Location()) > Precision::Confusion();
        }), "The move leaves the planes in place. Move across them or tilt them.");
    }
    const auto& box = computeStats(body.shape).bbox;
    const double all = 2 * std::hypot(box[3] - box[0], box[4] - box[1], box[5] - box[2]) +
                       (change.kind == Kind::Move ? change.motion.TranslationPart().Modulus() : 0.0);

    // Where `face` goes, carried on by `reach`.
    const auto wallOf = [&](const TopoDS_Face& face, double reach) {
        if (shifting) {
            return offset(face, change.distance, reach);
        }
        if (change.kind == Kind::Move) {
            return TopoDS::Face(extended(face, reach).Moved(TopLoc_Location(change.motion)));
        }
        TopoDS_Face wall = extended(change.replacement, reach);
        // Whichever side of the sheet looks up, it is to face the way the face does.
        const auto spot = spotOn(face);
        const auto out = spot ? outAt(wall, spot->at, Precision::Infinite()) : std::nullopt;
        if (out && out->Dot(spot->out) < 0) {
            wall.Reverse();
        }
        return wall;
    };
    const auto finished = [&](NamedShape result) {
        result = withoutLooseEdges(result);
        const auto after = computeStats(result.shape);
        require(after.volume > 0 && withinModelLimit(result.shape), "The edit would collapse the body or move it too far.");
        return result;
    };
    std::string why;
    std::optional<FaceInTheWay> blocked;
    // Each try's reason; the first is the one to tell, unless it says no more than that it did not close.
    const auto attempt = [&](const auto& make) -> std::optional<NamedShape> {
        try {
            return finished(make());
        } catch (const FaceInTheWay& e) {
            blocked = blocked ? blocked : e;
            why = why.empty() || why == kNotClosed ? e.what() : why;
        } catch (const std::runtime_error& e) {
            why = why.empty() || why == kNotClosed ? e.what() : why;
        } catch (const Standard_Failure&) {
            why = why.empty() ? kNotClosed : why;
        }
        return std::nullopt;
    };

    if (push && change.tangent) {
        const std::vector<TopoDS_Face> along = withRounds(body, faces.front());
        if (along.size() > 1) {
            FaceChange move = change;
            move.kind = Kind::Move;
            move.motion.SetTranslation(change.distance * gp_Vec(planeOfFace(faces.front())->Axis().Direction()));
            const std::vector<TopoDS_Face> walls = alongNeighbours(body, along, move);
            if (!walls.empty()) {
                if (auto done = attempt([&] { return moveWalls(body, along, walls, true, std::abs(change.distance) * 2 + 1, key); })) {
                    return *done;
                }
            }
        }
    }

    if (auto done = attempt([&] {
            const std::vector<TopoDS_Face> walls = alongNeighbours(body, faces, change);
            require(!walls.empty(), kNotClosed);
            return moveWalls(body, faces, walls, true, travel(faces.front(), change, all) * 2 + 1, key);
        })) {
        return *done;
    }

    // One face after another, each cut off by its neighbours. Not where it runs smoothly into them: moved
    // off, it would leave a step or a thin horn.
    const auto smooth = [&](const NamedShape& in, const TopoDS_Face& face) {
        for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
            const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
            if (!BRep_Tool::Degenerated(edge) && adjacentFaces(in.shape, edge).size() == 2 && !sharpEdge(in.shape, edge)) {
                return true;
            }
        }
        return false;
    };
    const auto inTurn = [&](const std::vector<TopoDS_Face>& order, double wide) {
        NamedShape now = body;
        for (const TopoDS_Face& face : order) {
            TopoDS_Face here;
            const auto names = body.namesOf(face);
            const auto spot = spotOn(face);
            for (TopExp_Explorer it(now.shape, TopAbs_FACE); it.More() && here.IsNull(); it.Next()) {
                const TopoDS_Face candidate = TopoDS::Face(it.Current());
                const auto& has = now.namesOf(candidate);
                const bool shares = std::any_of(names.begin(), names.end(), [&](const std::string& name) {
                    return std::find(has.begin(), has.end(), name) != has.end();
                });
                const auto at = shares ? spotOn(candidate) : std::nullopt;
                if (candidate.IsSame(face) || (at && outAt(face, at->at, 1e-4))) {
                    here = candidate;
                }
            }
            require(!here.IsNull() && spot, kNotClosed);
            if (smooth(now, here)) {
                try {
                    now = trimmedAt(now, here, wallOf(face, all), key);
                    continue;
                } catch (const std::runtime_error& e) {
                    require(e.what() == std::string_view(kNotClosed), e.what());
                    throw std::runtime_error("The face runs smoothly into the next one. Pick the faces it runs into as well.");
                }
            }
            const double reach = wide > 0 ? wide : travel(face, change, all) * 2 + 1;
            now = moveWalls(now, {here}, {wallOf(face, reach)}, false, reach, key);
        }
        return now;
    };
    std::vector<TopoDS_Face> backwards(faces.rbegin(), faces.rend());
    for (const double reach : {0.0, all}) {
        if (auto done = attempt([&] { return inTurn(faces, reach); })) {
            return *done;
        }
        if (faces.size() > 1) {
            if (auto done = attempt([&] { return inTurn(backwards, reach); })) {
                return *done;
            }
        }
    }

    // Where the neighbours, carried on, do not cross cleanly: round corners that run into the sides next to
    // them not quite smoothly, as read from a mesh.
    if (push) {
        if (auto done = attempt([&] { return drawnOut(body, faces.front(), change.distance, key); })) {
            return *done;
        }
    }

    // Faces that run smoothly into each other and leave their neighbours' surfaces: all at once, every
    // face of the body kept.
    if (faces.size() > 1) {
        if (auto done = attempt([&] {
                const std::vector<TopoDS_Face> neighbours = facesBeside(body.shape, faces);
                std::vector<Support> supports;
                for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
                    const TopoDS_Face face = TopoDS::Face(it.Current());
                    const bool selected = picked(faces, face);
                    supports.push_back({face, selected                    ? wallOf(face, all)
                                              : picked(neighbours, face) ? extended(face, all)
                                                                         : face,
                                        selected});
                }
                NamedShape result = rebuildSolid(body, supports, key);
                for (const auto& [face, name] : body.faces) {
                    if (picked(faces, face) || picked(neighbours, face)) {
                        continue;
                    }
                    double before = 0, after = 0;
                    for (const TopoDS_Face& f : body.find(name)) {
                        before += signatureOf(f).area;
                    }
                    for (const TopoDS_Face& f : result.find(name)) {
                        after += signatureOf(f).area;
                    }
                    require(std::abs(before - after) <= 1e-6 * std::max(1.0, before), kNotClosed);
                }
                return result;
            })) {
            return *done;
        }
    }
    if (blocked && why == blocked->what()) {
        throw *blocked;
    }
    throw std::runtime_error(why);
}

} // namespace bl::kernel
