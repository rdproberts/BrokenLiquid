#include "kernel/FaceEdit.h"

#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BOPAlgo_MakerVolume.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Defeaturing.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_Sewing.hxx>
#include <BRepLib.hxx>
#include <BRepOffsetAPI_MakeOffsetShape.hxx>
#include <BRep_Tool.hxx>
#include <Geom_CylindricalSurface.hxx>
#include <Geom_SphericalSurface.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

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
    BRepOffsetAPI_MakeOffsetShape op;
    op.PerformBySimple(extended(face, reach), distance);
    require(op.IsDone() && op.Shape().ShapeType() == TopAbs_FACE,
            "The offset folds over on this face. Reduce the distance.");
    return TopoDS::Face(op.Shape());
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
    const auto stats = computeStats(body.shape);
    const auto& box = stats.bbox;
    double reach = 2 * std::hypot(box[3] - box[0], box[4] - box[1], box[5] - box[2]);
    if (shifting) {
        reach += std::abs(change.distance) * 2;
    } else if (change.kind == Kind::Move) {
        reach += change.motion.TranslationPart().Modulus();
    }
    std::vector<TopoDS_Face> neighbours;
    for (const auto& face : faces) {
        for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
            const auto sides = adjacentFaces(body.shape, TopoDS::Edge(it.Current()));
            neighbours.insert(neighbours.end(), sides.begin(), sides.end());
        }
    }
    bool moved = false;
    std::vector<Support> supports;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto face = TopoDS::Face(it.Current());
        const bool selected = picked(faces, face);
        auto surface = face;
        if (!selected) {
            if (picked(neighbours, face)) {
                surface = extended(face, reach);
            }
        } else if (shifting) {
            surface = offset(face, change.distance, reach);
        } else if (change.kind == Kind::Move) {
            if (const auto plane = planeOfFace(face)) {
                const auto next = plane->Transformed(change.motion);
                moved |= !plane->Axis().IsParallel(next.Axis(), 1e-9) ||
                         plane->Distance(next.Location()) > Precision::Confusion();
            } else {
                moved = true;
            }
            surface = TopoDS::Face(extended(face, reach).Moved(TopLoc_Location(change.motion)));
        } else {
            require(!change.replacement.IsNull(), "Pick a replacement face, plane or sheet.");
            surface = extended(change.replacement, reach);
            const auto a = planeOfFace(face), b = planeOfFace(surface);
            if (a && b && a->Axis().Direction().Dot(b->Axis().Direction()) < 0) {
                surface.Reverse();
            }
        }
        supports.push_back({face, surface, selected});
    }
    require(change.kind != Kind::Move || moved, "The move leaves the planes in place. Move across them or tilt them.");
    const auto result = rebuildSolid(body, supports, key);
    const auto after = computeStats(result.shape);
    require(after.volume > 0 && withinModelLimit(result.shape), "The edit would collapse the body or move it too far.");
    return result;
}

} // namespace bl::kernel
