#include "doc/Plastic.h"

#include "doc/BoardFit.h"
#include "doc/HoleTables.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepClass_FaceClassifier.hxx>
#include <TopExp_Explorer.hxx>

#include <QCoreApplication>

#include <algorithm>
#include <numbers>
#include <stdexcept>

namespace bl::doc {
namespace {

void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

BuiltBody& bodyOf(BuildState& state, const QUuid& id) {
    const auto it = std::find_if(state.bodies.begin(), state.bodies.end(), [&](auto& b) { return b.id == id; });
    require(it != state.bodies.end(), "Pick the body to cut.");
    return *it;
}

void checkPick(Feature& f, kernel::RefStatus status) {
    require(status != kernel::RefStatus::Missing, "A face or edge is missing. Pick it again.");
    if (status != kernel::RefStatus::Exact) {
        f.state = FeatureState::Warning;
        f.message = QCoreApplication::translate("Plastic", "A face or edge was found by shape. Check the result.");
    }
}

void apply(BuiltBody& b, const kernel::NamedShape& tool, bool remove) {
    std::string why;
    auto result = remove ? kernel::cut(b.shape, tool, &why) : kernel::fuse(b.shape, tool, &why);
    require(!result.isNull() && kernel::hasSolid(result.shape), "The feature does not fit on this body.");
    const auto stats = kernel::computeStats(result.shape);
    require(stats.valid && stats.solids == 1, "The result must remain one solid. Check the face and dimensions.");
    const double change = stats.volume - kernel::computeStats(b.shape.shape).volume;
    require(remove ? change < -1e-8 : change > 1e-8,
            remove ? "The groove misses the body. Choose the mating half." : "The feature adds no material.");
    b.shape = std::move(result);
}

} // namespace

double bossCoreDiameter(const QString& size, bool pin) {
    for (auto standard : {HoleStandard::Metric, HoleStandard::Inch}) {
        if (const auto* hole = findClearance(standard, size)) {
            if (!pin) {
                return hole->clearance;
            }
            const auto separator = standard == HoleStandard::Metric ? QLatin1Char('x') : QLatin1Char('-');
            for (const auto& thread : threadSizes(standard)) {
                if (QString::fromLatin1(thread.name).section(separator, 0, 0) == size) {
                    return thread.major;
                }
            }
        }
    }
    throw std::runtime_error("Choose a hole or pin size from the size table.");
}

void buildPlastic(Feature& f, const SketchFeature* sk, BuildState& state) {
    const auto& p = f.plastic;
    const auto key = namingKey(f.id);
    if (p.kind == PlasticKind::Groove) {
        const auto it = std::find_if(state.hooks.begin(), state.hooks.end(),
                                     [&](const auto& h) { return h.id == p.hook; });
        require(it != state.hooks.end(), "Choose an earlier snap hook.");
        require(it->body != p.target, "Pick the mating body for the groove.");
        auto& target = bodyOf(state, p.target);
        apply(target, kernel::hookTool(it->axes, it->sizes, p.clearance, key), true);
        return;
    }
    require(!p.face.isNull(), "Pick a flat face.");
    std::vector<const kernel::NamedShape*> shapes;
    for (const auto& b : state.bodies) {
        shapes.push_back(&b.shape);
    }
    const auto pick = kernel::resolve(shapes, p.face);
    checkPick(f, pick.status);
    const auto owner = std::find_if(state.bodies.begin(), state.bodies.end(), [&](const auto& b) {
        for (TopExp_Explorer it(b.shape.shape, TopAbs_FACE); it.More(); it.Next()) {
            if (it.Current().IsSame(pick.face)) {
                return true;
            }
        }
        return false;
    });
    require(owner != state.bodies.end(), "The picked body is missing.");
    const auto plane = kernel::planeOfFace(pick);
    require(plane.has_value(), "Choose a flat face.");
    if (p.kind == PlasticKind::Lip) {
        using Mode = kernel::LipMode;
        std::vector<TopoDS_Edge> edges;
        for (const auto& ref : p.edges) {
            const auto resolved = kernel::resolveEdge({&owner->shape}, ref);
            checkPick(f, resolved.status);
            edges.push_back(resolved.edge);
        }
        if (p.mode != Mode::LipOnly) {
            const bool pair = p.mode == Mode::Pair;
            require(!pair || p.target != owner->id, "Choose a different body for the groove.");
            auto& target = pair ? bodyOf(state, p.target) : *owner;
            apply(target, kernel::lipTool(pick.face, edges, p, true, key + "/Groove"), true);
        }
        if (p.mode != Mode::GrooveOnly) {
            apply(*owner, kernel::lipTool(pick.face, edges, p, false, key + "/Lip"), false);
        }
        return;
    }

    const auto frame = kernel::sketchAxesOnFace(*plane);
    const auto locate = [&](const gp_Ax3& axes, double x, double y) {
        const auto point = axes.Location().Translated(x * gp_Vec(axes.XDirection()) + y * gp_Vec(axes.YDirection()));
        require(plane->Distance(point) < 1e-6 &&
                    BRepClass_FaceClassifier(pick.face, point, 1e-7).State() == TopAbs_IN,
                "Place each centre inside the selected face.");
        gp_Ax3 position = frame;
        position.SetLocation(point);
        position.Rotate(position.Axis(), p.direction * std::numbers::pi / 180);
        return position;
    };
    if (p.kind == PlasticKind::Hook) {
        require(p.positions.size() == 1, "Place the root of the snap hook.");
        const auto axes = locate(frame, p.positions.front()[0], p.positions.front()[1]);
        apply(*owner, kernel::hookTool(axes, p, 0, key), false);
        state.hooks.push_back({f.id, owner->id, axes, p});
        return;
    }
    const double diameter = bossCoreDiameter(p.size, p.pin);
    const auto boss = [&](const gp_Ax3& axes, const std::string& id) {
        owner->shape = kernel::mountingBoss(owner->shape, axes, p, diameter, key + "/Boss(" + id + ")");
    };
    if (f.boardFit) {
        QStringList notes;
        for (const auto& place : f.boardFit->places) {
            if (place.missing) {
                notes << (f.boardFit->keepMissing ? QObject::tr("%1 is missing. Boss kept.")
                                                  : QObject::tr("%1 is missing. Boss left out."))
                             .arg(QString::fromStdString(place.label));
                if (!f.boardFit->keepMissing) continue;
            }
            const gp_Dir up(place.axis[0], place.axis[1], place.axis[2]);
            require(up.Dot(frame.Direction()) > 1 - 1e-8, "Choose a base facing the underside of the board.");
            const gp_Pnt top(place.at[0], place.at[1], place.at[2]);
            const auto offset = gp_Vec(frame.Location(), top);
            auto sizes = p;
            sizes.height = offset.Dot(gp_Vec(up));
            require(sizes.height > 1e-6, "Move the board above the base.");
            auto axes = locate(frame, offset.Dot(gp_Vec(frame.XDirection())), offset.Dot(gp_Vec(frame.YDirection())));
            owner->shape = kernel::mountingBoss(owner->shape, axes, sizes, diameter, key + "/Boss(" + place.key + ")");
        }
        if (!notes.empty()) {
            f.state = FeatureState::Warning;
            f.message = notes.join(QLatin1Char(' '));
        }
    } else if (sk) {
        const auto centres = holeCentres(sk->sketch);
        require(!centres.empty(), "Put a point or circle at each boss centre.");
        for (const auto& [id, at] : centres) {
            boss(locate(sk->plane, at.x, at.y), std::to_string(id));
        }
    } else {
        require(!p.positions.empty(), "Pick boss centres or choose a sketch with points on this face.");
        for (size_t i = 0; i < p.positions.size(); ++i) {
            boss(locate(frame, p.positions[i][0], p.positions[i][1]), "Point" + std::to_string(i + 1));
        }
    }
    const auto stats = kernel::computeStats(owner->shape.shape);
    require(stats.valid && stats.solids == 1, "Check that the bosses and ribs fit the selected face.");
}

} // namespace bl::doc
