#include "doc/BoardFit.h"

#include "doc/BoardShape.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Mesher.h"
#include "kernel/ShapeInfo.h"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_GTransform.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepOffsetAPI_ThruSections.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Tool.hxx>
#include <IntCurvesFace_ShapeIntersector.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_GTrsf.hxx>
#include <gp_Circ.hxx>
#include <gp_Lin.hxx>

#include <QObject>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <numbers>

namespace bl::doc {
namespace {
using Place = BoardFit::Place;
using Profile = BoardFit::Profile;
using planar::toMm;
using nlohmann::json;

void require(bool ok, const QString& why) {
    if (!ok) throw std::runtime_error(why.toStdString());
}

std::array<double, 3> xyz(const auto& p) { return {p.X(), p.Y(), p.Z()}; }
gp_Dir dir(const std::array<double, 3>& d) { return {d[0], d[1], d[2]}; }
gp_Pnt point(const Place& p) { return {p.at[0], p.at[1], p.at[2]}; }

// Work in the connector frame. Use the union of projected triangles, so a
// notch in a model remains a notch. Empty pockets inside the outline are filled.
std::vector<planar::Ring> silhouette(const TopoDS_Shape& shape, double x, double y) {
    kernel::triangulate(shape, 0.002, 0.1, false);
    std::vector<planar::Area> triangles;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        TopLoc_Location at;
        auto mesh = BRep_Tool::Triangulation(TopoDS::Face(it.Current()), at);
        if (mesh.IsNull()) continue;
        for (int i = 1; i <= mesh->NbTriangles(); ++i) {
            planar::Ring ring;
            const auto tri = mesh->Triangle(i);
            for (int j = 1; j <= 3; ++j) {
                const auto p = mesh->Node(tri.Value(j)).Transformed(at.Transformation());
                ring.push_back({planar::fromMm(p.X() - x), planar::fromMm(p.Y() - y)});
            }
            planar::Area projected(std::move(ring));
            if (!projected.empty()) triangles.push_back(std::move(projected));
        }
    }
    auto united = planar::Area::join(triangles);
    std::vector<planar::Ring> outside;
    for (const auto& ring : united.rings()) {
        double twice = 0;
        auto prev = ring.back();
        for (auto p : ring) {
            twice += double(prev.x) * p.y - double(prev.y) * p.x;
            prev = p;
        }
        if (twice > 0) outside.push_back(ring);
    }
    require(!outside.empty(), QObject::tr("The connector has no outline in this direction."));
    return outside;
}

void connector(Place& p, const BoardShape::Placement& item, const Feature& board, const gp_Trsf& placement,
               const BoardFit& fit, const gp_Dir& normal) {
    const auto& bodies = board.after->bodies;
    const auto id = boardPartId(board.id, item.identity());
    const auto body = std::ranges::find(bodies, id, &BuiltBody::id);
    require(body != bodies.end(), QObject::tr("Reload the board with its connector bodies."));
    gp_Ax3 frame;
    frame.Rotate(gp::OZ(), item.angle * std::numbers::pi / 180);
    if (item.bottom) frame.Rotate(gp_Ax1(frame.Location(), frame.XDirection()), std::numbers::pi);
    frame.Transform(placement);
    std::array axes{frame.XDirection(), frame.YDirection(), frame.Direction()};
    int index = 0;
    if (fit.direction) {
        index = std::abs(fit.direction) - 1;
    } else {
        for (int i : {1, 2})
            if (std::abs(axes[i].Dot(normal)) > std::abs(axes[index].Dot(normal))) index = i;
    }
    gp_Dir z = axes.at(index), x = axes[index == 0 ? 1 : 0];
    if (fit.direction ? fit.direction < 0 : z.Dot(normal) < 0) z.Reverse();
    gp_Ax3 projection(gp::Origin(), z, x);
    gp_Trsf local;
    local.SetTransformation(projection);
    auto shape = BRepBuilderAPI_Transform(body->shape.shape, local * placement, true).Shape();
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    auto lo = box.CornerMin(), hi = box.CornerMax();
    auto centre = gp_Pnt((lo.XYZ() + hi.XYZ()) * 0.5);
    p.key = item.identity();
    p.label = item.reference;
    p.axis = xyz(z);
    p.across = xyz(x);
    p.at = xyz(centre.Transformed(local.Inverted()));
    p.width = hi.X() - lo.X();
    p.depth = hi.Y() - lo.Y();
    p.reach = (hi.Z() - lo.Z()) / 2;
    if (fit.profile != Profile::Rectangle) p.outline = silhouette(shape, centre.X(), centre.Y());
}

kernel::FaceRef baseFace(const PartModel& model, const Place& p) {
    kernel::FaceRef best;
    double nearest = 1e100;
    for (const auto& body : model.bodies) {
        for (const auto& [face, name] : body.named.faces) {
            const auto plane = kernel::planeOfFace(face);
            if (!plane || plane->Axis().Direction().Dot(dir(p.axis)) < 1 - 1e-8) continue;
            const auto height = gp_Vec(plane->Location(), point(p)).Dot(gp_Vec(dir(p.axis)));
            if (height <= 1e-6 || height >= nearest) continue;
            const auto at = point(p).Translated(-height * gp_Vec(dir(p.axis)));
            if (BRepClass_FaceClassifier(face, at, 1e-7).State() != TopAbs_IN) continue;
            nearest = height;
            best = kernel::referenceTo(body.named, face);
        }
    }
    return best;
}
} // namespace

QString updateBoardFit(Feature& f, const Feature& board, const gp_Trsf& placement, const PartModel& housing) {
    if (!f.boardFit || !board.board || !board.after) return QObject::tr("Build the board first.");
    try {
        const bool holes = f.type == FeatureType::Plastic;
        auto fit = *f.boardFit;
        const auto& b = *board.board;
        gp_Dir normal;
        if (!holes) {
            std::vector<const kernel::NamedShape*> shapes;
            for (const auto& body : housing.bodies) shapes.push_back(&body.named);
            auto plane = kernel::planeOfFace(kernel::resolve(shapes, f.plastic.face));
            if (!plane) return QObject::tr("Select a flat outside wall of the housing.");
            normal = plane->Axis().Direction();
        }
        for (auto& saved : fit.places) {
            Place next;
            const bool first = saved.key.empty();
            if (holes) {
                auto h = std::ranges::find_if(b.holes, [&](const auto& h) {
                    return first ? h.name == saved.label || h.reference == saved.label : h.name == saved.key;
                });
                if (h != b.holes.end()) {
                    next.key = h->name;
                    next.label = h->reference.empty() ? h->name : h->reference;
                    next.at = xyz(gp_Pnt(toMm(h->at.x), toMm(h->at.y), 0).Transformed(placement));
                    next.axis = xyz(gp::DZ().Transformed(placement));
                    next.across = xyz(gp::DX().Transformed(placement));
                }
            } else {
                auto item = std::ranges::find_if(b.placements, [&](const auto& c) {
                    return first ? c.reference == saved.label : c.identity() == saved.key;
                });
                if (item != b.placements.end()) connector(next, *item, board, placement, fit, normal);
            }
            if (!next.key.empty()) saved = std::move(next);
            else if (first) return QObject::tr("The board has no %1.").arg(QString::fromStdString(saved.label));
            else saved.missing = true;
        }
        if (fit.places.empty()) return QObject::tr("Choose at least one place on the board.");
        if (holes && f.plastic.face.isNull()) {
            f.plastic.face = baseFace(housing, fit.places.front());
            if (f.plastic.face.isNull()) return QObject::tr("Pick the inside face under the board.");
        }
        if (*f.boardFit != fit) f.boardFit = std::make_shared<BoardFit>(std::move(fit));
        return {};
    } catch (const Standard_Failure&) {
        return QObject::tr("Cannot project this connector. Check its model and direction.");
    } catch (const std::exception& e) {
        return QString::fromUtf8(e.what());
    }
}

json boardFitJson(const BoardFit& f) {
    json result{{"profile", int(f.profile)}, {"clearance", f.clearance}, {"radius", f.radius},
                {"step", f.step}, {"chamfer", f.chamfer}, {"direction", f.direction}, {"keep", f.keepMissing}};
    for (const auto& p : f.places) {
        json item{{"key", p.key}, {"label", p.label}, {"at", p.at}, {"axis", p.axis}, {"across", p.across},
                  {"width", p.width}, {"depth", p.depth}, {"reach", p.reach}, {"missing", p.missing}};
        for (const auto& ring : p.outline) {
            json points = json::array();
            for (auto v : ring) points.push_back({v.x, v.y});
            item["outline"].push_back(std::move(points));
        }
        result["places"].push_back(std::move(item));
    }
    return result;
}

std::shared_ptr<const BoardFit> readBoardFit(const json& j) {
    auto fit = std::make_shared<BoardFit>();
    int profile = j.at("profile");
    fit->direction = j.at("direction");
    require(profile >= 0 && profile <= 2 && fit->direction >= -3 && fit->direction <= 3,
            QObject::tr("Invalid opening profile or direction."));
    fit->profile = Profile(profile);
    fit->clearance = j.at("clearance");
    fit->radius = j.at("radius");
    fit->step = j.at("step");
    fit->chamfer = j.at("chamfer");
    fit->keepMissing = j.at("keep");
    for (const auto& item : j.at("places")) {
        auto& p = fit->places.emplace_back();
        item.at("key").get_to(p.key);
        item.at("label").get_to(p.label);
        item.at("at").get_to(p.at);
        item.at("axis").get_to(p.axis);
        item.at("across").get_to(p.across);
        p.width = item.at("width");
        p.depth = item.at("depth");
        p.reach = item.at("reach");
        p.missing = item.at("missing");
        if (item.contains("outline")) {
            for (const auto& loop : item.at("outline")) {
                auto& ring = p.outline.emplace_back();
                for (const auto& xy : loop) ring.push_back({xy.at(0).get<int64_t>(), xy.at(1).get<int64_t>()});
            }
        }
    }
    return fit;
}

namespace {
TopoDS_Wire profile(const Place& p, const BoardFit& fit, const gp_Ax2& frame, double extra, size_t loop) {
    const double margin = fit.clearance + extra;
    const auto at = [&](double x, double y) {
        return frame.Location().Translated(x * gp_Vec(frame.XDirection()) + y * gp_Vec(frame.YDirection()));
    };
    if (fit.profile == Profile::Round) {
        double radius = 0;
        for (const auto& ring : p.outline)
            for (auto v : ring) radius = std::max(radius, std::hypot(toMm(v.x), toMm(v.y)));
        const double r = (radius > 0 ? radius : std::hypot(p.width, p.depth) / 2) + margin;
        return BRepBuilderAPI_MakeWire(BRepBuilderAPI_MakeEdge(gp_Circ(frame, r)).Edge()).Wire();
    }
    if (fit.profile == Profile::Outline) {
        auto shape = planar::Area(p.outline.at(loop)).offset(planar::fromMm(margin), planar::Corner::Square);
        require(shape.rings().size() == 1, QObject::tr("Reduce the clearance or use a rectangular opening."));
        BRepBuilderAPI_MakePolygon polygon;
        for (auto v : shape.rings().front()) polygon.Add(at(toMm(v.x), toMm(v.y)));
        polygon.Close();
        return polygon.Wire();
    }
    const double w = p.width / 2 + margin, h = p.depth / 2 + margin;
    const double r = fit.radius > 0 ? fit.radius + extra : 0;
    require(r < std::min(w, h), QObject::tr("Reduce the corner radius to less than half the opening."));
    BRepBuilderAPI_MakeWire wire;
    auto line = [&](double x, double y, double u, double v) {
        wire.Add(BRepBuilderAPI_MakeEdge(at(x, y), at(u, v)).Edge());
    };
    auto corner = [&](double x, double y, int i) {
        if (r == 0) return;
        auto centre = frame;
        centre.SetLocation(at(x, y));
        const double quarter = std::numbers::pi / 2;
        wire.Add(BRepBuilderAPI_MakeEdge(gp_Circ(centre, r), quarter * i, quarter * (i + 1)).Edge());
    };
    line(w, -h + r, w, h - r);
    corner(w - r, h - r, 0);
    line(w - r, h, -w + r, h);
    corner(-w + r, h - r, 1);
    line(-w, h - r, -w, -h + r);
    corner(-w + r, -h + r, 2);
    line(-w + r, -h, w - r, -h);
    corner(w - r, -h + r, 3);
    return wire.Wire();
}

// Shear along the plug axis so the ends lie parallel to the selected wall.
// Looking down the plug the opening still has its specified size.
TopoDS_Shape tilted(const TopoDS_Shape& tool, const gp_Ax2& at, const gp_Dir& normal) {
    const auto z = at.Direction();
    const auto dot = z.Dot(normal);
    if (dot > 1 - 1e-12) return tool;
    const auto slope = z.XYZ() - normal.XYZ() / dot;
    gp_GTrsf shear;
    for (int i = 1; i <= 3; ++i)
        for (int j = 1; j <= 3; ++j)
            shear.SetValue(i, j, (i == j ? 1 : 0) + z.Coord(i) * slope.Coord(j));
    shear.SetTranslationPart(-slope.Dot(at.Location().XYZ()) * z.XYZ());
    return BRepBuilderAPI_GTransform(tool, shear, true).Shape();
}

void opening(kernel::NamedShape& body, IntCurvesFace_ShapeIntersector& hits,
             const TopoDS_Face& face, const gp_Pln& plane,
             const BoardFit& fit, const Place& p, const std::string& key, QStringList& notes) {
    const auto name = QString::fromStdString(p.label);
    auto axis = dir(p.axis);
    const auto normal = plane.Axis().Direction();
    const auto dot = axis.Dot(normal);
    require(dot > 1e-5, QObject::tr("Aim %1 towards the outside of the selected wall.").arg(name));
    const auto distance = gp_Vec(point(p), plane.Location()).Dot(gp_Vec(normal)) / dot;
    const auto outside = point(p).Translated(distance * gp_Vec(axis));
    require(BRepClass_FaceClassifier(face, outside, 1e-7).State() == TopAbs_IN,
            QObject::tr("%1 misses this wall. Choose another face or direction.").arg(name));
    // Stop at the next face, leaving the far wall of a hollow housing intact.
    hits.Perform(gp_Lin(outside, axis.Reversed()), 1e-6, 1e8);
    double depth = 1e8;
    for (int i = 1; i <= hits.NbPnt(); ++i) {
        if (hits.WParameter(i) > 1e-6) depth = std::min(depth, hits.WParameter(i));
    }
    require(depth < 1e8, QObject::tr("Cannot find the inside of the wall at %1.").arg(name));
    const auto gap = std::max(distance - depth, -distance) - p.reach;
    if (gap > 1e-6)
        notes << QObject::tr("%1 does not reach the wall. Gap %2 mm.").arg(name).arg(gap, 0, 'f', 2);
    const auto recess = std::max(fit.step, fit.chamfer);
    require(recess < depth * dot, QObject::tr("Use a step or chamfer smaller than the wall thickness at %1.").arg(name));
    const gp_Ax2 frame(outside, axis, dir(p.across));
    const auto count = fit.profile == Profile::Outline ? p.outline.size() : size_t(1);
    require(count > 0, QObject::tr("Choose the outline of %1 again.").arg(name));
    for (size_t i = 0; i < count; ++i) {
        auto wire = [&](double along, double extra) {
            auto at = frame;
            at.Translate(along * gp_Vec(axis));
            return profile(p, fit, at, extra, i);
        };
        auto cut = [&](const TopoDS_Shape& tool, const char* role) {
            const auto cutter = kernel::namedImport(tilted(tool, frame, normal),
                                                    key + "/" + role + std::to_string(i));
            auto result = kernel::cut(body, cutter);
            require(!result.isNull() && kernel::hasSolid(result.shape),
                    QObject::tr("Cannot cut the opening for %1. Check the wall and clearance.").arg(name));
            body = std::move(result);
        };
        constexpr double over = 1e-4; // extend across coincident faces by a modelling tolerance
        if (recess > 0) {
            if (fit.step > 0) {
                const auto land = BRepBuilderAPI_MakeFace(wire(over, fit.step), true).Face();
                cut(BRepPrimAPI_MakePrism(land, -(fit.step / dot + over) * gp_Vec(axis)).Shape(), "Step");
            } else {
                BRepOffsetAPI_ThruSections bevel(true, true);
                bevel.AddWire(wire(-fit.chamfer / dot, 0));
                bevel.AddWire(wire(over, fit.chamfer + over * dot));
                bevel.Build();
                require(bevel.IsDone(), QObject::tr("The chamfer does not fit %1.").arg(name));
                cut(bevel.Shape(), "Chamfer");
            }
        }
        const auto end = BRepBuilderAPI_MakeFace(wire(over, 0), true).Face();
        cut(BRepPrimAPI_MakePrism(end, -(depth + 2 * over) * gp_Vec(axis)).Shape(), "Through");
    }
}
} // namespace

void buildOpenings(Feature& f, BuildState& state) {
    require(f.boardFit && !f.boardFit->places.empty(), QObject::tr("Choose at least one connector."));
    const auto& fit = *f.boardFit;
    require(fit.clearance >= 0 && fit.radius >= 0 && fit.step >= 0 && fit.chamfer >= 0 &&
                !(fit.step > 0 && fit.chamfer > 0),
            QObject::tr("Use non-negative sizes and choose either a step or a chamfer."));
    std::vector<const kernel::NamedShape*> shapes;
    for (const auto& b : state.bodies) shapes.push_back(&b.shape);
    const auto pick = kernel::resolve(shapes, f.plastic.face);
    const auto plane = kernel::planeOfFace(pick);
    require(plane.has_value(), QObject::tr("Choose a flat outside wall."));
    for (auto& b : state.bodies) {
        bool owner = false;
        for (TopExp_Explorer it(b.shape.shape, TopAbs_FACE); it.More(); it.Next())
            if (it.Current().IsSame(pick.face)) owner = true;
        if (!owner) continue;
        // Measure on the original wall. An earlier opening may overlap the
        // next centre, in which case a ray there would hit the opposite wall.
        IntCurvesFace_ShapeIntersector hits;
        hits.Load(b.shape.shape, 1e-7);
        QStringList notes;
        for (const auto& p : fit.places) {
            if (p.missing) {
                notes << (fit.keepMissing ? QObject::tr("%1 is missing. Opening kept.")
                                         : QObject::tr("%1 is missing. Opening left out."))
                             .arg(QString::fromStdString(p.label));
                if (!fit.keepMissing) continue;
            }
            opening(b.shape, hits, pick.face, *plane, fit, p, namingKey(f.id) + "/Opening/" + p.key, notes);
        }
        require(kernel::isValid(b.shape.shape), QObject::tr("Check the space between the openings."));
        if (!notes.empty()) {
            f.state = FeatureState::Warning;
            f.message = notes.join(QLatin1Char(' '));
        }
        return;
    }
    throw std::runtime_error(QObject::tr("Pick a wall of the housing.").toStdString());
}

} // namespace bl::doc
