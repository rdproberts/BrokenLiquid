#include "doc/BoardShape.h"

#include "doc/Rebuild.h"
#include "kernel/Features.h"

#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <Geom_TrimmedCurve.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Circ.hxx>

#include <QObject>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <set>
#include <stdexcept>
#include <tuple>

namespace bl::doc {
namespace {

using planar::toMm;

void require(bool ok, const QString& message) {
    if (!ok) throw std::runtime_error(message.toStdString());
}

gp_Pnt point(planar::Point p) { return {toMm(p.x), toMm(p.y), 0}; }

bool valid(BRepBuilderAPI_MakeFace& face) { return face.IsDone() && BRepCheck_Analyzer(face.Face()).IsValid(); }

// Keep the edges returned by the wire builder. Joining vertices can replace the originals.
struct Profile {
    std::vector<std::pair<TopoDS_Edge, std::string>> walls;
    std::set<std::string> names{"top", "bottom"};

    void reserve(const std::string& name) {
        require(!name.empty() && name.find_first_of("/^") == std::string::npos && names.insert(name).second,
                QObject::tr("Give each board edge, hole and part a distinct name without / or ^. Check '%1'.")
                    .arg(QString::fromStdString(name)));
    }

    TopoDS_Wire loop(const BoardShape::Loop& path) {
        const auto error = QObject::tr("Close each board outline and cut-out with joined lines and arcs.");
        require(!path.empty(), error);
        BRepBuilderAPI_MakeWire wire;
        auto previous = path.back().end;
        for (const auto& e : path) {
            require(previous == e.start && e.start != e.end && !e.id.empty(), error);
            previous = e.end;
            const auto a = point(e.start), b = point(e.end);
            if (e.via) {
                GC_MakeArcOfCircle arc(a, point(*e.via), b);
                require(arc.IsDone(), QObject::tr("Set the middle of the arc off the line between its ends."));
                wire.Add(BRepBuilderAPI_MakeEdge(arc.Value()).Edge());
            } else {
                wire.Add(BRepBuilderAPI_MakeEdge(a, b).Edge());
            }
            require(wire.IsDone(), error);
            const auto name = "outline." + e.id;
            reserve(name);
            walls.emplace_back(wire.Edge(), name);
        }
        // Normalise winding on the same plane for outer and inner boundaries.
        BRepBuilderAPI_MakeFace face(gp_Pln(gp::XOY()), wire.Wire(), true);
        require(face.IsDone(), error);
        return BRepTools::OuterWire(face.Face());
    }

    kernel::NamedShape plate(const BoardShape& board, const std::string& key) {
        require(board.thickness > 0, QObject::tr("Set a positive board thickness."));
        const auto outer = loop(board.outline);
        std::vector<TopoDS_Wire> inner;
        for (const auto& cut : board.cutouts) inner.push_back(TopoDS::Wire(loop(cut).Reversed()));
        for (const auto& hole : board.holes) {
            reserve(hole.name);
            require(hole.diameter > 0, QObject::tr("Set a positive diameter for each board hole."));
        }
        const auto face = [&](const std::vector<const BoardShape::Hole*>& holes) {
            BRepBuilderAPI_MakeFace base(gp_Pln(gp::XOY()), outer);
            for (const auto& wire : inner) base.Add(wire);
            for (const auto* hole : holes) {
                gp_Circ circle(gp_Ax2(point(hole->at), gp::DZ()), toMm(hole->diameter) / 2);
                const auto edge = BRepBuilderAPI_MakeEdge(circle).Edge();
                walls.emplace_back(edge, hole->name);
                base.Add(TopoDS::Wire(BRepBuilderAPI_MakeWire(edge).Wire().Reversed()));
            }
            return base;
        };
        std::vector<const BoardShape::Hole*> apart, across;
        for (const auto& hole : board.holes) apart.push_back(&hole);
        const auto contours = walls;
        auto base = face(apart);
        if (!valid(base)) {
            walls = contours;
            auto blank = face({});
            require(valid(blank), QObject::tr("Keep the cut-outs inside the board and clear of each other."));
            across = takeAcross(apart, blank.Face());
            base = face(apart);
            require(valid(base), QObject::tr("Keep the holes and cut-outs inside the board and clear of each other."));
        }
        auto result = extruded(base.Face(), board, key);
        drill(result, across, board, key);
        return result;
    }

    // Moves the holes that run over an edge of the board, or into another hole, out of `holes`. They
    // are usual on small modules, whose contacts are halves of plated holes.
    std::vector<const BoardShape::Hole*> takeAcross(std::vector<const BoardShape::Hole*>& holes, const TopoDS_Face& blank) const {
        const auto crosses = [&](const BoardShape::Hole& hole) {
            const auto at = point(hole.at);
            const double radius = toMm(hole.diameter) / 2 + 1e-6;
            for (const auto& [edge, name] : walls) {
                double first = 0, last = 0;
                const auto curve = BRep_Tool::Curve(edge, first, last);
                if (at.Distance(curve->Value(first)) <= radius || at.Distance(curve->Value(last)) <= radius) return true;
                const GeomAPI_ProjectPointOnCurve near(at, curve, first, last);
                if (near.NbPoints() > 0 && near.LowerDistance() <= radius) return true;
            }
            return BRepClass_FaceClassifier(blank, at, 1e-6).State() != TopAbs_IN ||
                   std::ranges::any_of(holes, [&](const auto* other) { return other != &hole && overlap(hole, *other); });
        };
        std::vector<const BoardShape::Hole*> across, apart;
        for (const auto* hole : holes) (crosses(*hole) ? across : apart).push_back(hole);
        holes = std::move(apart);
        return across;
    }

    static bool overlap(const BoardShape::Hole& a, const BoardShape::Hole& b) {
        return point(a.at).Distance(point(b.at)) <= toMm(a.diameter + b.diameter) / 2 + 1e-6;
    }

    // Holes that keep clear of each other are cut out together.
    static void drill(kernel::NamedShape& plate, std::vector<const BoardShape::Hole*> holes, const BoardShape& board,
                      const std::string& key) {
        while (!holes.empty()) {
            std::vector<const BoardShape::Hole*> now, later;
            for (const auto* hole : holes) {
                const bool waits = std::ranges::any_of(now, [&](const auto* other) { return overlap(*hole, *other); });
                (waits ? later : now).push_back(hole);
            }
            kernel::NamedShape tools;
            TopoDS_Compound all;
            BRep_Builder().MakeCompound(all);
            for (const auto* hole : now) {
                BRepPrimAPI_MakeCylinder drill(gp_Ax2(point(hole->at).Translated(gp_Vec(0, 0, -1)), gp::DZ()),
                                               toMm(hole->diameter) / 2, toMm(board.thickness) + 2);
                BRep_Builder().Add(all, drill.Shape());
                tools.add(TopoDS::Face(drill.Cylinder().LateralFace()), key + hole->name);
            }
            tools.shape = all;
            std::string error;
            auto rest = kernel::cut(plate, tools, &error);
            require(!rest.isNull(), QObject::tr("The holes at the edge of the board could not be cut. %1").arg(QString::fromStdString(error)));
            for (const auto* hole : now) {
                require(std::ranges::any_of(rest.faces, [&](const auto& face) { return face.second == key + hole->name; }),
                        QObject::tr("The hole %1 takes nothing away: it is outside the board or inside another opening.")
                            .arg(QString::fromStdString(hole->name)));
            }
            plate = std::move(rest);
            holes = std::move(later);
        }
    }

    kernel::NamedShape extruded(const TopoDS_Face& base, const BoardShape& board, const std::string& key) const {
        BRepPrimAPI_MakePrism prism(base, gp_Vec(0, 0, toMm(board.thickness)));
        kernel::NamedShape result;
        result.shape = prism.Shape();
        result.add(TopoDS::Face(prism.FirstShape()), key + "bottom");
        result.add(TopoDS::Face(prism.LastShape()), key + "top");
        for (const auto& [edge, name] : walls) {
            const auto& faces = prism.Generated(edge);
            require(faces.Extent() == 1, QObject::tr("A board edge could not be extruded. Check the outline."));
            result.add(TopoDS::Face(faces.First()), key + name);
        }
        kernel::orientAsInShape(result);
        return result;
    }
};

kernel::NamedShape box(const BoardShape::Placement& part) {
    require(part.low.x < part.high.x && part.low.y < part.high.y && part.height > 0,
            QObject::tr("Give %1 a solid or a footprint with positive width, depth and height.")
                .arg(QString::fromStdString(part.reference)));
    BRepPrimAPI_MakeBox make(point(part.low), gp_Pnt(toMm(part.high.x), toMm(part.high.y), toMm(part.height)));
    kernel::NamedShape result;
    result.shape = make.Shape();
    result.add(make.TopFace(), "");
    result.add(make.BottomFace(), "/base");
    result.add(make.LeftFace(), "/left");
    result.add(make.RightFace(), "/right");
    result.add(make.FrontFace(), "/front");
    result.add(make.BackFace(), "/back");
    kernel::orientAsInShape(result);
    return result;
}

gp_Trsf placementPose(const BoardShape::Placement& p, double thickness) {
    require(std::isfinite(p.angle), QObject::tr("Set a finite angle for each board part."));
    gp_Trsf pose;
    pose.SetRotation(gp::OZ(), std::remainder(p.angle, 360.0) * std::numbers::pi / 180.0);
    if (p.bottom) {
        gp_Trsf flip;
        flip.SetRotation(gp::OX(), std::numbers::pi);
        pose.Multiply(flip);
    }
    pose.SetTranslationPart(gp_Vec(toMm(p.at.x), toMm(p.at.y),
                                   p.bottom ? -toMm(p.offset) : thickness + toMm(p.offset)));
    return pose;
}

kernel::NamedShape placed(const kernel::NamedShape& local, const BoardShape::Placement& p,
                          double thickness, const std::string& key) {
    const TopLoc_Location location(placementPose(p, thickness));
    kernel::NamedShape result;
    result.shape = local.shape.Moved(location);
    for (const auto& [face, name] : local.faces) {
        result.add(TopoDS::Face(face.Moved(location)), key + p.identity() + name);
    }
    return result;
}

// What placed() was given: a shape that had no place of its own.
kernel::NamedShape unplaced(const kernel::NamedShape& shape, std::size_t prefix) {
    const TopLoc_Location back = shape.shape.Location().Inverted();
    kernel::NamedShape local;
    local.shape = shape.shape.Moved(back);
    for (const auto& [face, name] : shape.faces) {
        local.add(TopoDS::Face(face.Moved(back)), name.substr(prefix));
    }
    return local;
}
bool isBox(const BoardShape& board, const BoardShape::Placement& p) {
    return p.profile.empty() && !board.bodies.contains(p.body) && !board.models.contains(p.body);
}

// Whether the plate of one is that of the other. Names are part of it: the faces have them.
bool samePlate(const BoardShape& a, const BoardShape& b) {
    const auto model = [](const BoardShape& s) { return s.plateFaces.empty() ? TopoDS_Shape() : s.models.at("plate"); };
    return a.thickness == b.thickness && a.outline == b.outline && a.cutouts == b.cutouts && a.holes == b.holes &&
           a.plateFaces == b.plateFaces && model(a).IsEqual(model(b)) && a.withoutPlate == b.withoutPlate;
}

// Whether a part stands as it stood, with the same body.
bool samePart(const BoardShape& a, const BoardShape::Placement& p, const BoardShape& b, const BoardShape::Placement& q) {
    const auto body = [](const BoardShape& s, const std::string& name) {
        const auto it = s.bodies.find(name);
        return it == s.bodies.end() ? nullptr : it->second.get();
    };
    const auto model = [](const BoardShape& s, const std::string& name) {
        const auto it = s.models.find(name);
        return it == s.models.end() ? TopoDS_Shape() : it->second;
    };
    return p.at == q.at && p.angle == q.angle && p.bottom == q.bottom && p.offset == q.offset && p.height == q.height && p.low == q.low &&
           p.high == q.high && p.body == q.body && p.profile == q.profile && p.key == q.key && p.identity() == q.identity() &&
           (p.bottom || a.thickness == b.thickness) && body(a, p.body) == body(b, q.body) && model(a, p.body).IsEqual(model(b, q.body));
}

} // namespace

QUuid boardPartId(const QUuid& feature, const std::string& reference) {
    return QUuid::createUuidV5(feature, QByteArray::fromStdString(reference));
}

TopoDS_Shape boardPrism(const BoardShape::Loop& boundary, int64_t height) {
    BoardShape blank;
    blank.outline = boundary;
    blank.thickness = height;
    return Profile{}.plate(blank, "").shape;
}

void buildBoard(Feature& f, BuildState& state, const Feature* before) {
    require(bool(f.board), QObject::tr("Supply an outline and thickness for the board."));
    const BoardShape& board = *f.board;
    if (f.body.isNull()) f.body = QUuid::createUuid();
    const auto key = namingKey(f.id) + "/Board/";
    for (const auto& [name, solid] : board.models) {
        require(!name.empty() && name.find('^') == std::string::npos && !solid.IsNull() &&
                    TopExp_Explorer(solid, TopAbs_SOLID).More(),
                QObject::tr("Give each board model a name without ^ and a solid body."));
    }
    const bool known = before && before->board && before->after && before->id == f.id && before->body == f.body &&
                       (before->state == FeatureState::Ok || before->state == FeatureState::Warning);
    std::map<QUuid, const BuiltBody*> made;
    std::map<std::string_view, const BoardShape::Placement*> stood;
    if (known) {
        for (const auto& body : before->after->bodies) {
            if (body.creator == f.id) made.emplace(body.id, &body);
        }
        for (const auto& p : before->board->placements) stood.emplace(p.identity(), &p);
    }
    Profile profile;
    const auto old = made.find(f.body);
    if (board.withoutPlate) {
        // only the parts
    } else if (old != made.end() && samePlate(board, *before->board)) {
        state.bodies.push_back(*old->second);
        for (const auto& hole : board.holes) profile.reserve(hole.name);
    } else if (board.plateFaces.empty()) {
        state.bodies.push_back({f.body, f.id, profile.plate(board, key)});
    } else {
        kernel::NamedShape plate;
        plate.shape = board.models.at("plate");
        size_t index = 0;
        for (TopExp_Explorer it(plate.shape, TopAbs_FACE); it.More(); it.Next()) {
            auto role = board.plateFaces.at(index++);
            if (role.starts_with("hole:")) role = board.holes.at(std::stoul(role.substr(5))).name;
            plate.add(TopoDS::Face(it.Current()), key + role);
        }
        require(index == board.plateFaces.size(), QObject::tr("Check the stored faces of the board plate."));
        state.bodies.push_back({f.body, f.id, std::move(plate)});
    }
    if (!board.withoutPlate) {
        auto& plate = state.bodies.back();
        plate.color = board.finish ? board.finish->edge : QColor(0x2f, 0x7d, 0x55);
        plate.faceColors.clear();
        if (board.finish) {
            const auto paint = [&](const std::string& role, const QColor& color) {
                if (color != board.finish->edge) plate.faceColors.emplace_back(kernel::FaceRef{key + role, {}}, color);
            };
            paint("top", board.finish->top);
            paint("bottom", board.finish->bottom);
            for (const auto& hole : board.holes) {
                if (hole.plated) paint(hole.name, board.finish->plated);
            }
        }
    }
    std::map<std::tuple<planar::Point, planar::Point, int64_t>, kernel::NamedShape> boxes;
    std::map<std::string, kernel::NamedShape> models;
    for (const auto& p : board.placements) {
        profile.reserve(p.identity());
        const QUuid id = boardPartId(f.id, p.identity());
        const auto shared = board.bodies.find(p.body);
        if (shared != board.bodies.end() && shared->second->connections) {
            const auto pose = placementPose(p, toMm(board.thickness));
            for (auto point : *shared->second->connections) {
                point.id = QUuid::createUuidV5(id, point.id.toRfc4122());
                point.axes.Transform(pose);
                for (auto& pin : point.pins) pin.at.Transform(pose);
                state.connections.push_back(std::move(point));
            }
        }
        if (const auto was = stood.find(p.identity()); was != stood.end() && samePart(board, p, *before->board, *was->second)) {
            if (const auto body = made.find(id); body != made.end()) {
                state.bodies.push_back(*body->second);
                state.bodies.back().pieceName = QString::fromStdString(p.reference);
                continue;
            }
        }
        const kernel::NamedShape* local;
        std::optional<QColor> color;
        if (shared != board.bodies.end()) {
            local = &shared->second->shape;
            color = shared->second->color;
        } else if (!p.profile.empty()) {
            auto& shape = models[p.body];
            if (shape.isNull()) shape = kernel::namedImport(boardPrism(p.profile, p.height - p.offset), "/package");
            local = &shape;
        } else if (auto model = board.models.find(p.body); model != board.models.end()) {
            auto& shape = models[p.body];
            if (shape.isNull()) {
                shape = kernel::namedImport(model->second, "/model/" + p.body);
            }
            local = &shape;
        } else {
            auto& shape = boxes[{p.low, p.high, p.height}];
            for (auto was = stood.begin(); shape.isNull() && was != stood.end(); ++was) { // or the parts that stay would not share it
                const auto& q = *was->second;
                const auto body = made.find(boardPartId(f.id, q.identity()));
                if (body != made.end() && isBox(*before->board, q) && q.low == p.low && q.high == p.high && q.height == p.height) {
                    shape = unplaced(body->second->shape, (key + q.identity()).size());
                }
            }
            if (shape.isNull()) shape = box(p);
            local = &shape;
            color = QColor(0x3c, 0x41, 0x49);
        }
        state.bodies.push_back({id, f.id, placed(*local, p, toMm(board.thickness), key), QString::fromStdString(p.reference)});
        state.bodies.back().color = color;
        if (shared != board.bodies.end()) {
            for (const auto& [name, own] : shared->second->faces) {
                state.bodies.back().faceColors.emplace_back(kernel::FaceRef{key + p.identity() + name, {}}, own);
            }
        }
    }
    if (!board.remark.empty()) {
        f.state = FeatureState::Warning;
        f.message = QString::fromStdString(board.remark);
    }
}

} // namespace bl::doc
