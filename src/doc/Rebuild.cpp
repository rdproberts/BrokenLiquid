#include "doc/Rebuild.h"
#include "doc/Surface.h"

#include "doc/Configurations.h"
#include "doc/BoardFit.h"
#include "doc/BoardShape.h"
#include "doc/Connection.h"
#include "doc/FindPins.h"
#include "doc/Route.h"
#include "doc/Fitting.h"
#include "doc/Equations.h"
#include "doc/PatternLayout.h"
#include "doc/Plastic.h"
#include "doc/Weld.h"
#include "doc/ThinProfile.h"
#include "core/Units.h"
#include "kernel/Faults.h"
#include "kernel/Curves.h"
#include "kernel/Emboss.h"
#include "kernel/Joints.h"
#include "kernel/Threads.h"
#include "kernel/Features.h"
#include "kernel/Inside.h"
#include "kernel/ShapeInfo.h"
#include "kernel/SplitScale.h"
#include "sketch/Operations.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepClass_FaceClassifier.hxx>
#include <BRepIntCurveSurface_Inter.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <Standard_Failure.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <NCollection_DataMap.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <Bnd_Box.hxx>
#include <Geom2d_Curve.hxx>
#include <gp.hxx>
#include <gp_Ax1.hxx>
#include <gp_Lin.hxx>
#include <gp_Pln.hxx>

#include <QCoreApplication>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <array>
#include <functional>
#include <chrono>
#include <climits>
#include <exception>
#include <limits>
#include <map>
#include <cstdlib>
#include <numbers>
#include <set>
#include <string_view>

namespace bl::doc {
namespace {

QString tr(const char* text, const char* disambiguation = nullptr, int n = -1) {
    return QCoreApplication::translate("bl::doc::Rebuild", text, disambiguation, n);
}

bool samePlane(const gp_Ax3& a, const gp_Ax3& b) {
    return a.Location().IsEqual(b.Location(), 0.0) && a.Direction().IsEqual(b.Direction(), 0.0) &&
           a.XDirection().IsEqual(b.XDirection(), 0.0);
}

// Did anything that feeds the rebuild change in a sketch? (A sketch on a face gets its plane from
// the rebuild, so only the face reference counts there.)
bool sameSketchInput(const SketchFeature* a, const SketchFeature* b) {
    if (!a || !b) {
        return a == b;
    }
    if (!(a->sketch == b->sketch) || a->face != b->face || a->onPlane != b->onPlane) {
        return false;
    }
    return a->face || !a->onPlane.isNull() || samePlane(a->plane, b->plane);
}

// Every sketch has a history entry and every sketch entry a sketch.
void normalizeHistory(PartModel& m) {
    std::erase_if(m.features, [&m](const Feature& f) { return f.type == FeatureType::Sketch && !m.sketch(f.id); });
    for (const SketchFeature& s : m.sketches) {
        if (!m.feature(s.id)) {
            Feature f;
            f.id = s.id;
            f.type = FeatureType::Sketch;
            if (m.rollback >= 0 && m.rollback <= static_cast<int>(m.features.size())) {
                m.features.insert(m.features.begin() + m.rollback, f);
                ++m.rollback; // new work goes above the bar, which stays below it
            } else {
                m.features.push_back(f);
            }
        }
    }
    if (m.rollback >= static_cast<int>(m.features.size())) {
        m.rollback = -1;
    }
}

std::vector<const kernel::NamedShape*> shapesOf(const BuildState& state) {
    std::vector<const kernel::NamedShape*> out;
    for (const BuiltBody& b : state.bodies) {
        out.push_back(&b.shape);
    }
    return out;
}

void setError(Feature& f, const QString& text) {
    f.state = FeatureState::Error;
    f.message = text;
}

void buildImport(Feature& f, BuildState& state) {
    if (f.import.shape.IsNull()) {
        setError(f, tr("The imported shape is empty."));
        return;
    }
    if (f.body.isNull()) {
        f.body = QUuid::createUuid();
    }
    state.bodies.push_back({f.body, f.id, kernel::namedImport(f.import.shape, namingKey(f.id))});
}

void buildSketch(PartModel& m, Feature& f, const BuildState& state) {
    SketchFeature* s = m.sketch(f.id);
    if (s && !s->onPlane.isNull()) {
        // On a reference plane: the sketch takes the plane's axes as they are now.
        const auto it = std::find_if(state.planes.begin(), state.planes.end(),
                                     [&](const BuiltPlane& p) { return p.id == s->onPlane; });
        if (it == state.planes.end()) {
            setError(f, tr("The plane this sketch is on is gone or failed. Edit the sketch plane or delete the sketch."));
            return;
        }
        s->plane = it->axes;
        return;
    }
    if (!s || !s->face) {
        return;
    }
    const kernel::Resolved r = kernel::resolve(shapesOf(state), *s->face);
    if (r.status == kernel::RefStatus::Missing) {
        setError(f, tr("The face this sketch is on is gone. Edit the sketch plane or delete the sketch."));
        return;
    }
    const std::optional<gp_Pln> plane = kernel::planeOfFace(r);
    if (!plane) {
        setError(f, tr("The face this sketch is on is no longer flat."));
        return;
    }
    s->plane = kernel::followFace(s->plane, *plane);
    if (r.status != kernel::RefStatus::Exact) {
        f.state = FeatureState::Warning;
        f.message = r.status == kernel::RefStatus::Ambiguous
                        ? tr("The face this sketch is on was split; the sketch is on the closest part.")
                        : tr("The face this sketch is on was replaced; the sketch is on a face that looks the same.");
    }
}

// Where to look for a thread: half way down, on its axis (in the bore) and at its major diameter
// (in the material it is cut into).
struct ThreadProbes {
    gp_Pnt bore, material;
};
ThreadProbes threadProbes(const BuiltThread& t) {
    const gp_Dir across = std::abs(t.axis.Direction().X()) < 0.9 ? t.axis.Direction().Crossed(gp::DX())
                                                                   : t.axis.Direction().Crossed(gp::DY());
    const gp_Pnt mid = t.axis.Location().Translated(gp_Vec(t.axis.Direction()) * (0.5 * t.length));
    const auto out = [&](double diameter) { return mid.Translated(gp_Vec(across) * (0.5 * diameter)); };
    if (t.external) {
        return {out(1.02 * t.diameter), out(0.98 * t.minor)};
    }
    return {mid, out(t.cosmetic ? t.diameter : 1.02 * t.diameter)}; // past the groove of a modelled one
}

// Whether points lie in the bodies' material: each body is got ready once, when first
// needed, for all the points asked about.
class Material {
public:
    explicit Material(const std::vector<BuiltBody>& bodies) : m_bodies(bodies), m_solids(bodies.size()) {}

    // In body `i` (or on its surface, with `orOn`).
    bool in(size_t i, const gp_Pnt& at, bool orOn) {
        if (m_bodies[i].isSurface()) {
            return false;
        }
        std::unique_ptr<kernel::Inside>& solid = m_solids[i];
        if (!solid) {
            solid = std::make_unique<kernel::Inside>(m_bodies[i].shape.shape);
        }
        const TopAbs_State where = solid->at(at, 1e-6);
        return where == TopAbs_IN || (orOn && where == TopAbs_ON);
    }
    bool inAny(const gp_Pnt& at, bool orOn) {
        for (size_t i = 0; i < m_bodies.size(); ++i) {
            if (in(i, at, orOn)) {
                return true;
            }
        }
        return false;
    }

private:
    const std::vector<BuiltBody>& m_bodies;
    std::vector<std::unique_ptr<kernel::Inside>> m_solids;
};

// The cosmetic threads of tapped holes in `bodies[body]` (indices into `threads`): those whose
// thread (half way down, at its major diameter) lies in its material.
std::vector<size_t> threadsIn(const std::vector<BuiltThread>& threads, const std::vector<BuiltBody>& bodies,
                              size_t body) {
    std::vector<size_t> out;
    Material material(bodies);
    for (size_t i = 0; i < threads.size(); ++i) {
        if (material.in(body, threadProbes(threads[i]).material, true)) {
            out.push_back(i);
        }
    }
    return out;
}

// Drops the threads whose hole is gone: filled in, or the material around it cut or combined away.
// With `region`, only the threads there are looked at (what a tool could have changed).
void dropLostThreads(BuildState& state, const Bnd_Box* region) {
    Material material(state.bodies);
    std::erase_if(state.threads, [&](const BuiltThread& t) {
        const ThreadProbes at = threadProbes(t);
        if (region && region->IsOut(at.bore) && region->IsOut(at.material)) {
            return false;
        }
        return material.inAny(at.bore, false) || !material.inAny(at.material, true);
    });
}

void dropLostThreads(BuildState& state, const TopoDS_Shape& tool) {
    if (state.threads.empty()) {
        return;
    }
    Bnd_Box box;
    BRepBndLib::Add(tool, box);
    box.Enlarge(1e-3);
    dropLostThreads(state, &box);
}

// `thread` moved, turned or mirrored by `trsf`, as made by `feature`.
BuiltThread movedThread(const BuiltThread& t, const gp_Trsf& trsf, const QUuid& feature) {
    BuiltThread moved = t;
    moved.feature = feature;
    moved.axis = t.axis.Transformed(trsf);
    return moved;
}

// The threads a feature's tapped holes made.
std::vector<BuiltThread> threadsOf(const BuildState& state, const QUuid& feature) {
    std::vector<BuiltThread> out;
    for (const BuiltThread& t : state.threads) {
        if (t.feature == feature) {
            out.push_back(t);
        }
    }
    return out;
}

// How far down `axis` (within `limit`) the bodies' material goes: where a through hole comes out.
double materialDepth(const BuildState& state, const gp_Ax1& axis, double limit) {
    double deepest = 0.0;
    for (const BuiltBody& b : state.bodies) {
        if (b.isSurface()) {
            continue;
        }
        BRepIntCurveSurface_Inter hits;
        for (hits.Init(b.shape.shape, gp_Lin(axis), 1e-7); hits.More(); hits.Next()) {
            if (hits.W() > 0.0 && hits.W() <= limit) {
                deepest = std::max(deepest, hits.W());
            }
        }
    }
    return deepest > 0.0 ? deepest : limit;
}

// Distance from `origin` to the far side of all bodies, along `direction` (with some to spare).
std::optional<double> throughAllLength(const BuildState& state, const gp_Pnt& origin, const gp_Dir& direction) {
    Bnd_Box box;
    for (const BuiltBody& b : state.bodies) {
        if (!b.isSurface()) {
            BRepBndLib::Add(b.shape.shape, box);
        }
    }
    if (box.IsVoid()) {
        return std::nullopt;
    }
    double x0, y0, z0, x1, y1, z1;
    box.Get(x0, y0, z0, x1, y1, z1);
    double far = -std::numeric_limits<double>::infinity();
    for (int i = 0; i < 8; ++i) {
        const gp_Pnt corner(i & 1 ? x1 : x0, i & 2 ? y1 : y0, i & 4 ? z1 : z0);
        far = std::max(far, gp_Vec(origin, corner).Dot(gp_Vec(direction)));
    }
    if (far <= 1e-6) {
        return std::nullopt;
    }
    return far + 1.0 + 0.01 * std::sqrt(box.SquareExtent());
}

// A copy of a tapped hole's thread (`trsf` from the original), before the copy is cut: in a
// through-all hole it goes as deep as the material where the copy is, not where the original was.
BuiltThread copiedThread(const BuildState& state, const BuiltThread& t, const gp_Trsf& trsf, const QUuid& feature) {
    BuiltThread copy = movedThread(t, trsf, feature);
    if (copy.throughAll) {
        const double reach =
            throughAllLength(state, copy.axis.Location(), copy.axis.Direction()).value_or(t.length);
        copy.length = std::min(copy.depth, materialDepth(state, copy.axis, reach));
    }
    return copy;
}

} // namespace

kernel::NamedShape extrudeTool(const SketchFeature& sk, const ExtrudeParams& p, const BuildState& state,
                               const std::string& featureKey, QString* error) {
    auto fail = [error](const QString& text) {
        if (error) {
            *error = text;
        }
        return kernel::NamedShape{};
    };
    ThinProfile thin;
    if (!thin.prepare(sk.sketch, p.thin, 0, error)) {
        return {};
    }
    const auto& drawing = p.thin.enabled ? thin.drawing : sk.sketch;
    const auto& contours = thin.contours;
    const auto& regions = thin.regions;
    if (regions.empty()) {
        return fail(tr("Close the sketch or enable Thin to extrude open curves."));
    }
    const bool twoWays = p.direction2 && p.end != EndCondition::MidPlane;
    if (((p.end == EndCondition::Blind || p.end == EndCondition::MidPlane) && !(p.depth >= 0.0)) ||
        (twoWays && !(p.depth2 >= 0.0))) {
        return fail(tr("The depth cannot be negative. Use Reverse direction for the other side."));
    }
    const gp_Dir normal = p.reverse ? sk.plane.Direction().Reversed() : sk.plane.Direction();
    const gp_Pnt origin = sk.plane.Location();
    double start = 0.0;
    double length = p.depth;
    TopoDS_Face upTo; // Up To Surface, when the surface is not a plane parallel to the sketch
    switch (p.end) {
    case EndCondition::Blind: break;
    case EndCondition::MidPlane: start = -0.5 * p.depth; break;
    case EndCondition::ThroughAll: {
        const std::optional<double> l = throughAllLength(state, origin, normal);
        if (!l) {
            return fail(tr("Through All needs a body on that side of the sketch."));
        }
        length = *l;
        break;
    }
    case EndCondition::UpToVertex: {
        if (!p.upToPoint.isSet()) {
            return fail(tr("Pick the corner or point to extrude up to."));
        }
        QString why;
        const std::optional<gp_Pnt> at = resolvePoint(p.upToPoint, state, &why);
        if (!at) {
            return fail(why);
        }
        length = gp_Vec(origin, *at).Dot(gp_Vec(normal));
        if (length <= 1e-7) {
            return fail(tr("The point is level with the sketch or behind it. Tick Reverse direction, or pick "
                           "another point."));
        }
        break;
    }
    case EndCondition::UpToSurface: {
        std::optional<gp_Pln> flat;
        if (p.upToFace) {
            const kernel::Resolved r = kernel::resolve(shapesOf(state), *p.upToFace);
            if (r.status == kernel::RefStatus::Missing) {
                return fail(tr("The face to extrude up to is gone. Edit the feature and pick it again."));
            }
            upTo = r.face;
            flat = kernel::planeOfFace(r.face);
        } else if (!p.limitSurface.IsNull()) {
            upTo = p.limitSurface;
            flat = kernel::planeOfFace(upTo);
        } else {
            QString why;
            const std::optional<gp_Ax3> plane = resolvePlane(p.upToPlane, state, &why);
            if (!plane) {
                return fail(why);
            }
            flat = gp_Pln(*plane);
            upTo = BRepBuilderAPI_MakeFace(*flat).Face();
        }
        const auto behind = [&] {
            return fail(tr("The surface is behind the sketch. Tick Reverse direction, or pick another surface."));
        };
        if (flat && flat->Axis().Direction().IsParallel(normal, 1e-9)) {
            // A parallel plane: just a depth.
            length = gp_Vec(origin, flat->Location()).Dot(gp_Vec(normal));
            if (length <= 1e-7) {
                return behind();
            }
            upTo.Nullify();
            break;
        }
        // Far enough to pass the surface (as beyond as it reaches) and every body; trimmed after.
        Bnd_Box box;
        for (const BuiltBody& b : state.bodies) {
            if (!b.isSurface()) {
                BRepBndLib::Add(b.shape.shape, box);
            }
        }
        if (!flat) {
            BRepBndLib::Add(upTo, box);
        }
        double beyond = 1.0;
        if (!box.IsVoid()) {
            double x0, y0, z0, x1, y1, z1;
            box.Get(x0, y0, z0, x1, y1, z1);
            for (int i = 0; i < 8; ++i) {
                const gp_Pnt corner(i & 1 ? x1 : x0, i & 2 ? y1 : y0, i & 4 ? z1 : z0);
                beyond = std::max(beyond, gp_Vec(origin, corner).Dot(gp_Vec(normal)));
            }
            beyond += 1.0 + 0.01 * std::sqrt(box.SquareExtent());
        }
        if (flat) {
            // Also past the tilted plane from every point of the profile (within `radius` of the
            // sketch origin).
            const double across = std::abs(flat->Axis().Direction().Dot(normal));
            if (across < 1e-6) {
                return fail(tr("The plane runs along the extrusion, so the extrusion never reaches it."));
            }
            double radius = 0.0;
            for (const int index : regions) {
                for (const sketch::P2& q : contours.regions[static_cast<size_t>(index)].outer.polygon) {
                    radius = std::max(radius, std::hypot(q.x, q.y));
                }
            }
            const double gap = std::abs(gp_Vec(origin, flat->Location()).Dot(gp_Vec(flat->Axis().Direction())));
            beyond = std::max(beyond, (gap + radius) / across + 1.0);
        }
        length = beyond;
        break;
    }
    }
    if (twoWays) {
        start -= p.depth2;
        length += p.depth2;
    }
    if (length <= 1e-7) {
        return fail(tr("The depth must be more than zero."));
    }
    gp_Ax3 plane = sk.plane;
    plane.Translate(gp_Vec(normal) * start);

    std::string message;
    const kernel::Profile profile = kernel::buildProfile(drawing, plane, contours, regions, &message);
    if (profile.empty()) {
        return fail(tr("The sketch cannot be extruded: %1.").arg(QString::fromStdString(message)));
    }
    kernel::NamedShape tool = kernel::extrude(profile, normal, length, featureKey, namingKey(sk.id), &message);
    if (tool.isNull()) {
        return fail(tr("The extrusion failed: %1.").arg(QString::fromStdString(message)));
    }
    if (!upTo.IsNull()) {
        tool = kernel::trimByFace(tool, upTo, featureKey, &message);
        if (tool.isNull()) {
            return fail(tr("The extrusion cannot end on the surface: %1.").arg(QString::fromStdString(message)));
        }
    }
    if (p.thin.enabled) {
        thin.nameFaces(tool, featureKey, namingKey(sk.id));
        if (p.thin.capEnds && !thin.capExtrude(tool, plane, normal, length, upTo, featureKey, error)) {
            return {};
        }
    }
    if (std::abs(p.draft) > 1e-9) {
        if (std::abs(p.draft) >= 89.0) {
            return fail(tr("The draft angle must be less than 89 degrees."));
        }
        // The sides lean about where they cross the sketch plane.
        std::vector<TopoDS_Face> sides;
        const std::string side = featureKey + "/Side(";
        for (const auto& [face, name] : tool.faces) {
            if (name.compare(0, side.size(), side) == 0) {
                sides.push_back(face);
            }
        }
        tool = kernel::draftExtrusion(tool, sides, gp_Pln(origin, normal), normal, p.draft, featureKey, &message);
        if (tool.isNull()) {
            return fail(tr("The draft failed: %1.").arg(QString::fromStdString(message)));
        }
    }
    if (p.cut && p.flipSide) {
        // Flip side to cut: a slab between the same ends, reaching past every body, less the
        // extrusion; what is outside the contours goes.
        Bnd_Box box;
        for (const BuiltBody& b : state.bodies) {
            if (!b.isSurface()) {
                BRepBndLib::Add(b.shape.shape, box);
            }
        }
        if (box.IsVoid()) {
            return fail(tr("There is no body to cut yet."));
        }
        BRepBndLib::Add(tool.shape, box);
        double x0, y0, z0, x1, y1, z1;
        box.Get(x0, y0, z0, x1, y1, z1);
        double u0 = std::numeric_limits<double>::infinity(), u1 = -u0, v0 = u0, v1 = -u0;
        for (int i = 0; i < 8; ++i) {
            const gp_Vec to(plane.Location(), gp_Pnt(i & 1 ? x1 : x0, i & 2 ? y1 : y0, i & 4 ? z1 : z0));
            const double u = to.Dot(gp_Vec(plane.XDirection())), v = to.Dot(gp_Vec(plane.YDirection()));
            u0 = std::min(u0, u);
            u1 = std::max(u1, u);
            v0 = std::min(v0, v);
            v1 = std::max(v1, v);
        }
        const double margin = 1.0 + 0.01 * std::sqrt(box.SquareExtent());
        kernel::Profile around;
        around.faces.push_back(
            BRepBuilderAPI_MakeFace(gp_Pln(plane), u0 - margin, u1 + margin, v0 - margin, v1 + margin).Face());
        kernel::NamedShape slab = kernel::extrude(around, normal, length, featureKey, namingKey(sk.id), &message);
        if (slab.isNull()) {
            return fail(tr("The extrusion failed: %1.").arg(QString::fromStdString(message)));
        }
        for (TopExp_Explorer it(slab.shape, TopAbs_FACE); it.More(); it.Next()) {
            if (slab.namesOf(TopoDS::Face(it.Current())).empty()) {
                slab.add(TopoDS::Face(it.Current()), featureKey + "/Outside"); // never on a body: past them all
            }
        }
        if (!upTo.IsNull()) {
            slab = kernel::trimByFace(slab, upTo, featureKey, &message);
            if (slab.isNull()) {
                return fail(tr("The extrusion cannot end on the surface: %1.").arg(QString::fromStdString(message)));
            }
        }
        tool = kernel::cut(slab, tool, &message);
        if (tool.isNull()) {
            return fail(tr("The flipped cut failed: %1.").arg(QString::fromStdString(message)));
        }
    }
    return tool;
}

kernel::NamedShape sweepTool(const SketchFeature& profile, const TopoDS_Wire& path, bool keepNormal,
                             const std::string& featureKey, QString* error) {
    auto fail = [error](const QString& text) {
        if (error) {
            *error = text;
        }
        return kernel::NamedShape{};
    };
    const sketch::Contours contours = sketch::findRegions(profile.sketch);
    const std::vector<int> regions = kernel::defaultRegions(contours);
    if (regions.empty()) {
        return fail(tr("%1 has no closed contour to sweep.").arg(profile.name));
    }
    std::string message;
    const kernel::Profile faces = kernel::buildProfile(profile.sketch, profile.plane, contours, regions, &message);
    if (faces.empty()) {
        return fail(tr("%1 cannot be swept: %2.").arg(profile.name, QString::fromStdString(message)));
    }
    kernel::NamedShape tool = kernel::sweep(faces, path, featureKey, namingKey(profile.id), &message, keepNormal);
    if (tool.isNull()) {
        return fail(tr("The sweep failed: %1.").arg(QString::fromStdString(message)));
    }
    return tool;
}

kernel::NamedShape sweepTool(const SketchFeature& profile, const SketchFeature& path, bool keepNormal,
                             const std::string& featureKey, QString* error) {
    std::string message;
    const TopoDS_Wire wire = kernel::pathWire(path.sketch, path.plane, &message);
    if (wire.IsNull()) {
        if (error) {
            *error = tr("%1 is no path: %2.").arg(path.name, QString::fromStdString(message));
        }
        return {};
    }
    return sweepTool(profile, wire, keepNormal, featureKey, error);
}

namespace {

// The one wire of a curve feature as it built in `state`: null if it did not, or is in pieces.
TopoDS_Wire curveWire(const BuildState& state, const QUuid& id) {
    for (const BuiltCurve& c : state.curves) {
        if (c.id == id) {
            return kernel::onlyWire(c.shape);
        }
    }
    return {};
}

bool isCurve(const PartModel& m, const QUuid& id) {
    const Feature* f = m.feature(id);
    return f && f->type == FeatureType::Curve;
}

} // namespace

std::vector<TopoDS_Wire> railWires(const PartModel& model, const std::vector<QUuid>& rails, const BuildState& state,
                                   QString* error) {
    std::vector<TopoDS_Wire> out;
    for (const QUuid& id : rails) {
        TopoDS_Wire wire;
        std::string why = "it did not build";
        if (isCurve(model, id)) {
            wire = curveWire(state, id);
        } else if (const SketchFeature* s = model.sketch(id)) {
            wire = kernel::pathWire(s->sketch, s->plane, &why);
        }
        if (wire.IsNull()) {
            if (error) {
                const Feature* f = model.feature(id);
                *error = tr("%1 cannot be a rail: %2.").arg(f ? model.featureName(*f) : tr("A deleted sketch"), QString::fromStdString(why));
            }
            return {};
        }
        out.push_back(wire);
    }
    return out;
}

kernel::NamedShape loftTool(const std::vector<const SketchFeature*>& profiles, bool ruled,
                            const std::string& featureKey, QString* error, const std::vector<TopoDS_Wire>& rails) {
    auto fail = [error](const QString& text) {
        if (error) {
            *error = text;
        }
        return kernel::NamedShape{};
    };
    if (profiles.size() < 2) {
        return fail(tr("A loft needs at least two profile sketches."));
    }
    std::vector<kernel::LoftSection> sections;
    for (const SketchFeature* sk : profiles) {
        const sketch::Contours contours = sketch::findRegions(sk->sketch);
        const std::vector<int> regions = kernel::defaultRegions(contours);
        if (regions.size() != 1) {
            return fail(regions.empty() ? tr("%1 has no closed contour.").arg(sk->name)
                                        : tr("%1 has more than one closed contour; a loft profile needs just one.")
                                              .arg(sk->name));
        }
        std::string message;
        kernel::Profile faces = kernel::buildProfile(sk->sketch, sk->plane, contours, regions, &message);
        if (faces.empty()) {
            return fail(tr("%1 cannot be lofted: %2.").arg(sk->name, QString::fromStdString(message)));
        }
        sections.push_back({std::move(faces), namingKey(sk->id)});
    }
    std::string message;
    kernel::NamedShape tool = kernel::loft(sections, ruled, featureKey, &message, rails);
    if (tool.isNull()) {
        return fail(tr("The loft failed: %1.").arg(QString::fromStdString(message)));
    }
    return tool;
}

std::vector<std::pair<sketch::Id, sketch::P2>> holeCentres(const sketch::Sketch& s) {
    std::vector<std::pair<sketch::Id, sketch::P2>> out;
    for (const sketch::Point& q : s.points()) {
        if (q.owner == 0 && q.id != s.origin() && !q.construction) {
            out.push_back({q.id, sketch::P2{q.x, q.y}});
        }
    }
    if (out.empty()) {
        for (const sketch::Curve& c : s.curves()) {
            if (c.type == sketch::CurveType::Circle && !c.construction) {
                if (const sketch::Point* q = s.point(c.center)) {
                    out.push_back({q->id, sketch::P2{q->x, q->y}});
                }
            }
        }
    }
    return out;
}

// The circles of a sketch with points that no point is in the middle of: holes go at the points alone.
static int undrilledCircles(const sketch::Sketch& s) {
    const auto centres = holeCentres(s);
    return static_cast<int>(std::ranges::count_if(s.curves(), [&](const sketch::Curve& c) {
        const sketch::Point* q = c.type == sketch::CurveType::Circle && !c.construction ? s.point(c.center) : nullptr;
        return q && std::ranges::none_of(centres, [q](const auto& at) { return std::hypot(at.second.x - q->x, at.second.y - q->y) < 1e-6; });
    }));
}

std::vector<kernel::NamedShape> holeTools(const SketchFeature& sk, const HoleParams& p, const BuildState& state,
                                          const std::string& featureKey, int* missing, QString* error,
                                          std::vector<gp_Ax1>* axes, std::vector<double>* lengths) {
    if (missing) {
        *missing = 0;
    }
    if (p.type == HoleType::Tapped) {
        const auto refuse = [error](const QString& why) {
            if (error) {
                *error = why;
            }
            return std::vector<kernel::NamedShape>{};
        };
        if (!(p.threadDiameter > p.diameter)) {
            return refuse(tr("The thread must be wider than the tap drill."));
        }
        if (p.threadDiameter > 2.0 * p.diameter) {
            return refuse(tr("The thread is more than twice as wide as the tap drill. Check the sizes."));
        }
        if (!p.threadThrough && !(p.threadDepth > 0.0)) {
            return refuse(tr("The thread depth must be more than zero."));
        }
        if (!p.throughAll && !p.threadThrough && p.threadDepth > p.depth + 1e-9) {
            return refuse(tr("The thread is deeper than the hole."));
        }
    }
    const auto centres = holeCentres(sk.sketch);
    if (centres.empty()) {
        if (error) {
            *error = tr("The sketch has no points: put a point (or a circle) where each hole goes.");
        }
        return {};
    }
    kernel::HoleShape shape;
    shape.kind = p.type == HoleType::Counterbore   ? kernel::HoleShape::Kind::Counterbore
                 : p.type == HoleType::Countersink ? kernel::HoleShape::Kind::Countersink
                                                   : kernel::HoleShape::Kind::Simple;
    shape.diameter = p.diameter;
    shape.depth = p.depth;
    shape.tipAngle = p.throughAll ? 0.0 : p.tipAngle;
    shape.counterboreDiameter = p.counterboreDiameter;
    shape.counterboreDepth = p.counterboreDepth;
    shape.countersinkDiameter = p.countersinkDiameter;
    shape.countersinkAngle = p.countersinkAngle;
    const gp_Dir down = p.reverse ? sk.plane.Direction() : sk.plane.Direction().Reversed();
    std::vector<kernel::NamedShape> tools;
    for (const auto& [id, at] : centres) {
        const gp_Pnt top = sk.plane.Location()
                               .Translated(gp_Vec(sk.plane.XDirection()) * at.x)
                               .Translated(gp_Vec(sk.plane.YDirection()) * at.y);
        double bore = p.depth;
        if (p.throughAll) {
            const std::optional<double> length = throughAllLength(state, top, down);
            if (!length) {
                if (missing) {
                    ++*missing;
                }
                continue;
            }
            bore = *length;
            // Deep enough for the counterbore or countersink, too, if the body is thin.
            shape.depth = std::max(*length, 2.0 * std::max({p.counterboreDepth, p.countersinkDiameter, p.diameter}));
        }
        std::string message;
        kernel::NamedShape tool =
            kernel::holeSolid(gp_Ax1(top, down), shape, featureKey + "/" + std::to_string(id), &message);
        if (tool.isNull()) {
            if (error) {
                *error = tr("The hole cannot be made: %1.").arg(QString::fromStdString(message));
            }
            return {};
        }
        tools.push_back(std::move(tool));
        if (axes) {
            axes->push_back(gp_Ax1(top, down));
        }
        if (lengths) {
            lengths->push_back(bore);
        }
    }
    return tools;
}

sketch::Id revolveAxis(const sketch::Sketch& s, sketch::Id axis) {
    if (axis != 0) {
        const sketch::Curve* c = s.curve(axis);
        return c && c->type == sketch::CurveType::Line ? axis : 0;
    }
    for (const sketch::Curve& c : s.curves()) {
        if (c.type == sketch::CurveType::Line && c.construction) {
            return c.id;
        }
    }
    return 0;
}

kernel::NamedShape revolveTool(const SketchFeature& sk, const RevolveParams& p, const BuildState* state,
                               const std::string& featureKey, QString* error) {
    auto fail = [error](const QString& text) {
        if (error) {
            *error = text;
        }
        return kernel::NamedShape{};
    };
    ThinProfile thin;
    if (!thin.prepare(sk.sketch, p.thin, p.axisRef ? 0 : p.axis, error)) {
        return {};
    }
    const auto& drawing = p.thin.enabled ? thin.drawing : sk.sketch;
    const auto& contours = thin.contours;
    const auto& regions = thin.regions;
    if (regions.empty()) {
        return fail(tr("Close the sketch or enable Thin to revolve open curves."));
    }
    auto at = [&sk](double x, double y) {
        return sk.plane.Location()
            .Translated(gp_Vec(sk.plane.XDirection()) * x)
            .Translated(gp_Vec(sk.plane.YDirection()) * y);
    };
    // The axis, and where it runs in the sketch (a point and a direction) when it lies in the plane.
    gp_Ax1 axis;
    bool inPlane = true;
    double x0 = 0.0, y0 = 0.0, ax = 0.0, ay = 0.0;
    if (p.axisRef) {
        if (!state) {
            return fail(tr("There is no model to take the axis from."));
        }
        QString why;
        const std::optional<gp_Ax1> found = resolveAxis(*p.axisRef, *state, &why);
        if (!found) {
            return fail(why);
        }
        axis = *found;
        const gp_Vec normal(sk.plane.Direction());
        const double across = gp_Vec(axis.Direction()).Dot(normal);
        if (std::abs(across) > 1.0 - 1e-9) {
            return fail(tr("The axis is square to the sketch, so turning the profile about it makes no solid. Pick "
                           "an axis that runs along the sketch plane."));
        }
        const gp_Vec offset(sk.plane.Location(), axis.Location());
        inPlane = std::abs(across) < 1e-9 && std::abs(offset.Dot(normal)) < 1e-7;
        x0 = offset.Dot(gp_Vec(sk.plane.XDirection()));
        y0 = offset.Dot(gp_Vec(sk.plane.YDirection()));
        ax = gp_Vec(axis.Direction()).Dot(gp_Vec(sk.plane.XDirection()));
        ay = gp_Vec(axis.Direction()).Dot(gp_Vec(sk.plane.YDirection()));
    } else {
        const sketch::Id axisId = revolveAxis(sk.sketch, p.axis);
        if (axisId == 0) {
            return fail(p.axis != 0 ? tr("The axis line is gone from the sketch. Pick another axis.")
                                    : tr("Draw a centreline in the sketch, or choose an axis, to revolve about."));
        }
        const sketch::Curve* axisCurve = sk.sketch.curve(axisId);
        const sketch::Point* a = sk.sketch.point(axisCurve->p1);
        const sketch::Point* b = sk.sketch.point(axisCurve->p2);
        if (!a || !b || std::hypot(b->x - a->x, b->y - a->y) < 1e-9) {
            return fail(tr("The axis line has no length."));
        }
        x0 = a->x;
        y0 = a->y;
        ax = b->x - a->x;
        ay = b->y - a->y;
        axis = gp_Ax1(at(a->x, a->y), gp_Dir(gp_Vec(at(a->x, a->y), at(b->x, b->y))));
    }
    if (inPlane) {
        // The profile must stay on one side of the axis (touching it is fine).
        const double axisLength = std::hypot(ax, ay);
        double lo = 0.0, hi = 0.0, extent = 1.0;
        for (int index : regions) {
            for (const sketch::P2& q : contours.regions[static_cast<size_t>(index)].outer.polygon) {
                const double side = (ax * (q.y - y0) - ay * (q.x - x0)) / axisLength;
                lo = std::min(lo, side);
                hi = std::max(hi, side);
                extent = std::max({extent, std::abs(q.x - x0), std::abs(q.y - y0)});
            }
        }
        if (lo < -1e-6 * extent && hi > 1e-6 * extent) {
            return fail(tr("The profile crosses the axis. Keep it on one side of the axis."));
        }
    }
    if (!(p.angle > 1e-6) || p.angle > 360.0 + 1e-9) {
        return fail(tr("The angle must be more than 0 and at most 360 degrees."));
    }
    const bool second = p.direction2 && !p.midPlane;
    if (second) {
        if (!(p.angle2 > 1e-6)) {
            return fail(tr("The angle of direction 2 must be more than 0 degrees."));
        }
        if (p.angle + p.angle2 > 360.0 + 1e-9) {
            return fail(tr("The two angles add up to more than 360 degrees."));
        }
    }
    double angle = p.angle * std::numbers::pi / 180.0;
    if (p.reverse) {
        angle = -angle;
    }
    gp_Ax3 plane = sk.plane;
    if (p.midPlane && p.angle < 360.0 - 1e-9) {
        plane.Rotate(axis, -0.5 * angle);
    } else if (second) {
        // Start `angle2` back the other way and turn through both.
        const double back = (p.reverse ? -1.0 : 1.0) * p.angle2 * std::numbers::pi / 180.0;
        plane.Rotate(axis, -back);
        angle += back;
    }
    std::string message;
    const kernel::Profile profile = kernel::buildProfile(drawing, plane, contours, regions, &message);
    if (profile.empty()) {
        return fail(tr("The sketch cannot be revolved: %1.").arg(QString::fromStdString(message)));
    }
    if (!inPlane) {
        // An axis out of the sketch plane must not pass through the profile.
        for (const TopoDS_Face& face : profile.faces) {
            const gp_Pln pln = BRepAdaptor_Surface(face).Plane();
            const double along = gp_Vec(axis.Direction()).Dot(gp_Vec(pln.Axis().Direction()));
            if (std::abs(along) < 1e-12) {
                continue; // parallel to the plane, off it
            }
            const double t = gp_Vec(axis.Location(), pln.Location()).Dot(gp_Vec(pln.Axis().Direction())) / along;
            const gp_Pnt through = axis.Location().Translated(gp_Vec(axis.Direction()) * t);
            if (BRepClass_FaceClassifier(face, through, 1e-7).State() != TopAbs_OUT) {
                return fail(tr("The axis passes through the profile. Pick an axis to one side of it."));
            }
        }
    }
    kernel::NamedShape tool = kernel::revolve(profile, axis, angle, featureKey, namingKey(sk.id), &message);
    if (tool.isNull()) {
        return fail(tr("The revolve failed: %1.").arg(QString::fromStdString(message)));
    }
    if (p.thin.enabled) {
        thin.nameFaces(tool, featureKey, namingKey(sk.id));
        if (p.thin.capEnds && !thin.capRevolve(tool, plane, axis, angle, featureKey, error)) {
            return {};
        }
    }
    return tool;
}

namespace {

// The sketch a sketch-based feature uses, if it can be used at this point of the history. `unchosen` is the
// message while no sketch has been chosen yet (a feature being made).
const SketchFeature* usableSketch(PartModel& m, Feature& f, int index, const QUuid& id, const QString& unchosen = {}) {
    if (id.isNull()) {
        setError(f, unchosen.isEmpty() ? tr("Choose its sketch.") : unchosen);
        return nullptr;
    }
    const SketchFeature* sk = m.sketch(id);
    const int sketchIndex = m.featureIndex(id);
    if (!sk || sketchIndex < 0) {
        setError(f, tr("Its sketch was deleted."));
        return nullptr;
    }
    if (sketchIndex > index) {
        setError(f, tr("Its sketch comes later in the history."));
        return nullptr;
    }
    const Feature& sketchFeature = m.features[static_cast<size_t>(sketchIndex)];
    if (sketchFeature.suppressed) {
        setError(f, tr("Its sketch is suppressed."));
        return nullptr;
    }
    if (sketchFeature.state == FeatureState::Error) {
        setError(f, tr("Its sketch has an error."));
        return nullptr;
    }
    return sk;
}

bool applyToolToBodies(BuildState& state, const kernel::NamedShape& tool, bool cut, bool merge, const QUuid& newBody,
                       const QUuid& creator, bool* touched, QString* why, bool requireRemoval) {
    std::string error;
    *touched = false;
    if (!cut) {
        std::vector<size_t> touching;
        if (merge) {
            for (size_t i = 0; i < state.bodies.size(); ++i) {
                if (!state.bodies[i].isSurface() && kernel::touches(state.bodies[i].shape.shape, tool.shape)) {
                    touching.push_back(i);
                }
            }
        }
        if (touching.empty()) {
            state.bodies.push_back({newBody, creator, tool});
            return true;
        }
        *touched = true;
        // Merge into the first body it touches; the others it touches join that body.
        kernel::NamedShape merged = tool;
        for (size_t i : touching) {
            merged = kernel::fuse(state.bodies[i].shape, merged, &error);
            if (merged.isNull()) {
                *why = tr("The new solid could not be merged: %1.").arg(QString::fromStdString(error));
                return false;
            }
        }
        state.bodies[touching.front()].shape = std::move(merged);
        for (auto it = touching.rbegin(); it != touching.rend() && *it != touching.front(); ++it) {
            state.bodies.erase(state.bodies.begin() + static_cast<std::ptrdiff_t>(*it));
        }
        return true;
    }

    for (size_t i = 0; i < state.bodies.size();) {
        BuiltBody& body = state.bodies[i];
        if (body.isSurface() || !kernel::touches(body.shape.shape, tool.shape)) {
            ++i;
            continue;
        }
        kernel::NamedShape result = kernel::cut(body.shape, tool, &error);
        if (result.isNull()) {
            *why = tr("The cut failed: %1.").arg(QString::fromStdString(error));
            return false;
        }
        if (!kernel::hasSolid(result.shape)) {
            *touched = true;
            state.bodies.erase(state.bodies.begin() + static_cast<std::ptrdiff_t>(i)); // cut away completely
            continue;
        }
        if (requireRemoval) {
            // A cutter pointing out of its support face can split that face without removing
            // material. Keep the original body and its names in that case.
            double scale = 0.0;
            if (const double removed = kernel::removedVolume(body.shape.shape, result.shape, &scale); removed <= 1e-13 * scale) {
                ++i;
                continue;
            }
        }
        *touched = true;
        body.shape = std::move(result);
        ++i;
    }
    return true;
}

// Adds a boss tool to the bodies (merging into those it touches; otherwise it becomes body
// `newBody`, made by `creator`) or cuts it from them. False, with `why`, if a boolean failed;
// `touched`: whether the tool met any body. Tapped holes it fills or cuts away lose their threads.
bool applyToolTo(BuildState& state, const kernel::NamedShape& tool, bool cut, bool merge, const QUuid& newBody,
                 const QUuid& creator, bool* touched, QString* why, bool requireRemoval = false) {
    if (!applyToolToBodies(state, tool, cut, merge, newBody, creator, touched, why, requireRemoval)) {
        return false;
    }
    if (*touched) {
        dropLostThreads(state, tool.shape);
    }
    return true;
}

// Whether a body the feature made, changed or moved reaches beyond the model limit (bodies it left
// alone are not checked again: an import may be larger).
bool reachesTooFar(const BuildState& before, const BuildState& after) {
    for (const BuiltBody& b : after.bodies) {
        const bool same = std::any_of(before.bodies.begin(), before.bodies.end(), [&](const BuiltBody& old) {
            return old.id == b.id && old.shape.shape.IsSame(b.shape.shape);
        });
        if (!same && !kernel::withinModelLimit(b.shape.shape)) {
            return true;
        }
    }
    return false;
}

// Several solids as one (a compound) with all their face names.
kernel::NamedShape compoundOf(const std::vector<kernel::NamedShape>& shapes) {
    kernel::NamedShape all;
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    for (const kernel::NamedShape& s : shapes) {
        builder.Add(compound, s.shape);
        all.faces.insert(all.faces.end(), s.faces.begin(), s.faces.end());
    }
    all.shape = compound;
    return all;
}

// Adds copies (each with the id it gets if it becomes a body of its own) to the bodies; with
// `merge`, each joins the bodies it touches, as applyToolTo would one by one. Copies that touch
// just one of the bodies there were are fused into it in one boolean per body, instead of one per
// copy on a body that keeps growing (patterns of bosses went quadratic); the rest go one by one.
bool addCopies(BuildState& state, std::vector<std::pair<kernel::NamedShape, QUuid>>& copies, bool merge,
               const QUuid& creator, QString* why) {
    const size_t original = state.bodies.size();
    std::vector<std::vector<kernel::NamedShape>> groups(original);
    std::vector<size_t> rest;
    for (size_t c = 0; c < copies.size(); ++c) {
        size_t hit = 0;
        int hits = 0;
        for (size_t i = 0; merge && i < original && hits < 2; ++i) {
            if (!state.bodies[i].isSurface() && kernel::touches(state.bodies[i].shape.shape, copies[c].first.shape)) {
                hit = i;
                ++hits;
            }
        }
        if (hits == 1) {
            groups[hit].push_back(std::move(copies[c].first));
        } else {
            rest.push_back(c);
        }
    }
    for (size_t i = 0; i < original; ++i) {
        if (groups[i].empty()) {
            continue;
        }
        std::string error;
        // Copies crowded round the body (turned about an axis through it) are joined to one another
        // first, in pairs: one union of them all slowed down with the square of their overlaps.
        const kernel::NamedShape joined =
            kernel::crowded(groups[i]) ? kernel::fuseInPairs(groups[i], &error) : compoundOf(groups[i]);
        kernel::NamedShape merged = joined.isNull() ? joined : kernel::fuse(state.bodies[i].shape, joined, &error);
        if (merged.isNull()) {
            *why = tr("The copies could not be merged: %1.").arg(QString::fromStdString(error));
            return false;
        }
        state.bodies[i].shape = std::move(merged);
        dropLostThreads(state, compoundOf(groups[i]).shape);
    }
    for (const size_t c : rest) {
        bool touched = false;
        if (!applyToolTo(state, copies[c].first, false, merge, copies[c].second, creator, &touched, why)) {
            return false;
        }
    }
    return true;
}

void applyTool(Feature& f, const kernel::NamedShape& tool, bool cut, bool merge, BuildState& state) {
    if (!cut && f.body.isNull()) {
        f.body = QUuid::createUuid();
    }
    bool touched = false;
    QString why;
    if (!applyToolTo(state, tool, cut, merge, f.body, f.id, &touched, &why, cut)) {
        setError(f, why);
    } else if (cut && !touched) {
        const bool meets = std::any_of(state.bodies.begin(), state.bodies.end(), [&](const BuiltBody& b) {
            return !b.isSurface() && kernel::touches(b.shape.shape, tool.shape);
        });
        setError(f, meets ? tr("The cut removes no material. Check the position and direction.")
                          : tr("The cut does not touch any body."));
    }
}

kernel::NamedShape primitiveTool(const PartModel& m, const PrimitiveParams& p, const BuildState& state,
                                 const std::string& key, QString* why, bool* repaired = nullptr) {
    const auto fail = [why](const QString& message) {
        if (why) {
            *why = message;
        }
        return kernel::NamedShape{};
    };
    const bool pipe = p.kind == PrimitiveKind::Pipe;
    gp_Ax2 frame;
    const double angle = p.angle * std::numbers::pi / 180.0;
    if (!pipe || !p.followPath) {
        kernel::RefStatus status;
        const auto plane = resolvePlane(p.plane, state, why, &status);
        if (!plane) {
            return {};
        }
        if (repaired && status != kernel::RefStatus::Exact) {
            *repaired = true;
        }
        if (!(std::abs(p.x) <= kernel::kModelLimit && std::abs(p.y) <= kernel::kModelLimit &&
              std::isfinite(angle))) {
            return fail(tr("Check the angle and keep the position within 1 km of the origin."));
        }
        frame = plane->Ax2();
        frame.Translate(gp_Vec(plane->XDirection()) * p.x + gp_Vec(plane->YDirection()) * p.y);
        frame.Rotate(frame.Axis(), angle);
        if (p.reverse) {
            frame.SetDirection(frame.Direction().Reversed());
        }
    }
    TopoDS_Wire path;
    std::string error;
    bool coiled = false;
    if (pipe) {
        if (isCurve(m, p.path)) {
            path = curveWire(state, p.path);
            if (path.IsNull()) {
                return fail(tr("The path curve is unavailable or in several pieces. Choose another path."));
            }
            // Along a helix or spiral, neighbouring turns must stay clear of each other.
            const CurveParams& c = m.feature(p.path)->curve;
            if (c.kind == CurveKind::Helix || c.kind == CurveKind::Spiral) {
                coiled = true;
                const kernel::HelixSizes s = c.sizes();
                const SketchFeature* sk = m.sketch(c.sketch);
                double radius = 0.0;
                for (const sketch::Curve& k : sk->sketch.curves()) { // it built, so its sketch is there
                    radius = k.type == sketch::CurveType::Circle ? k.radius : radius;
                }
                // From one turn to the next along a helix on a cylinder, or up the side of a cone.
                const double lead = c.kind == CurveKind::Helix ? std::atan2(s.pitch, 2.0 * std::numbers::pi * radius) : 0.0;
                const double apart = std::abs(s.pitch) * std::cos(lead) /
                                     (c.kind == CurveKind::Helix ? std::cos(s.taper * std::numbers::pi / 180.0) : 1.0);
                if (s.turns > 1.0 && apart <= p.outerDiameter) {
                    return fail(tr("The turns of the pipe would touch: make the pitch larger than its outer diameter."));
                }
            }
        } else if (!p.path.isNull()) {
            const SketchFeature* sk = m.sketch(p.path);
            const auto* entry = m.feature(p.path);
            if (!sk || !entry) {
                return fail(tr("Choose a sketch for the pipe path."));
            }
            if (entry->suppressed || entry->state == FeatureState::Error ||
                entry->state == FeatureState::RolledBack) {
                return fail(tr("The path sketch is unavailable. Restore it or choose another sketch."));
            }
            path = kernel::pathWire(sk->sketch, sk->plane, &error);
        } else {
            const auto shapes = shapesOf(state);
            std::vector<TopoDS_Edge> edges;
            for (const auto& ref : p.edges) {
                const auto r = kernel::resolveEdge(shapes, ref);
                if (r.status == kernel::RefStatus::Missing) {
                    return fail(tr("An edge of the pipe path is gone. Pick the path again."));
                }
                if (repaired && r.status != kernel::RefStatus::Exact) {
                    *repaired = true;
                }
                edges.push_back(r.edge);
            }
            path = kernel::pathWire(edges, &error);
        }
        if (path.IsNull()) {
            return fail(tr("The pipe cannot follow this path because %1.").arg(QString::fromStdString(error)));
        }
        if (!p.followPath) {
            const gp_Pnt start = BRep_Tool::Pnt(BRepTools_WireExplorer(path).CurrentVertex());
            gp_Trsf move, turn;
            move.SetTranslation(gp_Vec(start, frame.Location()));
            turn.SetRotation(frame.Axis(), angle);
            path.Move(TopLoc_Location(turn * move));
        }
    }
    kernel::NamedShape tool = kernel::primitive(p, frame, path, key, &error, coiled);
    if (tool.isNull()) {
        return fail(tr("Cannot make the solid. %1").arg(QString::fromStdString(error)));
    }
    return tool;
}

void buildPrimitive(PartModel& m, Feature& f, int index, BuildState& state) {
    const PrimitiveParams& p = f.primitive;
    if (p.kind == PrimitiveKind::Pipe && !p.path.isNull() && !isCurve(m, p.path) && !usableSketch(m, f, index, p.path)) {
        return;
    }
    QString why;
    bool repaired = false;
    const auto tool = primitiveTool(m, p, state, namingKey(f.id), &why, &repaired);
    if (tool.isNull()) {
        setError(f, why);
        return;
    }
    applyTool(f, tool, p.cut, p.merge, state);
    if (repaired && f.state == FeatureState::Ok) {
        f.state = FeatureState::Warning;
        f.message = tr("A face or edge changed and was found by its shape. Check the result.");
    }
}

void buildExtrude(PartModel& m, Feature& f, int index, BuildState& state) {
    const ExtrudeParams& p = f.extrude;
    const SketchFeature* sk = usableSketch(m, f, index, p.sketch);
    if (!sk) {
        return;
    }
    QString why;
    const kernel::NamedShape tool = extrudeTool(*sk, p, state, namingKey(f.id), &why);
    if (tool.isNull()) {
        setError(f, why);
        return;
    }
    applyTool(f, tool, p.cut, p.merge, state);
}

void buildRevolve(PartModel& m, Feature& f, int index, BuildState& state) {
    const RevolveParams& p = f.revolve;
    const SketchFeature* sk = usableSketch(m, f, index, p.sketch);
    if (!sk) {
        return;
    }
    QString why;
    const kernel::NamedShape tool = revolveTool(*sk, p, &state, namingKey(f.id), &why);
    if (tool.isNull()) {
        setError(f, why);
        return;
    }
    applyTool(f, tool, p.cut, p.merge, state);
}

// The path of a sweep or pipe that is a curve feature, or why it cannot be one.
TopoDS_Wire usableCurve(const PartModel& m, Feature& f, int index, const QUuid& id, const BuildState& state) {
    const int at = m.featureIndex(id);
    const Feature& curve = m.features[static_cast<size_t>(at)];
    if (at > index) {
        setError(f, tr("Its path comes later in the history."));
    } else if (curve.suppressed) {
        setError(f, tr("Its path curve is suppressed."));
    } else if (const auto built = std::find_if(state.curves.begin(), state.curves.end(), [&](const BuiltCurve& c) { return c.id == id; });
               built == state.curves.end()) {
        setError(f, tr("Its path curve has an error."));
    } else if (const TopoDS_Wire wire = kernel::onlyWire(built->shape); !wire.IsNull()) {
        return wire;
    } else {
        setError(f, tr("%1 is in several pieces: a path must be one.").arg(curve.name));
    }
    return {};
}

void buildSweep(PartModel& m, Feature& f, int index, BuildState& state) {
    const SweepParams& p = f.sweep;
    if (isCurve(m, p.path)) {
        const SketchFeature* profile = usableSketch(m, f, index, p.profile, tr("Choose the profile sketch."));
        const TopoDS_Wire path = profile ? usableCurve(m, f, index, p.path, state) : TopoDS_Wire();
        if (path.IsNull()) {
            return;
        }
        QString why;
        const kernel::NamedShape tool = sweepTool(*profile, path, p.keepNormal, namingKey(f.id), &why);
        if (tool.isNull()) {
            setError(f, why);
            return;
        }
        applyTool(f, tool, p.cut, p.merge, state);
        return;
    }
    const SketchFeature* profile = usableSketch(m, f, index, p.profile, tr("Choose the profile sketch."));
    const SketchFeature* path = profile ? usableSketch(m, f, index, p.path, tr("Choose the path sketch.")) : nullptr;
    if (!path) {
        return;
    }
    if (p.profile == p.path) {
        setError(f, tr("The profile and the path must be different sketches."));
        return;
    }
    QString why;
    const kernel::NamedShape tool = sweepTool(*profile, *path, p.keepNormal, namingKey(f.id), &why);
    if (tool.isNull()) {
        setError(f, why);
        return;
    }
    applyTool(f, tool, p.cut, p.merge, state);
}

// The rails of a loft; false, with the feature's error set, if one cannot be used.
bool usableRails(PartModel& m, Feature& f, int index, const std::vector<QUuid>& ids, const BuildState& state,
                 std::vector<TopoDS_Wire>& rails) {
    for (const QUuid& id : ids) {
        if (isCurve(m, id) ? usableCurve(m, f, index, id, state).IsNull() : !usableSketch(m, f, index, id)) {
            return false;
        }
    }
    QString why;
    rails = railWires(m, ids, state, &why);
    if (rails.size() != ids.size()) {
        setError(f, why);
        return false;
    }
    return true;
}

void buildLoft(PartModel& m, Feature& f, int index, BuildState& state) {
    const LoftParams& p = f.loft;
    std::vector<const SketchFeature*> profiles;
    for (const QUuid& id : p.profiles) {
        if (std::count(p.profiles.begin(), p.profiles.end(), id) > 1) {
            setError(f, tr("A sketch is in the loft twice."));
            return;
        }
        const SketchFeature* sk = usableSketch(m, f, index, id);
        if (!sk) {
            return;
        }
        profiles.push_back(sk);
    }
    std::vector<TopoDS_Wire> rails;
    if (!usableRails(m, f, index, p.rails, state, rails)) {
        return;
    }
    QString why;
    const kernel::NamedShape tool = loftTool(profiles, p.ruled, namingKey(f.id), &why, rails);
    if (tool.isNull()) {
        setError(f, why);
        return;
    }
    applyTool(f, tool, p.cut, p.merge, state);
}

// Picked faces found again, grouped by the body (index into the shapes) they are on.
struct FoundFaces {
    std::map<int, std::vector<TopoDS_Face>> byBody;
    int missing = 0; // references that found nothing
    int guessed = 0; // references found by shape, not by name
};

FoundFaces findFaces(const std::vector<const kernel::NamedShape*>& shapes, const std::vector<kernel::FaceRef>& refs) {
    FoundFaces found;
    for (const kernel::FaceRef& ref : refs) {
        const kernel::Resolved r = kernel::resolve(shapes, ref);
        if (r.status == kernel::RefStatus::Missing) {
            ++found.missing;
            continue;
        }
        found.guessed += r.status == kernel::RefStatus::Exact ? 0 : 1;
        for (size_t i = 0; i < shapes.size(); ++i) {
            if (std::any_of(shapes[i]->faces.begin(), shapes[i]->faces.end(),
                            [&](const auto& named) { return named.first.IsSame(r.face); })) {
                std::vector<TopoDS_Face>& list = found.byBody[static_cast<int>(i)];
                if (std::none_of(list.begin(), list.end(), [&](const TopoDS_Face& x) { return x.IsSame(r.face); })) {
                    list.push_back(r.face);
                }
                break;
            }
        }
    }
    return found;
}

// Fillet and Chamfer: find the picked edges again (and the corner edges of the picked faces and
// features), then treat each body that has some.
bool requireSolid(Feature& f, const BuiltBody& body) {
    if (body.isSurface()) {
        setError(f, tr("This feature needs a solid body. Choose a solid instead of a surface."));
        return false;
    }
    return true;
}

// The edges a fillet or chamfer works on, by body (index into shapesOf(state)), with the face the
// first chamfer distance goes on. Empty with `error` when there are none.
struct EdgeFeatureEdges {
    std::map<int, std::vector<kernel::ChamferEdge>> byBody;
    int missing = 0, guessed = 0;
    QString error;
};

EdgeFeatureEdges edgeFeatureEdges(const Feature& f, const BuildState& state) {
    EdgeFeatureEdges out;
    const bool isFillet = f.type == FeatureType::Fillet;
    const std::vector<kernel::EdgeRef>& refs = isFillet ? f.fillet.edges : f.chamfer.edges;
    const std::vector<kernel::FaceRef>& faceRefs = isFillet ? f.fillet.faces : f.chamfer.faces;
    const std::vector<QUuid>& featureIds = isFillet ? f.fillet.features : f.chamfer.features;
    const bool faceFillet = isFillet && f.fillet.faceFillet();
    if (faceFillet && (f.fillet.faceSet1.empty() || f.fillet.faceSet2.empty())) {
        out.error = tr("Pick faces on both sides: a face fillet rounds where the two sets meet.");
        return out;
    }
    if (!faceFillet && refs.empty() && faceRefs.empty() && featureIds.empty()) {
        out.error = isFillet ? tr("Pick the edges, faces or features to round.") : tr("Pick the edges, faces or features to bevel.");
        return out;
    }
    const std::vector<const kernel::NamedShape*> shapes = shapesOf(state);
    std::map<int, std::vector<kernel::ChamferEdge>>& byBody = out.byBody; // faces only matter for chamfers
    int& missing = out.missing;
    int& guessed = out.guessed;
    // Edges picked together that run round one face: the first distance goes on that face for all of them,
    // as it does when the face is picked.
    std::map<std::string, int> edgesOn;
    if (!isFillet && f.chamfer.type != ChamferType::Distance) {
        for (const kernel::EdgeRef& ref : refs) {
            for (const std::string& name : {ref.face1, ref.face2}) {
                edgesOn[name] += name.empty() ? 0 : 1;
            }
        }
    }
    const auto faceOfMost = [&edgesOn](const kernel::EdgeRef& ref) {
        const auto on = [&edgesOn](const std::string& name) {
            const auto it = edgesOn.find(name);
            return it == edgesOn.end() ? 0 : it->second;
        };
        return on(ref.face2) > on(ref.face1) ? ref.face2 : ref.face1;
    };
    // `first` names the face the first chamfer distance goes on.
    const auto add = [&](int shape, const TopoDS_Edge& edge, const std::string& first) {
        std::vector<kernel::ChamferEdge>& list = byBody[shape];
        if (std::any_of(list.begin(), list.end(), [&](const kernel::ChamferEdge& e) { return e.edge.IsSame(edge); })) {
            return;
        }
        kernel::ChamferEdge e{edge, {}};
        if (!isFillet && f.chamfer.type != ChamferType::Distance) {
            // The first distance goes on the flat face where only one of the two is flat (so every
            // rim of a hole leans the same way), otherwise on the face named first in the reference;
            // the other face when flipped. An angle is measured from that face.
            const std::vector<TopoDS_Face> faces = kernel::adjacentFaces(shapes[static_cast<size_t>(shape)]->shape, edge);
            if (faces.size() == 2) {
                const bool flat0 = kernel::planeOfFace(faces[0]).has_value();
                const bool flat1 = kernel::planeOfFace(faces[1]).has_value();
                bool secondIsFirst = flat1 && !flat0;
                if (flat0 == flat1) {
                    const std::vector<std::string> names = shapes[static_cast<size_t>(shape)]->namesOf(faces[1]);
                    secondIsFirst = std::find(names.begin(), names.end(), first) != names.end();
                }
                e.face = (secondIsFirst != f.chamfer.flip) ? faces[1] : faces[0];
            }
        }
        list.push_back(e);
    };
    if (faceFillet) {
        // The corner edges where a face of the first set meets one of the second, in the same body.
        const FoundFaces first = findFaces(shapes, f.fillet.faceSet1);
        const FoundFaces second = findFaces(shapes, f.fillet.faceSet2);
        missing += first.missing + second.missing;
        guessed += first.guessed + second.guessed;
        for (const auto& [shape, faces] : first.byBody) {
            const auto others = second.byBody.find(shape);
            if (others == second.byBody.end()) {
                continue;
            }
            const TopoDS_Shape& body = shapes[static_cast<size_t>(shape)]->shape;
            for (const TopoDS_Face& face : faces) {
                for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
                    const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
                    const std::vector<TopoDS_Face> sides = kernel::adjacentFaces(body, edge);
                    // A face can be in both sets: the face on the other side of the edge counts.
                    const bool meets = std::any_of(sides.begin(), sides.end(), [&](const TopoDS_Face& side) {
                        return !side.IsSame(face) && std::any_of(others->second.begin(), others->second.end(),
                                                                 [&](const TopoDS_Face& other) { return other.IsSame(side); });
                    });
                    if (meets && kernel::sharpEdge(body, edge)) {
                        add(shape, edge, {});
                    }
                }
            }
        }
        if (byBody.empty() && missing == 0) {
            out.error = tr("The two sets of faces do not meet at a corner: a face fillet rounds where they meet.");
            return out;
        }
    }
    for (const kernel::EdgeRef& ref : refs) {
        const kernel::ResolvedEdge r = kernel::resolveEdge(shapes, ref);
        if (r.status == kernel::RefStatus::Missing) {
            ++missing;
            continue;
        }
        guessed += r.status == kernel::RefStatus::Exact ? 0 : 1;
        add(r.shape, r.edge, faceOfMost(ref));
    }
    // Whole faces: each of their corner edges (seams and smooth joins are left alone).
    const auto addFace = [&](int shape, const TopoDS_Face& face) {
        const std::vector<std::string> names = shapes[static_cast<size_t>(shape)]->namesOf(face);
        const std::string first = names.empty() ? std::string() : names.front();
        for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
            const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
            if (kernel::sharpEdge(shapes[static_cast<size_t>(shape)]->shape, edge)) {
                add(shape, edge, first);
            }
        }
    };
    if (!faceRefs.empty()) {
        const FoundFaces found = findFaces(shapes, faceRefs);
        missing += found.missing;
        guessed += found.guessed;
        for (const auto& [shape, faces] : found.byBody) {
            for (const TopoDS_Face& face : faces) {
                addFace(shape, face);
            }
        }
    }
    // Whole features: every face they made that is still there.
    for (const QUuid& id : featureIds) {
        const std::string prefix = namingKey(id) + "/";
        bool any = false;
        for (size_t i = 0; i < shapes.size(); ++i) {
            for (const auto& [face, name] : shapes[i]->faces) {
                if (name.compare(0, prefix.size(), prefix) == 0) {
                    addFace(static_cast<int>(i), face);
                    any = true;
                }
            }
        }
        missing += any ? 0 : 1;
    }
    std::erase_if(byBody, [](const auto& entry) { return entry.second.empty(); });
    if (byBody.empty()) {
        out.error = missing > 0 ? tr("The picked items are gone. Edit the feature and pick them again.")
                                : tr("The picked faces and features have no corner edges to %1.")
                                      .arg(isFillet ? tr("round") : tr("bevel"));
    }
    return out;
}

// The fillet or chamfer `f` on these edges of `body`, its faces named after `key`.
kernel::NamedShape edgeFeatureOn(const Feature& f, const kernel::NamedShape& body, const std::vector<kernel::ChamferEdge>& edges,
                                 const std::string& key, std::string* error) {
    if (f.type == FeatureType::Fillet) {
        std::vector<TopoDS_Edge> plain;
        for (const kernel::ChamferEdge& e : edges) {
            plain.push_back(e.edge);
        }
        return kernel::fillet(body, plain, f.fillet.radius, key, error, f.fillet.variable ? f.fillet.endRadius : 0.0,
                              f.fillet.setback ? f.fillet.setbackDistance : 0.0);
    }
    const ChamferParams& c = f.chamfer;
    if (c.type == ChamferType::AngleDistance) {
        return kernel::chamferAngle(body, edges, c.distance, c.angle, key, error);
    }
    return kernel::chamfer(body, edges, c.distance, c.type == ChamferType::TwoDistances ? c.distance2 : 0.0, key, error);
}

// A size that would work where the one asked for did not.
struct SizeHint {
    std::optional<double> size; // the largest that works, near enough, as a person would write it
    bool none = false;          // not even a small one does: the size is not the reason
};

// Looks for the largest size under `wanted` that `works` takes, by halving. `took` is how long the try
// that failed took (ms): where that is long there is no looking, as the user waits. `step` is the smallest
// step that is shown of a size (0: three digits are).
SizeHint largestThatWorks(double wanted, double took, double step, const std::function<bool(double)>& works) {
    if (!(wanted > 1e-3) || took > 150.0) {
        return {};
    }
    // For all the looking together. A size far too small can take a hundred times as long as the one asked for.
    static constexpr double kLookSeconds = 0.6, kMostSeconds = 0.9;
    const kernel::TimeLimit limit(kMostSeconds);
    const auto started = std::chrono::steady_clock::now();
    const auto late = [&started] { return std::chrono::steady_clock::now() - started > std::chrono::duration<double>(kLookSeconds); };
    const auto fits = [&works](double size) {
        try {
            bool well = false;
            std::string fault;
            return kernel::catchingFaults([&] { well = works(size); }, &fault) && well;
        } catch (const Standard_Failure&) {
            return false;
        } catch (const std::exception&) {
            return false;
        }
    };
    double low = std::max(1e-3, wanted / 100.0), high = wanted;
    if (!fits(low)) {
        low = wanted / 10.0; // the first may have been too small
        if (late() || low <= 1e-3) {
            return {};
        }
        if (!fits(low)) {
            return {{}, !late()};
        }
    }
    // What is said has to work the way it is read: rounded down, and tried.
    const auto say = [&](double size) -> SizeHint {
        const double unit = step > 0.0 ? step : std::pow(10.0, std::floor(std::log10(size)) - 2.0);
        const double shown = std::floor(size / unit + 1e-6) * unit;
        return shown > 0.0 && fits(shown) ? SizeHint{shown, false} : SizeHint{};
    };
    while (high - low > 0.01 * high) {
        if (late()) {
            return high - low < 0.3 * high ? say(low) : SizeHint{};
        }
        const double middle = high > 4.0 * low ? std::sqrt(high * low) : 0.5 * (high + low);
        (fits(middle) ? low : high) = middle;
    }
    // The roundest number there: what fits exactly is mostly one, such as half a thickness.
    int tries = 0;
    for (double digit = std::pow(10.0, std::ceil(std::log10(high))); digit > 1e-4 && tries < 4 && !late(); digit /= 10.0) {
        for (const double part : {1.0, 0.5, 0.2}) {
            const double size = std::floor(high / (digit * part) + 1e-9) * digit * part;
            if (size < 0.97 * low || size >= wanted) {
                continue;
            }
            ++tries;
            if (const SizeHint hint = say(size); hint.size) {
                return hint;
            }
        }
    }
    return say(low);
}

// Whether `make` works on every body that has something picked, the one that failed (`first`) before the others.
template <class Picked, class Make>
bool worksOnAll(const BuildState& state, const std::map<int, Picked>& byBody, int first, const Make& make) {
    const auto works = [&](int index, const Picked& picked) { return !make(state.bodies[static_cast<size_t>(index)].shape, picked).isNull(); };
    return works(first, byBody.at(first)) && std::all_of(byBody.begin(), byBody.end(), [&](const auto& one) {
               return one.first == first || works(one.first, one.second);
           });
}

double msSince(std::chrono::steady_clock::time_point start) {
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - start).count();
}

QString lengthText(double mm, const PartModel& m) { return QString::fromStdString(units::formatLength(mm, m.units)); }
// The smallest step of a length that is shown (mm).
double lengthStep(const PartModel& m) { return units::lengthFactor(m.units.system) * std::pow(10.0, -m.units.decimals); }

// Whether the user stopped it (Esc): then nothing more is to be tried.
bool wasStopped(const std::string& error) { return error.find("(Esc)") != std::string::npos; }

void buildEdgeFeature(const PartModel& m, Feature& f, BuildState& state) {
    const bool isFillet = f.type == FeatureType::Fillet;
    const EdgeFeatureEdges found = edgeFeatureEdges(f, state);
    if (found.byBody.empty()) {
        setError(f, found.error);
        return;
    }
    std::vector<std::pair<BuiltBody*, kernel::NamedShape>> made; // put in place when all of them are
    for (const auto& [index, edges] : found.byBody) {
        if (!requireSolid(f, state.bodies[static_cast<size_t>(index)])) {
            return;
        }
        BuiltBody& body = state.bodies[static_cast<size_t>(index)];
        std::string error;
        if (isFillet && f.fillet.variable && !(f.fillet.endRadius > 0.0)) {
            setError(f, tr("The end radius must be more than zero. Give a small one for a round that runs out."));
            return;
        }
        if (!isFillet && f.chamfer.type == ChamferType::TwoDistances && !(f.chamfer.distance2 > 0.0)) {
            setError(f, tr("The second distance must be more than zero."));
            return;
        }
        const auto started = std::chrono::steady_clock::now();
        kernel::NamedShape result = edgeFeatureOn(f, body.shape, edges, namingKey(f.id), &error);
        if (result.isNull()) {
            const double wanted = isFillet ? f.fillet.radius : f.chamfer.distance;
            const bool oneSize = isFillet ? !f.fillet.variable && !f.fillet.setback : f.chamfer.type != ChamferType::TwoDistances;
            SizeHint hint;
            if (oneSize && wanted <= kernel::kModelLimit && !wasStopped(error)) {
                Feature smaller = f;
                hint = largestThatWorks(wanted, msSince(started), lengthStep(m), [&](double size) {
                    (isFillet ? smaller.fillet.radius : smaller.chamfer.distance) = size;
                    return worksOnAll(state, found.byBody, index, [&](const kernel::NamedShape& shape, const auto& picked) {
                        return edgeFeatureOn(smaller, shape, picked, namingKey(f.id), nullptr);
                    });
                });
            }
            if (hint.size) {
                setError(f, (isFillet ? tr("A radius of %1 is too large here. Up to %2 works.") : tr("A distance of %1 is too large here. Up to %2 works."))
                                .arg(lengthText(wanted, m), lengthText(*hint.size, m)));
            } else if (hint.none) {
                setError(f, isFillet ? tr("These edges cannot be rounded at any size as the part is now: what meets at their "
                                          "ends is in the way. Round them earlier in the history, or one after another.")
                                     : tr("These edges cannot be bevelled at any size as the part is now: what meets at their "
                                          "ends is in the way. Bevel them earlier in the history, or one after another."));
            } else {
                setError(f, (isFillet ? tr("The fillet failed: %1.") : tr("The chamfer failed: %1."))
                                .arg(QString::fromStdString(error)));
            }
            return;
        }
        made.emplace_back(&body, std::move(result));
    }
    for (auto& [body, shape] : made) {
        body->shape = std::move(shape);
    }
    if (found.missing > 0) {
        f.state = FeatureState::Warning;
        f.message = tr("%n of the picked items are gone; the others were done. Edit the feature to pick again.", nullptr,
                       found.missing);
    } else if (found.guessed > 0) {
        f.state = FeatureState::Warning;
        f.message = tr("%n edge(s) changed upstream and were found by their shape. Check the result.", nullptr, found.guessed);
    }
}

// Whether `face` was picked when its normal was taken the other way (kernel::Resolved::turned).
bool tookTurned(const std::vector<kernel::FaceRef>& picked, const kernel::NamedShape& body, const TopoDS_Face& face) {
    return std::any_of(picked.begin(), picked.end(), [&](const kernel::FaceRef& ref) {
        if (ref.outward) {
            return false;
        }
        const kernel::Resolved r = kernel::resolve({&body}, ref);
        return r.turned && r.face.IsSame(face);
    });
}

// A warning on a feature whose picked faces were not all found by name.
void warnAboutFaces(Feature& f, const FoundFaces& found) {
    if (found.missing > 0) {
        f.state = FeatureState::Warning;
        f.message = tr("%n of the picked faces are gone; the others were used. Edit the feature to pick again.", nullptr,
                       found.missing);
    } else if (found.guessed > 0) {
        f.state = FeatureState::Warning;
        f.message = tr("%n face(s) changed upstream and were found by their shape. Check the result.", nullptr,
                       found.guessed);
    }
}

void buildSheet(PartModel& m, Feature& f, int index, BuildState& state) {
    const auto& p = f.sheet;
    const bool base = p.kind == SheetKind::Base;
    if (p.kind == SheetKind::Convert) {
        if (!state.sheetBody.isNull() || p.fixed.isNull()) {
            setError(f, tr("Choose a fixed face in a part without sheet metal."));
            return;
        }
        for (auto& b : state.bodies) {
            const auto fixed = kernel::resolve({&b.shape}, p.fixed);
            if (fixed.status != kernel::RefStatus::Exact) {
                continue;
            }
            std::vector<TopoDS_Edge> rips;
            for (const auto& ref : p.edges) {
                const auto pick = kernel::resolveEdge({&b.shape}, ref);
                if (pick.status != kernel::RefStatus::Exact) {
                    setError(f, tr("Pick the rip edges on the fixed face's body again."));
                    return;
                }
                rips.push_back(pick.edge);
            }
            b.shape = kernel::convertSheet(b.shape, fixed.face, rips, p.rules, p.gap, namingKey(f.id));
            state.sheetBody = b.id;
            state.sheetRules = p.rules;
            try {
                kernel::develop(b.shape, p.rules, {}, {});
            } catch (const std::exception& e) {
                f.state = FeatureState::Warning;
                f.message = tr("This sheet cannot be unfolded: %1 Walls that meet at a corner need its edge among the rips.")
                                .arg(QString::fromUtf8(e.what()));
            }
            return;
        }
        setError(f, tr("The fixed face is missing. Pick it again."));
        return;
    }
    if (base != state.sheetBody.isNull()) {
        setError(f, base ? tr("Edit the existing base flange to change its rules.")
                         : tr("Create a base flange first."));
        return;
    }
    const auto key = namingKey(f.id);
    const bool needsSketch = base || p.kind == SheetKind::Tab || p.kind == SheetKind::Bend ||
                             p.kind == SheetKind::Jog || p.kind == SheetKind::Mitre;
    const auto* sk = needsSketch ? usableSketch(m, f, index, p.sketch) : nullptr;
    if (needsSketch && !sk) {
        return;
    }
    if (base) {
        kernel::checkRules(p.rules);
        state.sheetRules = p.rules;
    }
    auto sheet = std::find_if(state.bodies.begin(), state.bodies.end(),
                              [&](const auto& b) { return b.id == state.sheetBody; });
    if (!base && sheet == state.bodies.end()) {
        setError(f, tr("The sheet body is missing."));
        return;
    }
    const auto& rules = state.sheetRules;
    if (p.kind == SheetKind::Flat) {
        if (state.unfolded) {
            setError(f, tr("Fold the sheet before making a flat pattern."));
            return;
        }
        auto flat = state.developed && state.refolded.IsSame(sheet->shape.shape) && p.fixed.isNull()
                        ? *state.developed : kernel::develop(sheet->shape, rules, p.fixed, {});
        flat.grain = p.grain;
        flat.folded = sheet->shape.shape;
        state.flat = std::make_shared<kernel::FlatPattern>(std::move(flat));
        return;
    }
    if (p.kind == SheetKind::Unfold) {
        if (state.unfolded) {
            setError(f, tr("Fold the open bends first."));
            return;
        }
        auto history = std::make_shared<std::vector<kernel::UnfoldStep>>();
        auto flat = kernel::develop(sheet->shape, rules, p.fixed, p.bends, history.get());
        if (history->empty()) {
            setError(f, tr("The sheet has no bends to open."));
            return;
        }
        sheet->shape = flat.blank;
        state.unfolded = history;
        state.developed = kernel::sheetBends(sheet->shape, rules).empty()
                              ? std::make_shared<kernel::FlatPattern>(std::move(flat)) : nullptr;
        return;
    }
    if (p.kind == SheetKind::Fold) {
        if (!state.unfolded) {
            setError(f, tr("Unfold the sheet before folding it."));
            return;
        }
        const auto folded = kernel::refold(sheet->shape, *state.unfolded);
        if (state.developed) {
            auto pattern = std::make_shared<kernel::FlatPattern>(*state.developed);
            pattern->blank = sheet->shape;
            state.developed = pattern;
            state.refolded = folded.shape;
        }
        sheet->shape = folded;
        state.unfolded.reset();
        return;
    }
    if (base || p.kind == SheetKind::Tab) {
        const auto contours = sketch::findRegions(sk->sketch);
        const bool open = !contours.openEnds.empty();
        if (open && (!base || !contours.regions.empty())) {
            setError(f, tr("Close the tab sketch or use a single open profile for a base flange."));
            return;
        }
        ExtrudeParams e;
        e.depth = open ? p.depth : rules.thickness;
        if (open) {
            e.thin.enabled = true;
            e.thin.thickness = rules.thickness;
            e.thin.side = p.centred ? ThinSide::Both : p.reverse ? ThinSide::Second : ThinSide::First;
        } else {
            e.reverse = p.reverse;
            e.end = p.centred ? EndCondition::MidPlane : EndCondition::Blind;
        }
        QString why;
        auto plate = extrudeTool(*sk, e, state, key, &why);
        if (plate.isNull()) {
            setError(f, why);
            return;
        }
        if (base) {
            if (open) {
                plate = kernel::roundProfile(plate, sk->plane.Direction(), rules, key);
            }
            applyTool(f, plate, false, false, state);
            state.sheetBody = f.body;
        } else {
            std::string error;
            auto added = kernel::fuse(sheet->shape, plate, &error);
            if (added.isNull() || kernel::computeStats(added.shape).solids != 1) {
                setError(f, tr("Place the tab against the flat sheet face."));
                return;
            }
            sheet->shape = std::move(added);
        }
        return;
    }
    TopoDS_Wire path;
    if (sk) {
        std::string error;
        path = kernel::pathWire(sk->sketch, sk->plane, &error);
        if (path.IsNull()) {
            setError(f, tr("Check the sheet profile. %1").arg(QString::fromStdString(error)));
            return;
        }
    }
    if (p.kind == SheetKind::Bend || p.kind == SheetKind::Jog) {
        sheet->shape = kernel::bendSheet(sheet->shape, path, sk->plane, rules, p, key);
        return;
    }
    std::vector<TopoDS_Edge> edges;
    for (const auto& ref : p.edges) {
        const auto resolved = kernel::resolveEdge({&sheet->shape}, ref);
        if (resolved.edge.IsNull()) {
            setError(f, tr("A sheet edge is missing. Pick the free edge again."));
            return;
        }
        if (resolved.status != kernel::RefStatus::Exact) {
            f.state = FeatureState::Warning;
            f.message = tr("A sheet edge changed and was found by shape. Check the result.");
        }
        edges.push_back(resolved.edge);
    }
    sheet->shape = kernel::sheetEdges(sheet->shape, edges, path, sk ? sk->plane : gp_Ax3(), rules, p, key);
}

void buildRib(PartModel& m, Feature& f, int index, BuildState& state) {
    const auto* sk = usableSketch(m, f, index, f.rib.sketch);
    if (!sk) {
        return;
    }
    std::string error;
    auto targets = shapesOf(state);
    std::erase_if(targets, [](const auto* shape) { return kernel::isSurface(shape->shape); });
    const auto tool = kernel::rib(sk->sketch, sk->plane, f.rib, targets, namingKey(f.id), error);
    if (tool.isNull()) {
        setError(f, tr("Cannot build the wall. %1").arg(QString::fromStdString(error)));
        return;
    }
    bool touched = false;
    QString why;
    if (!applyToolTo(state, tool, false, true, {}, f.id, &touched, &why)) {
        setError(f, why);
    } else if (!touched) {
        setError(f, tr("The wall misses the body. Reverse the direction or move the sketch."));
    }
}

void buildDome(Feature& f, BuildState& state) {
    const auto& p = f.dome;
    if (p.faces.empty()) {
        setError(f, tr("Pick one or more flat faces."));
        return;
    }
    const auto found = findFaces(shapesOf(state), p.faces);
    if (found.missing || found.byBody.empty()) {
        setError(f, tr("A face of the dome is gone. Pick the faces again."));
        return;
    }
    for (const auto& [index, faces] : found.byBody) {
        if (!requireSolid(f, state.bodies[static_cast<size_t>(index)])) {
            return;
        }
        auto& body = state.bodies[static_cast<size_t>(index)].shape;
        const auto original = body;
        for (const auto& face : faces) {
            const auto support = kernel::referenceTo(original, face);
            const auto key = namingKey(f.id) + "/Cap(" + support.name + ")";
            std::string error;
            const auto tool = kernel::dome(original, face, tookTurned(p.faces, original, face) ? -p.height : p.height, p.continuous, key, error);
            if (tool.isNull()) {
                setError(f, tr("Cannot make the dome. %1").arg(QString::fromStdString(error)));
                return;
            }
            // A dent may break through a thin wall away from the apex, or meet
            // a dent on another face of this same feature.
            if (p.height < 0) {
                const auto outside = kernel::cut(tool, body, &error);
                if (outside.isNull() || kernel::hasSolid(outside.shape)) {
                    setError(f, tr("The dent breaks through the body. Reduce its depth."));
                    return;
                }
            }
            body = p.height < 0 ? kernel::cut(body, tool, &error) : kernel::fuse(body, tool, &error);
            if (body.isNull() || !kernel::hasSolid(body.shape)) {
                setError(f, tr("Try a smaller dome height. %1").arg(QString::fromStdString(error)));
                return;
            }
            dropLostThreads(state, tool.shape);
        }
    }
    warnAboutFaces(f, found);
}

// Plate joint: the fingers of each plate cut from the other.
void buildJoint(Feature& f, BuildState& state) {
    const JointParams& p = f.joint;
    const auto find = [&state](const QUuid& id) {
        for (size_t i = 0; i < state.bodies.size(); ++i) {
            if (state.bodies[i].id == id) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    if (p.first.isNull() || p.second.isNull() || p.first == p.second) {
        setError(f, tr("Choose the two plates to join."));
        return;
    }
    const int a = find(p.first), b = find(p.second);
    if (a < 0 || b < 0) {
        setError(f, tr("A plate of the joint is gone. Edit the feature and choose it again."));
        return;
    }
    if (p.fingers < 2 || p.fingers > kMaxJointFingers) {
        setError(f, tr("A joint has 2 to %1 fingers.").arg(kMaxJointFingers));
        return;
    }
    if (!requireSolid(f, state.bodies[static_cast<size_t>(a)]) || !requireSolid(f, state.bodies[static_cast<size_t>(b)])) {
        return;
    }
    auto& first = state.bodies[static_cast<size_t>(a)].shape;
    auto& second = state.bodies[static_cast<size_t>(b)].shape;
    std::string error;
    const kernel::JointCuts cuts = kernel::jointCuts(first, second, p, namingKey(f.id), error);
    if (cuts.fromFirst.isNull()) {
        setError(f, error.find("overlap") != std::string::npos
                        ? tr("The plates do not overlap. Make one run into the other where they meet.")
                    : error.find("clearance") != std::string::npos
                        ? tr("The clearance is as wide as a finger. Use fewer fingers or less clearance.")
                        : tr("The joint failed: %1.").arg(QString::fromStdString(error)));
        return;
    }
    kernel::NamedShape cutFirst = kernel::cut(first, cuts.fromFirst, &error);
    kernel::NamedShape cutSecond =
        cutFirst.isNull() ? kernel::NamedShape() : kernel::cut(second, cuts.fromSecond, &error);
    if (cutSecond.isNull() || !kernel::hasSolid(cutFirst.shape) || !kernel::hasSolid(cutSecond.shape)) {
        setError(f, tr("The joint failed: %1.").arg(QString::fromStdString(error)));
        return;
    }
    first = std::move(cutFirst);
    second = std::move(cutSecond);
}

// Dogbones: for each picked face, its body's inside corners square to it relieved.
void buildDogbone(Feature& f, BuildState& state) {
    const DogboneParams& p = f.dogbone;
    if (p.faces.empty()) {
        setError(f, tr("Pick a flat face on the side the tool comes from."));
        return;
    }
    if (!(p.toolDiameter > 0.0)) {
        setError(f, tr("The tool diameter must be more than 0."));
        return;
    }
    const auto found = findFaces(shapesOf(state), p.faces);
    if (found.missing || found.byBody.empty()) {
        setError(f, tr("A face of the dogbones is gone. Pick the faces again."));
        return;
    }
    int narrow = 0; // corners the tool cannot get into
    for (const auto& [index, faces] : found.byBody) {
        if (!requireSolid(f, state.bodies[static_cast<size_t>(index)])) {
            return;
        }
        auto& body = state.bodies[static_cast<size_t>(index)].shape;
        std::vector<std::pair<gp_Dir, bool>> directions; // once each, and whether picked from both sides
        for (const auto& face : faces) {
            const std::optional<gp_Pln> plane = kernel::planeOfFace(face);
            if (!plane) {
                setError(f, tr("Pick flat faces: the tool comes square to them."));
                return;
            }
            const gp_Dir n = plane->Axis().Direction();
            const auto same = std::find_if(directions.begin(), directions.end(), [&](const auto& d) { return d.first.IsParallel(n, 1e-9); });
            if (same == directions.end()) {
                directions.emplace_back(n, false);
            } else {
                same->second = same->second || same->first.IsOpposite(n, 1e-9);
            }
        }
        for (const auto& [d, bothSides] : directions) {
            int corners = 0, tight = 0;
            std::string error;
            const auto tool = kernel::dogboneTool(body, d, bothSides, p.toolDiameter, namingKey(f.id), corners, tight, error);
            narrow += tight;
            if (tool.isNull()) {
                setError(f, tight > 0 ? tr("The tool is too wide: it does not fit between the walls of these pockets.")
                                      : tr("No inside corners run square to the picked face."));
                return;
            }
            auto relieved = kernel::cut(body, tool, &error);
            if (relieved.isNull() || !kernel::hasSolid(relieved.shape)) {
                setError(f, error.empty() ? tr("The tool is so wide that nothing would be left of the body.")
                                          : tr("The dogbones failed: %1.").arg(QString::fromStdString(error)));
                return;
            }
            body = std::move(relieved);
            dropLostThreads(state, tool.shape);
        }
    }
    if (narrow > 0) {
        f.state = FeatureState::Warning;
        f.message = tr("%n corner(s) were left square: the tool does not fit between the walls there.", nullptr, narrow);
    }
    warnAboutFaces(f, found);
}

// Thread: the picked cylinder's axis and extent, the end it starts from, then the groove cut from
// its body.
void buildThread(Feature& f, BuildState& state) {
    const ThreadParams& p = f.thread;
    if (!p.face) {
        setError(f, tr("Pick the cylindrical face to thread: a shaft or the wall of a hole."));
        return;
    }
    const auto found = findFaces(shapesOf(state), {*p.face});
    if (found.missing || found.byBody.empty() || found.byBody.begin()->second.empty()) {
        setError(f, tr("The threaded face is gone. Pick it again."));
        return;
    }
    const int index = found.byBody.begin()->first;
    const TopoDS_Face face = found.byBody.begin()->second.front();
    const auto seat = kernel::threadSeat(face, state.bodies[static_cast<size_t>(index)].shape.shape);
    if (!seat) {
        setError(f, tr("A thread goes on a cylindrical face: the side of a shaft or the wall of a hole."));
        return;
    }
    const gp_Ax3& axes = seat->axes;
    const gp_Vec axis(axes.Direction());
    const double v0 = seat->from, v1 = seat->to;
    const double faceLength = v1 - v0;
    if (p.offset < 0 || p.offset >= faceLength - 1e-6) {
        setError(f, tr("The thread's offset must be less than the face's length (%1 mm).").arg(faceLength, 0, 'f', 2));
        return;
    }
    const double length = p.fullLength ? faceLength - p.offset : p.length;
    if (p.offset + length > faceLength + 1e-6) {
        setError(f, tr("The thread runs past the end of the face: make it at most %1 mm long.")
                        .arg(faceLength - p.offset, 0, 'f', 2));
        return;
    }
    if (!seat->internal && 2.0 * seat->radius > p.major + std::max(p.pitch, 0.1 * p.major) + 2.0 * p.clearance) {
        setError(f, tr("The shaft is Ø%1, too thick for a Ø%2 thread. Choose a larger thread or make the shaft thinner first.")
                        .arg(2.0 * seat->radius, 0, 'g', 6)
                        .arg(p.major, 0, 'g', 6));
        return;
    }
    const gp_Dir along = p.flip ? axes.Direction().Reversed() : axes.Direction();
    const gp_Pnt start = axes.Location().Translated(axis * (p.flip ? v1 : v0) + gp_Vec(along) * p.offset);
    kernel::ThreadCut cut;
    cut.form = threadForm(p.family, p.major, p.pitch);
    cut.length = length;
    cut.clearance = p.clearance;
    cut.internal = seat->internal;
    cut.leftHand = p.leftHand;
    cut.openStart = (p.flip ? seat->openTo : seat->openFrom) && p.offset < 1e-6;
    cut.openEnd = (p.flip ? seat->openFrom : seat->openTo) && p.offset + length > faceLength - 1e-6;
    std::string error;
    const TopoDS_Shape groove = kernel::threadGroove(gp_Ax3(start, along, axes.XDirection()), seat->radius, cut, error);
    if (groove.IsNull()) {
        setError(f, QString::fromStdString(error));
        return;
    }
    kernel::NamedShape tool;
    tool.shape = groove;
    for (TopExp_Explorer it(groove, TopAbs_FACE); it.More(); it.Next()) {
        tool.add(TopoDS::Face(it.Current()), namingKey(f.id) + "/Thread");
    }
    if (!requireSolid(f, state.bodies[static_cast<size_t>(index)])) {
        return;
    }
    auto& body = state.bodies[static_cast<size_t>(index)].shape;
    body = kernel::cut(body, tool, &error);
    if (body.isNull() || !kernel::hasSolid(body.shape)) {
        setError(f, tr("The thread could not be cut into the body. %1").arg(QString::fromStdString(error)));
        return;
    }
    BuiltThread thread;
    thread.feature = f.id;
    thread.axis = gp_Ax1(start, along);
    thread.diameter = p.major;
    thread.length = thread.depth = length;
    thread.cosmetic = false;
    thread.external = !seat->internal;
    thread.minor = p.major - 2.0 * kernel::threadDepth(cut.form);
    state.threads.push_back(thread);
    warnAboutFaces(f, found);
}

void buildEmboss(PartModel& m, Feature& f, int index, BuildState& state) {
    const EmbossParams& p = f.emboss;
    const SketchFeature* sk = usableSketch(m, f, index, p.sketch);
    if (!sk) {
        return;
    }
    if (!p.face) {
        setError(f, p.engrave ? tr("Pick the face to engrave: a flat or cylindrical one.")
                              : tr("Pick the face to emboss on: a flat or cylindrical one."));
        return;
    }
    const auto found = findFaces(shapesOf(state), {*p.face});
    if (found.missing || found.byBody.empty() || found.byBody.begin()->second.empty()) {
        setError(f, tr("The face is gone. Pick it again."));
        return;
    }
    if (!(p.height > 0)) {
        setError(f, p.engrave ? tr("The depth must be more than zero.") : tr("The height must be more than zero."));
        return;
    }
    const int bodyIndex = found.byBody.begin()->first;
    const sketch::Contours contours = sketch::findRegions(sk->sketch);
    const std::vector<int> regions = kernel::defaultRegions(contours);
    if (regions.empty()) {
        setError(f, tr("The sketch has no closed shape or text."));
        return;
    }
    std::string error;
    const kernel::Profile profile = kernel::buildProfile(sk->sketch, sk->plane, contours, regions, &error);
    if (profile.empty()) {
        setError(f, tr("The sketch's shapes could not be used: %1.").arg(QString::fromStdString(error)));
        return;
    }
    if (!requireSolid(f, state.bodies[static_cast<size_t>(bodyIndex)])) {
        return;
    }
    auto& body = state.bodies[static_cast<size_t>(bodyIndex)].shape;
    const TopoDS_Face onto = found.byBody.begin()->second.front();
    const double height = p.engrave ? -p.height : p.height;
    const auto solids = [](const TopoDS_Shape& shape) {
        int n = 0;
        for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
            ++n;
        }
        return n;
    };
    const int before = solids(body.shape);
    const auto volumeOf = [](const TopoDS_Shape& shape) { return kernel::massProperties(shape, 0).volume; };
    const double was = volumeOf(body.shape), whole = kernel::embossVolume(profile, onto, height);
    const double slack = 2e-3 * whole + 1e-7 * std::abs(was);
    // The library can lose a wall of a letter where it goes through the face and say nothing. So what was added or
    // taken must be the shape. Where that is not so (part of it is off the face, or there is nothing under it), it is
    // done again with a shape that stands on the face, or goes further through a round one: two must come to the same.
    struct Attempt {
        kernel::NamedShape result;
        double changed;
        QString problem;
    };
    std::vector<Attempt> attempts;
    // Older files had the first only. What refers to an edge of a letter (all its walls have one name) relies on the
    // order the faces come in, so where both come to the same theirs stay with it.
    const bool older = std::ranges::any_of(sk->sketch.curves(), [](const sketch::Curve& c) { return c.cornersOnly; });
    const bool flat = BRepAdaptor_Surface(onto).GetType() == GeomAbs_Plane;
    for (const double reach : flat ? std::vector{1.0, 0.0} : std::vector{1.0, 2.5, 0.4}) {
        const kernel::NamedShape tool = kernel::embossTool(profile, sk->plane, onto, height, namingKey(f.id), error, reach);
        if (tool.isNull()) {
            if (!attempts.empty()) {
                continue; // only this far it cannot reach
            }
            setError(f, QString::fromStdString(error)); // the face or the sketch does not suit
            return;
        }
        // Not simplified: merging the edges round letters spoils them.
        Attempt now{p.engrave ? kernel::cut(body, tool, &error, false) : kernel::fuse(body, tool, &error, false), 0.0, {}};
        const bool built = !now.result.isNull() && kernel::hasSolid(now.result.shape);
        if (!built) {
            now.problem = tr("The shapes could not be joined to the body. %1").arg(QString::fromStdString(error));
        } else if (!p.engrave && solids(now.result.shape) > before) {
            now.problem = tr("Part of the sketch is off the face: move it onto the face.");
        } else {
            now.changed = std::abs(volumeOf(now.result.shape) - was);
        }
        const bool right = now.problem.isEmpty() && std::abs(now.changed - whole) <= slack;
        const auto same = std::ranges::find_if(attempts, [&](const Attempt& a) {
            return built && a.problem == now.problem && std::abs(a.changed - now.changed) <= slack;
        });
        if (same != attempts.end() && older) {
            now = std::move(*same);
        }
        const bool taken = right || same != attempts.end();
        attempts.push_back(std::move(now));
        if (taken || wasStopped(error)) {
            if (attempts.back().problem.isEmpty()) {
                body = std::move(attempts.back().result);
                warnAboutFaces(f, found);
                return;
            }
            break;
        }
    }
    if (const QString& problem = attempts.back().problem; !problem.isEmpty()) {
        setError(f, problem);
        return;
    }
    setError(f, tr("The shapes could not be joined to the body without spoiling it. Try another font or size, or "
                   "extrude the sketch instead."));
}

// The faces of `refs` as they are now, in one list; false, with an error on `f`, if any are gone.
bool facesNow(Feature& f, const BuildState& state, const std::vector<kernel::FaceRef>& refs, std::vector<TopoDS_Face>& faces) {
    const FoundFaces found = findFaces(shapesOf(state), refs);
    if (found.missing > 0) {
        setError(f, tr("A face it uses is gone. Pick the faces again."));
        return false;
    }
    for (const auto& [body, list] : found.byBody) {
        faces.insert(faces.end(), list.begin(), list.end());
    }
    warnAboutFaces(f, found);
    return true;
}

void buildCurve(PartModel& m, Feature& f, int index, BuildState& state) {
    const CurveParams& p = f.curve;
    std::string error;
    TopoDS_Shape shape;
    if (p.kind == CurveKind::Intersection) {
        std::vector<TopoDS_Face> faces, others;
        if (!facesNow(f, state, p.faces, faces) || !facesNow(f, state, p.others, others)) {
            return;
        }
        std::optional<gp_Pln> plane;
        if (p.plane) {
            QString why;
            const std::optional<gp_Ax3> at = resolvePlane(*p.plane, state, &why);
            if (!at) {
                setError(f, why);
                return;
            }
            plane = gp_Pln(*at);
        }
        shape = kernel::intersection(faces, plane, others, error);
    } else {
        const SketchFeature* sk = usableSketch(m, f, index, p.sketch);
        if (!sk) {
            return;
        }
        if (p.kind == CurveKind::Projected) {
            std::vector<TopoDS_Face> faces;
            if (!facesNow(f, state, p.faces, faces)) {
                return;
            }
            try {
                shape = kernel::projectOnto(kernel::sketchEdges(sk->sketch, sk->plane), faces, sk->plane.Direction(), error);
            } catch (const Standard_Failure&) {
                error = "The sketch's curves could not be made.";
            }
        } else {
            const sketch::Curve* circle = nullptr;
            int circles = 0;
            for (const sketch::Curve& c : sk->sketch.curves()) {
                if (c.type == sketch::CurveType::Circle) {
                    circle = &c;
                    ++circles;
                }
            }
            if (circles != 1) {
                setError(f, p.kind == CurveKind::Helix ? tr("Draw one circle in its sketch: the helix starts on it.")
                                                       : tr("Draw one circle in its sketch: the spiral starts on it."));
                return;
            }
            const sketch::P2 c = sketch::centerOf(sk->sketch, *circle);
            const gp_Pnt centre = sk->plane.Location().Translated(gp_Vec(sk->plane.XDirection()) * c.x +
                                                                    gp_Vec(sk->plane.YDirection()) * c.y);
            const gp_Dir up = p.reverse && p.kind == CurveKind::Helix ? sk->plane.Direction().Reversed() : sk->plane.Direction();
            kernel::HelixSizes sizes = p.sizes();
            sizes.radius = circle->radius;
            const gp_Ax3 place(centre, up, sk->plane.XDirection());
            shape = p.kind == CurveKind::Helix ? kernel::helix(place, sizes, error) : kernel::spiral(place, sizes, error);
        }
    }
    if (shape.IsNull()) {
        setError(f, QString::fromStdString(error));
        return;
    }
    state.curves.push_back({f.id, shape});
}

void buildFaceEdit(const PartModel& m, Feature& f, BuildState& state) {
    const auto& p = f.faceEdit;
    auto found = findFaces(shapesOf(state), p.faces);
    if (found.missing || found.byBody.size() != 1) {
        setError(f, tr("Pick the faces to edit on one body."));
        return;
    }
    const auto& [index, faces] = *found.byBody.begin();
    auto& body = state.bodies[static_cast<size_t>(index)];
    if (!(p.kind == FaceEditKind::Delete && !p.heal) && !requireSolid(f, body)) {
        return;
    }
    kernel::FaceChange change;
    change.kind = p.kind;
    change.heal = p.heal;
    change.distance = p.distance;
    QString why;
    if (p.kind == FaceEditKind::Move) {
        if (std::abs(p.angle) < 1e-9 && std::hypot(p.dx, p.dy, p.dz) < 1e-7) {
            setError(f, tr("Enter a move distance or angle."));
            return;
        }
        if (std::abs(p.angle) > 1e-9) {
            const auto axis = resolveAxis(p.axis, state, &why);
            if (!axis) {
                setError(f, why);
                return;
            }
            change.motion.SetRotation(*axis, p.angle * std::numbers::pi / 180);
        }
        gp_Trsf shift;
        shift.SetTranslation(gp_Vec(p.dx, p.dy, p.dz));
        change.motion = shift * change.motion;
    } else if (p.kind == FaceEditKind::Replace) {
        if (!p.surface.isNull()) {
            const auto it = std::find_if(state.bodies.begin(), state.bodies.end(),
                                         [&](const auto& b) { return b.id == p.surface; });
            if (it == state.bodies.end() || !it->isSurface()) {
                setError(f, tr("Choose a surface body for the replacement."));
                return;
            }
            TopExp_Explorer face(it->shape.shape, TopAbs_FACE);
            change.replacement = TopoDS::Face(face.Current());
            face.Next();
            if (face.More()) {
                setError(f, tr("This sheet has several faces. Pick one of them as the replacement."));
                return;
            }
        } else if (p.plane.face) {
            if (p.plane.face->isNull()) {
                setError(f, tr("Pick the replacement face."));
                return;
            }
            const auto target = kernel::resolve(shapesOf(state), *p.plane.face);
            if (target.status == kernel::RefStatus::Missing) {
                setError(f, tr("The replacement face is missing. Pick it again."));
                return;
            }
            found.guessed += target.status != kernel::RefStatus::Exact;
            change.replacement = target.face;
        } else {
            const auto plane = resolvePlane(p.plane, state, &why);
            if (!plane) {
                setError(f, why);
                return;
            }
            change.replacement = BRepBuilderAPI_MakeFace(gp_Pln(*plane), -1, 1, -1, 1).Face();
        }
    }
    const auto started = std::chrono::steady_clock::now();
    try {
        change.tangent = p.tangent;
        if (p.kind == FaceEditKind::Push && faces.size() == 1 && tookTurned(p.faces, body.shape, faces.front())) {
            change.distance = -change.distance;
        }
        body.shape = kernel::editFaces(body.shape, faces, change, namingKey(f.id));
    } catch (const std::runtime_error& e) {
        const auto* blocked = dynamic_cast<const kernel::FaceInTheWay*>(&e);
        QString text = QString::fromUtf8(e.what());
        if (blocked) {
            const std::string key = blocked->name.substr(0, blocked->name.find('/'));
            const auto maker = std::find_if(m.features.begin(), m.features.end(), [&key](const Feature& g) { return namingKey(g.id) == key; });
            if (maker != m.features.end()) {
                text = tr("The edit would take away a face of %1. Reduce the change, or delete that face first.").arg(m.featureName(*maker));
            }
        }
        if ((p.kind == FaceEditKind::Push || p.kind == FaceEditKind::Offset) && std::abs(p.distance) < kernel::kModelLimit) {
            const double sign = p.distance < 0 ? -1.0 : 1.0;
            const SizeHint hint = largestThatWorks(std::abs(p.distance), msSince(started), lengthStep(m), [&](double size) {
                kernel::FaceChange less = change;
                less.distance = std::copysign(size, change.distance);
                return !kernel::editFaces(body.shape, faces, less, namingKey(f.id)).isNull();
            });
            if (hint.size) {
                text += QLatin1Char(' ') + tr("Up to %1 works.").arg(lengthText(sign * *hint.size, m));
            }
        }
        setError(f, text);
        return;
    }
    warnAboutFaces(f, found);
}

// Shell: find the faces to remove again, then hollow out each body that has some.
void buildShell(const PartModel& m, Feature& f, BuildState& state) {
    const ShellParams& p = f.shell;
    if (p.faces.empty()) {
        setError(f, tr("Pick the faces to remove."));
        return;
    }
    const FoundFaces found = findFaces(shapesOf(state), p.faces);
    if (found.byBody.empty()) {
        setError(f, tr("The picked faces are gone. Edit the feature and pick them again."));
        return;
    }
    std::vector<std::pair<BuiltBody*, kernel::NamedShape>> made; // put in place when all of them are
    for (const auto& [index, faces] : found.byBody) {
        if (!requireSolid(f, state.bodies[static_cast<size_t>(index)])) {
            return;
        }
        BuiltBody& body = state.bodies[static_cast<size_t>(index)];
        std::string error;
        const auto started = std::chrono::steady_clock::now();
        kernel::NamedShape result = kernel::shell(body.shape, faces, p.thickness, p.outward, namingKey(f.id), &error);
        if (result.isNull()) {
            SizeHint hint;
            if (!wasStopped(error)) {
                hint = largestThatWorks(p.thickness, msSince(started), lengthStep(m), [&](double size) {
                    return worksOnAll(state, found.byBody, index, [&](const kernel::NamedShape& shape, const auto& picked) {
                        return kernel::shell(shape, picked, size, p.outward, namingKey(f.id), nullptr);
                    });
                });
            }
            setError(f, hint.size   ? tr("Walls of %1 do not fit this body. Up to %2 works.").arg(lengthText(p.thickness, m), lengthText(*hint.size, m))
                        : hint.none ? tr("The body cannot be hollowed out with these faces open, however thin the walls. Open other faces, "
                                         "or shell it before the features that are in the way.")
                                    : tr("The shell failed: %1.").arg(QString::fromStdString(error)));
            return;
        }
        made.emplace_back(&body, std::move(result));
    }
    for (auto& [body, shape] : made) {
        body->shape = std::move(shape);
    }
    warnAboutFaces(f, found);
}

// Draft: find the neutral plane and the faces again, then tilt the faces of each body.
void buildDraft(Feature& f, BuildState& state) {
    const DraftParams& p = f.draft;
    if (p.neutral.isNull()) {
        setError(f, tr("Pick the neutral plane: a flat face that stays where it is."));
        return;
    }
    if (p.faces.empty()) {
        setError(f, tr("Pick the faces to draft."));
        return;
    }
    const std::vector<const kernel::NamedShape*> shapes = shapesOf(state);
    const kernel::Resolved neutral = kernel::resolve(shapes, p.neutral);
    if (neutral.status == kernel::RefStatus::Missing) {
        setError(f, tr("The neutral plane is gone. Edit the feature and pick it again."));
        return;
    }
    const std::optional<gp_Pln> plane = kernel::planeOfFace(neutral);
    if (!plane) {
        setError(f, tr("The neutral plane must be a flat face."));
        return;
    }
    const FoundFaces found = findFaces(shapes, p.faces);
    if (found.byBody.empty()) {
        setError(f, tr("The picked faces are gone. Edit the feature and pick them again."));
        return;
    }
    // The faces lean in going away from the neutral face into the material.
    const gp_Dir pull = plane->Axis().Direction().Reversed();
    std::vector<std::pair<BuiltBody*, kernel::NamedShape>> made; // put in place when all of them are
    for (const auto& [index, faces] : found.byBody) {
        if (!requireSolid(f, state.bodies[static_cast<size_t>(index)])) {
            return;
        }
        BuiltBody& body = state.bodies[static_cast<size_t>(index)];
        std::string error;
        const auto started = std::chrono::steady_clock::now();
        kernel::NamedShape result =
            kernel::draft(body.shape, faces, *plane, pull, p.reverse ? -p.angle : p.angle, namingKey(f.id), &error);
        if (result.isNull()) {
            SizeHint hint;
            if (!wasStopped(error)) {
                hint = largestThatWorks(std::abs(p.angle), msSince(started), 0.0, [&](double size) {
                    const double angle = std::copysign(size, p.angle);
                    return worksOnAll(state, found.byBody, index, [&](const kernel::NamedShape& shape, const auto& picked) {
                        return kernel::draft(shape, picked, *plane, pull, p.reverse ? -angle : angle, namingKey(f.id), nullptr);
                    });
                });
            }
            // A round along the edge has to be made after the draft: it cannot lean over with the face.
            const bool runsOn = hint.none && std::any_of(faces.begin(), faces.end(), [&](const TopoDS_Face& face) {
                for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
                    const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
                    if (!BRep_Tool::Degenerated(edge) && kernel::adjacentFaces(body.shape.shape, edge).size() == 2 &&
                        !kernel::sharpEdge(body.shape.shape, edge)) {
                        return true;
                    }
                }
                return false;
            });
            setError(f, hint.size ? tr("These faces cannot lean by %1°. Up to %2° works.").arg(p.angle, 0, 'g', 4).arg(std::copysign(*hint.size, p.angle), 0, 'g', 4)
                        : runsOn  ? tr("These faces run smoothly into a round, which is in the way. Draft them before rounding their edges.")
                                  : tr("The draft failed: %1.").arg(QString::fromStdString(error)));
            return;
        }
        made.emplace_back(&body, std::move(result));
    }
    for (auto& [body, shape] : made) {
        body->shape = std::move(shape);
    }
    warnAboutFaces(f, found);
    if (f.state == FeatureState::Ok && neutral.status != kernel::RefStatus::Exact) {
        f.state = FeatureState::Warning;
        f.message = tr("The neutral plane changed upstream and was found by its shape. Check the result.");
    }
}

void buildPlane(Feature& f, BuildState& state) {
    QString why;
    const std::optional<gp_Ax3> axes = planeOf(f.plane, state, &why);
    if (!axes) {
        setError(f, why);
        return;
    }
    state.planes.push_back({f.id, *axes});
}

// Combine: the main body joined with, cut by or cut down to the other bodies, one after another.
void buildCombine(Feature& f, BuildState& state) {
    const CombineParams& p = f.combine;
    const auto find = [&state](const QUuid& id) {
        for (size_t i = 0; i < state.bodies.size(); ++i) {
            if (state.bodies[i].id == id) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    const int target = find(p.target);
    if (target < 0) {
        setError(f, p.target.isNull() ? tr("Choose the main body.")
                                      : tr("The main body is gone. Edit the feature and choose it again."));
        return;
    }
    std::vector<int> tools;
    for (const QUuid& id : p.tools) {
        const int i = find(id);
        if (i >= 0 && i != target && std::find(tools.begin(), tools.end(), i) == tools.end()) {
            tools.push_back(i);
        }
    }
    if (tools.empty()) {
        setError(f, p.tools.empty() ? tr("Choose the bodies to combine with the main body.")
                    : std::ranges::all_of(p.tools, [&p](const QUuid& id) { return id == p.target; })
                                    ? tr("A body cannot be combined with itself. Choose another one.")
                                    : tr("The bodies to combine are gone. Edit the feature and choose them again."));
        return;
    }
    // Adding or subtracting takes all the tools in one boolean; what is common to all of them
    // needs one per tool (one boolean would keep what the main body shares with any of them).
    if (!requireSolid(f, state.bodies[static_cast<size_t>(target)]) ||
        !std::all_of(tools.begin(), tools.end(), [&](int i) { return requireSolid(f, state.bodies[static_cast<size_t>(i)]); })) {
        return;
    }
    kernel::NamedShape result = state.bodies[static_cast<size_t>(target)].shape;
    std::vector<kernel::NamedShape> operands;
    if (p.op == CombineOp::Common) {
        for (const int i : tools) {
            operands.push_back(state.bodies[static_cast<size_t>(i)].shape);
        }
    } else {
        std::vector<kernel::NamedShape> all;
        for (const int i : tools) {
            all.push_back(state.bodies[static_cast<size_t>(i)].shape);
        }
        operands.push_back(compoundOf(all));
    }
    for (const kernel::NamedShape& tool : operands) {
        std::string error;
        kernel::NamedShape next = p.op == CombineOp::Add        ? kernel::fuse(result, tool, &error)
                                  : p.op == CombineOp::Subtract ? kernel::cut(result, tool, &error)
                                                                : kernel::common(result, tool, &error);
        if (next.isNull()) {
            setError(f, tr("The combine failed: %1.").arg(QString::fromStdString(error)));
            return;
        }
        result = std::move(next);
    }
    std::vector<int> missed; // tools that take nothing away: they stay in the part
    if (p.op == CombineOp::Subtract) {
        const kernel::NamedShape& main = state.bodies[static_cast<size_t>(target)].shape;
        const double before = std::abs(kernel::massProperties(main.shape, 1.0).volume);
        const auto takesAway = [&](const TopoDS_Shape& rest) {
            return before - std::abs(kernel::massProperties(rest, 1.0).volume) > 1e-9 * before;
        };
        if (!takesAway(result.shape)) {
            setError(f, tr("Nothing is subtracted: the bodies to take away do not reach into the main body."));
            return;
        }
        for (size_t i = 0; i < tools.size() && tools.size() > 1; ++i) {
            const kernel::NamedShape& tool = state.bodies[static_cast<size_t>(tools[i])].shape;
            const kernel::NamedShape rest = kernel::touches(main.shape, tool.shape) ? kernel::cut(main, tool) : main;
            if (!rest.isNull() && !takesAway(rest.shape)) {
                missed.push_back(tools[i]);
            }
        }
    }
    if (!kernel::hasSolid(result.shape)) {
        setError(f, p.op == CombineOp::Common ? tr("The bodies do not overlap, so they share nothing.")
                                              : tr("Nothing of the main body would be left."));
        return;
    }
    const auto solids = [](const TopoDS_Shape& shape) {
        int n = 0;
        for (TopExp_Explorer it(shape, TopAbs_SOLID); it.More(); it.Next()) {
            ++n;
        }
        return n;
    };
    if (std::any_of(p.tools.begin(), p.tools.end(), [&](const QUuid& id) { return find(id) < 0; })) {
        f.state = FeatureState::Warning;
        f.message = tr("Some of the bodies to combine are gone; the others were used.");
    } else if (p.op == CombineOp::Add &&
               solids(result.shape) > solids(state.bodies[static_cast<size_t>(target)].shape.shape)) {
        f.state = FeatureState::Warning;
        f.message = tr("Some of the bodies do not touch the main body, so it is now in pieces.");
    } else if (!missed.empty()) {
        f.state = FeatureState::Warning;
        f.message = tr("Some of the bodies to take away do not reach into the main body; they were left as they are.");
    }
    state.bodies[static_cast<size_t>(target)].shape = std::move(result);
    if (p.op == CombineOp::Add || !p.keepTools) {
        std::erase_if(tools, [&missed](int i) { return std::find(missed.begin(), missed.end(), i) != missed.end(); });
        std::sort(tools.begin(), tools.end(), std::greater<>());
        for (const int i : tools) {
            state.bodies.erase(state.bodies.begin() + i);
        }
    }
    dropLostThreads(state, nullptr); // tapped holes filled, cut away or gone with a body
}

// Move/Copy Body: turned about the axis, then moved; copies keep stable ids of their own.
bool checkTargets(Feature& f, const BuildState& state, const std::vector<QUuid>& ids) {
    if (ids.empty() || std::any_of(ids.begin(), ids.end(), [&](const QUuid& id) {
            return std::none_of(state.bodies.begin(), state.bodies.end(), [&](const auto& b) { return b.id == id; });
        })) {
        setError(f, tr("Choose one or more bodies that exist before this feature."));
        return false;
    }
    return true;
}

// What a copy of a structural member is cut from. Its ends follow those of the member it was made of.
std::shared_ptr<const kernel::Stock> copiedStock(const BuiltBody& source, const gp_Trsf& move, const TopoDS_Shape& copy) {
    if (!source.stock) {
        return {};
    }
    auto stock = std::make_shared<kernel::Stock>(kernel::movedStock(*source.stock, move, copy));
    stock->key.clear();
    return stock;
}

// Puts a body where `move` takes it, as `shape`.
void replaceMoved(BuiltBody& body, const gp_Trsf& move, kernel::NamedShape shape) {
    if (body.stock) {
        auto stock = std::make_shared<kernel::Stock>(kernel::movedStock(*body.stock, move, shape.shape));
        if (!body.stock->made.IsSame(body.shape.shape) || std::abs(move.ScaleFactor() - 1.0) > 1e-9) {
            stock->made.Nullify();
        }
        body.stock = std::move(stock);
    }
    body.shape = std::move(shape);
}

// The snap hooks of a moved or evenly scaled body go with it, for the grooves made for them later.
void moveHooks(BuildState& state, const QUuid& body, const gp_Trsf& move) {
    const double scale = std::abs(move.ScaleFactor());
    for (BuiltHook& h : state.hooks) {
        if (h.body == body) {
            h.axes.Transform(move);
            for (double* size : {&h.sizes.length, &h.sizes.root, &h.sizes.tip, &h.sizes.width, &h.sizes.catchDepth}) {
                *size *= scale;
            }
        }
    }
}

// Members that lost an end or were cut in two have the length they are now, not that of before.
void measureMembers(const BuildState& before, BuildState& after) {
    for (BuiltBody& b : after.bodies) {
        if (!b.stock || b.stock->made.IsSame(b.shape.shape) || b.isSurface()) {
            continue;
        }
        const auto old = std::find_if(before.bodies.begin(), before.bodies.end(), [&b](const BuiltBody& o) { return o.id == b.id; });
        if (old == before.bodies.end() || !old->shape.shape.IsSame(b.shape.shape)) {
            b.stock = std::make_shared<kernel::Stock>(kernel::workedStock(*b.stock, b.shape.shape));
        }
    }
}

void buildScale(Feature& f, BuildState& state) {
    const auto& p = f.scale;
    if (!checkTargets(f, state, p.bodies)) {
        return;
    }
    QString why;
    const auto point = p.aboutMass ? std::optional<gp_Pnt>{}
                       : p.point.kind == PointKind::Reference ? resolvePoint(p.point.ref, state, &why)
                                                             : pointOf(p.point, state, &why);
    if (!p.aboutMass && !point) {
        setError(f, why);
        return;
    }
    for (auto& b : state.bodies) {
        if (std::find(p.bodies.begin(), p.bodies.end(), b.id) == p.bodies.end()) {
            continue;
        }
        const auto centre = point ? *point : kernel::massProperties(b.shape.shape, 0).centre;
        std::string error;
        kernel::NamedShape scaled = kernel::scaleBody(b.shape, centre, p.x, p.uniform ? p.x : p.y, p.uniform ? p.x : p.z, error);
        if (scaled.isNull()) {
            setError(f, tr("Cannot scale the body. %1").arg(QString::fromStdString(error)));
            return;
        }
        const bool uneven = !p.uniform && (p.x != p.y || p.x != p.z);
        if (uneven) { // no longer the shape a groove is made for
            std::erase_if(state.hooks, [&b](const BuiltHook& h) { return h.body == b.id; });
        }
        if (b.stock && uneven) {
            b.stock = {};
            b.shape = std::move(scaled);
            f.state = FeatureState::Warning;
            f.message = tr("A structural member scaled unevenly is no longer cut from its section, so it leaves the cut list.");
            continue;
        }
        gp_Trsf size;
        size.SetScale(centre, p.x);
        replaceMoved(b, size, std::move(scaled));
        moveHooks(state, b.id, size);
    }
}

void buildSplit(PartModel& m, Feature& f, int index, BuildState& state) {
    const auto& p = f.split;
    kernel::SplitTool tool;
    tool.key = namingKey(f.id);
    kernel::RefStatus status = kernel::RefStatus::Exact;
    if (!p.sketch.isNull()) {
        const auto* sk = usableSketch(m, f, index, p.sketch);
        if (!sk) {
            return;
        }
        tool.key += "/Sketch(" + namingKey(p.sketch) + ")";
        tool.plane = sk->plane;
        tool.edges = kernel::sketchEdges(sk->sketch, sk->plane);
        for (const auto& c : sk->sketch.curves()) {
            if (!c.construction) {
                tool.ids.push_back(c.id);
            }
        }
        if (tool.edges.empty() || tool.edges.size() != tool.ids.size()) {
            setError(f, tr("Choose a sketch with usable cutting curves."));
            return;
        }
    } else {
        QString why;
        const auto plane = resolvePlane(p.plane, state, &why, &status);
        if (!plane) {
            setError(f, why);
            return;
        }
        tool.plane = *plane;
        const auto source = p.plane.face ? p.plane.face->name
                            : p.plane.feature.isNull() ? std::to_string(p.plane.standard)
                                                       : namingKey(p.plane.feature);
        tool.key += "/Plane(" + source + ")";
    }
    std::string error;
    if (f.type == FeatureType::SplitFace) {
        const auto found = findFaces(shapesOf(state), p.faces);
        if (found.missing || found.byBody.empty()) {
            setError(f, tr("Pick the faces to split."));
            return;
        }
        kernel::PieceMarks marks = p.marks;
        for (const auto& [i, faces] : found.byBody) {
            auto& shape = state.bodies[static_cast<size_t>(i)].shape;
            shape = kernel::splitFaces(shape, faces, tool, marks, error);
            if (shape.isNull()) {
                setError(f, tr("Cannot split the faces. %1").arg(QString::fromStdString(error)));
                return;
            }
        }
        f.split.marks = std::move(marks);
        if (found.guessed) {
            status = kernel::RefStatus::Ambiguous;
        }
    } else {
        if (!checkTargets(f, state, p.bodies)) {
            return;
        }
        std::vector<BuiltBody> result;
        kernel::PieceMarks marks = p.marks;
        int highest = 0;
        for (const kernel::PieceMark& mark : marks) {
            highest = std::max(highest, mark.overall);
        }
        std::vector<int> made;
        for (auto& b : state.bodies) {
            if (std::find(p.bodies.begin(), p.bodies.end(), b.id) == p.bodies.end()) {
                result.push_back(std::move(b));
                continue;
            }
            if (!requireSolid(f, b)) {
                return;
            }
            auto cutter = tool;
            cutter.key += "/Body(" + namingKey(b.id) + ")";
            auto pieces = kernel::splitBody(b.shape, cutter, marks, error);
            if (!error.empty()) {
                setError(f, QString::fromStdString(error));
                return;
            }
            if (pieces.empty()) {
                result.push_back(std::move(b));
                continue;
            }
            const auto* old = m.body(b.id);
            const auto* source = m.feature(b.creator);
            const QString name = old ? old->name : !b.pieceName.isEmpty() ? b.pieceName
                                          : source ? source->name : tr("Body");
            std::vector<kernel::PieceMark*> own; // in the order of the pieces
            for (kernel::PieceMark& mark : marks) {
                if (mark.of == cutter.key) {
                    own.push_back(&mark);
                }
            }
            for (size_t i = 0; i < pieces.size(); ++i) {
                auto& piece = pieces[i];
                const int local = own[i]->number;
                if (own[i]->overall == 0) {
                    own[i]->overall = ++highest;
                }
                const int number = own[i]->overall;
                made.push_back(number);
                if (!p.keep.empty() && std::find(p.keep.begin(), p.keep.end(), number) == p.keep.end()) {
                    continue;
                }
                const auto id = QUuid::createUuidV5(f.id, b.id.toString() + QString::number(local));
                result.push_back({id, f.id, std::move(piece), tr("%1-%2").arg(name).arg(local), b.stock, number});
            }
        }
        if (made.empty()) {
            setError(f, tr("The cutter does not divide any selected body. Move it through the body."));
            return;
        }
        if (std::any_of(p.keep.begin(), p.keep.end(), [&made](int i) { return std::find(made.begin(), made.end(), i) == made.end(); })) {
            setError(f, tr("A chosen piece is missing. Choose the pieces to keep again."));
            return;
        }
        state.bodies = std::move(result);
        f.split.marks = std::move(marks);
    }
    if (status != kernel::RefStatus::Exact) {
        f.state = FeatureState::Warning;
        f.message = tr("A split face was matched by shape. Check the result.");
    }
}

void buildMove(Feature& f, BuildState& state) {
    const MoveParams& p = f.move;
    QString why;
    gp_Trsf turn;
    if (std::abs(p.angle) > 1e-12) {
        const std::optional<gp_Ax1> axis = resolveAxis(p.axis, state, &why);
        if (!axis) {
            setError(f, why);
            return;
        }
        turn.SetRotation(*axis, p.angle * std::numbers::pi / 180.0);
    }
    gp_Trsf shift;
    shift.SetTranslation(gp_Vec(p.dx, p.dy, p.dz));
    const gp_Trsf trsf = shift * turn; // turn first, then shift
    std::vector<size_t> targets;
    for (size_t i = 0; i < state.bodies.size(); ++i) {
        if (std::find(p.bodies.begin(), p.bodies.end(), state.bodies[i].id) != p.bodies.end()) {
            targets.push_back(i);
        }
    }
    if (targets.empty()) {
        setError(f, p.bodies.empty() ? tr("Choose the bodies to move.")
                                     : tr("The bodies to move are gone. Edit the feature and choose them again."));
        return;
    }
    const std::string key = namingKey(f.id);
    for (const size_t i : targets) {
        std::string error;
        const QUuid source = state.bodies[i].id;
        // The body's tapped holes go with it (copied with a copy).
        for (const size_t k : threadsIn(state.threads, state.bodies, i)) {
            const BuiltThread& t = state.threads[k];
            if (p.copy) {
                state.threads.push_back(movedThread(t, trsf, f.id));
            } else {
                state.threads[k] = movedThread(t, trsf, t.feature);
            }
        }
        if (p.copy) {
            kernel::NamedShape copy = kernel::transformed(
                state.bodies[i].shape, trsf, [&key](const std::string& name) { return key + "/Copy(" + name + ")"; },
                &error);
            if (copy.isNull()) {
                setError(f, tr("The copy failed: %1.").arg(QString::fromStdString(error)));
                return;
            }
            auto stock = copiedStock(state.bodies[i], trsf, copy.shape);
            state.bodies.push_back({QUuid::createUuidV5(f.id, source.toString()), f.id, std::move(copy), {}, std::move(stock)});
        } else {
            kernel::NamedShape moved = kernel::transformed(
                state.bodies[i].shape, trsf, [](const std::string& name) { return name; }, &error);
            if (moved.isNull()) {
                setError(f, tr("The move failed: %1.").arg(QString::fromStdString(error)));
                return;
            }
            replaceMoved(state.bodies[i], trsf, std::move(moved));
            moveHooks(state, source, trsf);
        }
    }
    if (p.bodies.size() != targets.size()) {
        f.state = FeatureState::Warning;
        f.message = tr("Some of the bodies to move are gone; the others were moved.");
    } else if (trsf.Form() == gp_Identity || (std::abs(p.angle) < 1e-12 && gp_Vec(p.dx, p.dy, p.dz).Magnitude() < 1e-12)) {
        f.state = FeatureState::Warning;
        f.message = p.copy ? tr("The copies sit on their originals: give a distance or an angle.")
                           : tr("Nothing moves: give a distance or an angle.");
    }
}

void buildAxis(Feature& f, BuildState& state) {
    QString why;
    const std::optional<gp_Ax1> axis = axisOf(f.axis, state, &why);
    if (!axis) {
        setError(f, why);
        return;
    }
    state.axes.push_back({f.id, *axis});
}

void buildPoint(Feature& f, BuildState& state) {
    QString why;
    const std::optional<gp_Pnt> point = pointOf(f.point, state, &why);
    if (!point) {
        setError(f, why);
        return;
    }
    state.points.push_back({f.id, *point});
}

void buildCsys(Feature& f, BuildState& state) {
    QString why;
    const std::optional<gp_Ax3> axes = csysOf(f.csys, state, &why);
    if (!axes) {
        setError(f, why);
        return;
    }
    state.csystems.push_back({f.id, *axes});
}

void buildConnection(Feature& f, BuildState& state) {
    QString why;
    std::optional<BuiltConnection> built = connectionOf(f.connection, state, &why);
    if (!built) {
        setError(f, why);
        return;
    }
    if (const QString twice = numberedTwice(*built); !twice.isEmpty()) {
        f.state = FeatureState::Warning;
        f.message = tr("More than one pin has the number %1.").arg(twice);
    }
    if (f.connection.onEnds) { // the model may be another version of a bought part by now
        if (auto missing = missingPins(*built, state); !missing.isEmpty()) {
            f.state = FeatureState::Warning;
            if (!f.message.isEmpty()) f.message += '\n';
            f.message += missing;
        }
    }
    built->id = f.id;
    state.connections.push_back(std::move(*built));
}

// Pattern: the features' solids (or the bodies) again at each instance.
// Three points of an edge: its ends and its middle.
std::array<gp_Pnt, 3> edgePoints(const TopoDS_Edge& edge) {
    const BRepAdaptor_Curve c(edge);
    const double a = c.FirstParameter(), b = c.LastParameter();
    return {c.Value(a), c.Value(0.5 * (a + b)), c.Value(b)};
}

bool copyEdgeFeature(const PartModel& m, const Feature& f, const Feature& seed, int seedIndex, const PatternMoves& moves,
                     BuildState& state, QString* why);
bool copyFeature(const PartModel& m, const Feature& f, const Feature& seed, const PatternMoves& moves, BuildState& state, int* missed, QString* why);

// Whether a solid and a moved copy of it fill the same space, such as a round hole turned about its own axis.
bool samePlace(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    Bnd_Box boxA, boxB;
    BRepBndLib::AddOptimal(a, boxA, false, false);
    BRepBndLib::AddOptimal(b, boxB, false, false);
    if (boxA.IsVoid() || boxB.IsVoid()) {
        return false;
    }
    const double tol = 1e-5 * std::max(1.0, std::sqrt(boxA.SquareExtent()));
    if (boxA.CornerMin().Distance(boxB.CornerMin()) > tol || boxA.CornerMax().Distance(boxB.CornerMax()) > tol) {
        return false;
    }
    for (TopExp_Explorer it(a, TopAbs_EDGE); it.More(); it.Next()) {
        const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
        if (BRep_Tool::Degenerated(edge)) {
            continue;
        }
        for (const gp_Pnt& p : edgePoints(edge)) {
            BRepExtrema_DistShapeShape distance(BRepBuilderAPI_MakeVertex(p).Vertex(), b);
            // On the outside of it: inside, the distance to the solid is nothing as well.
            BRepClass3d_SolidClassifier where(b, p, tol);
            if (!distance.IsDone() || distance.Value() > tol || where.State() != TopAbs_ON) {
                return false;
            }
        }
    }
    return true;
}

// A feature to copy and where to. Patterns and mirrors that are copied themselves are taken apart: what they
// copy is made anew at each place.
struct CopyJob {
    QUuid seed;
    PatternMoves moves;
};
constexpr std::int64_t kNested = 50'000; // copy k of a copied pattern, in copy n: k * this + n
constexpr int kDeepest = 3;              // copied patterns within each other: that fits in the numbers

// The jobs for copying `seeds` by `moves`, in the order of the history: a fillet's copies go on the copies of
// what it rounds. None, with `why`, if a feature is gone or not built.
std::optional<std::vector<CopyJob>> copyJobs(const PartModel& m, std::vector<QUuid> seeds, const PatternMoves& moves, int index, QString* why,
                                             int depth = 0) {
    std::vector<CopyJob> jobs;
    for (size_t i = 0; i < seeds.size(); ++i) { // grows: what a copied pattern copies is copied with it
        const QUuid id = seeds[i];
        const int at = m.featureIndex(id);
        const Feature* seed = m.feature(id);
        if (!seed || at < 0 || at >= index) {
            *why = tr("A feature this copies is gone. Edit the feature.");
            return std::nullopt;
        }
        if (seed->state == FeatureState::Error || seed->state == FeatureState::Suppressed || seed->state == FeatureState::RolledBack) {
            *why = tr("%1, which this copies, is not built.").arg(seed->name);
            return std::nullopt;
        }
        const bool pattern = seed->type == FeatureType::Pattern, mirror = seed->type == FeatureType::Mirror;
        if (!pattern && !mirror) {
            jobs.push_back({id, moves});
            continue;
        }
        const std::vector<QUuid>& inner = pattern ? seed->pattern.features : seed->mirror.features;
        if (inner.empty()) {
            *why = tr("%1 copies bodies, not features. Copy its bodies instead.").arg(seed->name);
            return std::nullopt;
        }
        if (depth >= kDeepest) {
            *why = tr("This would be a pattern of patterns five deep. Four is as deep as they go.");
            return std::nullopt;
        }
        const auto before = at > 0 ? m.features[static_cast<size_t>(at - 1)].after : nullptr;
        static const BuildState nothing;
        const BuildState& there = before ? *before : nothing;
        PatternMoves own;
        if (pattern) {
            PartModel& layout = const_cast<PartModel&>(m); // only reads it
            const auto laid = layoutPattern(seed->pattern, there, layout, why);
            if (!laid) {
                return std::nullopt;
            }
            own = *laid;
        } else {
            const std::optional<gp_Ax3> axes = resolvePlane(seed->mirror.plane, there, why);
            if (!axes) {
                return std::nullopt;
            }
            gp_Trsf reflect;
            reflect.SetMirror(gp_Ax2(axes->Location(), axes->Direction()));
            own.emplace_back(1, reflect);
        }
        const auto within = copyJobs(m, inner, own, at, why, depth + 1);
        if (!within) {
            return std::nullopt;
        }
        for (const CopyJob& job : *within) {
            CopyJob all{job.seed, {}};
            for (const auto& [n, move] : moves) {
                for (const auto& [k, first] : job.moves) {
                    if (n >= kNested || k >= std::numeric_limits<std::int64_t>::max() / kNested) {
                        *why = tr("%1 has too many copies to be copied.").arg(seed->name);
                        return std::nullopt;
                    }
                    all.moves.emplace_back(k * kNested + n, move * first);
                }
            }
            jobs.push_back(std::move(all));
        }
        for (const QUuid& original : inner) {
            if (std::find(seeds.begin(), seeds.end(), original) == seeds.end()) {
                seeds.push_back(original);
            }
        }
    }
    std::stable_sort(jobs.begin(), jobs.end(),
                     [&m](const CopyJob& a, const CopyJob& b) { return m.featureIndex(a.seed) < m.featureIndex(b.seed); });
    return jobs;
}

// What a feature did to one body, as solids.
struct BodyChange {
    QUuid body;
    kernel::NamedShape was, added, removed;
};

// Features that are no one solid joined or cut.
bool copiedByChange(FeatureType type) {
    switch (type) {
    case FeatureType::Openings:
    case FeatureType::Plastic:
    case FeatureType::Joint:
    case FeatureType::Dogbone:
    case FeatureType::Rib:
    case FeatureType::Dome:
    case FeatureType::Emboss: return true;
    default: return false;
    }
}

// Copies of a feature that is no one solid joined or cut, such as a boss with its hole and ribs or a joint
// that cuts two plates: what it added to its bodies and what it took from them, put at each place. A copy of
// one that worked on several bodies does so too, on those that lie there as the originals do.
bool copyChanges(const PartModel& m, const Feature& f, const Feature& seed, const PatternMoves& moves, BuildState& state, int* missed, QString* why) {
    const int at = m.featureIndex(seed.id);
    const auto before = at > 0 ? m.features[static_cast<size_t>(at - 1)].after : nullptr;
    const auto after = seed.after;
    if (!before || !after) {
        *why = tr("%1 could not be copied: it is not built.").arg(seed.name);
        return false;
    }
    std::vector<BodyChange> changes;
    for (const BuiltBody& b : after->bodies) {
        const auto old = std::find_if(before->bodies.begin(), before->bodies.end(), [&b](const BuiltBody& o) { return o.id == b.id; });
        if (old == before->bodies.end() || b.isSurface()) {
            continue;
        }
        if (old->shape.shape.IsSame(b.shape.shape)) {
            continue;
        }
        const auto difference = [](const kernel::NamedShape& a, const kernel::NamedShape& less) {
            kernel::NamedShape rest = kernel::cut(a, less);
            return !rest.isNull() && kernel::hasSolid(rest.shape) ? rest : kernel::NamedShape();
        };
        BodyChange change{b.id, old->shape, difference(b.shape, old->shape), difference(old->shape, b.shape)};
        const auto volume = [](const kernel::NamedShape& s) {
            GProp_GProps props;
            if (!s.isNull()) {
                BRepGProp::VolumeProperties(s.shape, props);
            }
            return props.Mass();
        };
        const double now = volume(b.shape), sum = volume(old->shape) + volume(change.added) - volume(change.removed);
        if (std::abs(now - sum) > 1e-6 * std::max(now, 1.0)) {
            *why = tr("%1 could not be copied: what it changed cannot be told apart from the body.").arg(seed.name);
            return false;
        }
        if (!change.added.isNull() || !change.removed.isNull()) {
            changes.push_back(std::move(change));
        }
    }
    if (changes.empty()) {
        *why = tr("%1 could not be copied: it changed no body.").arg(seed.name);
        return false;
    }
    const std::string key = namingKey(f.id);
    const auto moved = [&](const kernel::NamedShape& shape, std::int64_t n, const gp_Trsf& move, std::string* error) {
        return kernel::transformed(shape, move, [prefix = key + "/" + std::to_string(n) + "/"](const std::string& name) { return prefix + name; }, error);
    };
    std::string error;
    const auto failed = [&] {
        *why = tr("%1 could not be copied: %2").arg(seed.name, QString::fromStdString(error));
        return false;
    };
    if (changes.size() == 1) {
        const BodyChange& change = changes.front();
        std::vector<kernel::NamedShape> cuts;
        std::vector<std::pair<kernel::NamedShape, QUuid>> additions;
        for (const auto& [n, move] : moves) {
            bool hits = false;
            for (const bool add : {false, true}) {
                const kernel::NamedShape& part = add ? change.added : change.removed;
                if (part.isNull()) {
                    continue;
                }
                kernel::NamedShape copy = moved(part, n, move, &error);
                if (copy.isNull()) {
                    return failed();
                }
                hits = hits || add || std::any_of(state.bodies.begin(), state.bodies.end(), [&copy](const BuiltBody& b) {
                    return !b.isSurface() && kernel::touches(b.shape.shape, copy.shape);
                });
                if (add) {
                    additions.emplace_back(std::move(copy), QUuid::createUuidV5(f.id, seed.id.toString() + QString::number(n)));
                } else {
                    cuts.push_back(std::move(copy));
                }
            }
            *missed += hits ? 0 : 1;
        }
        if (!cuts.empty()) {
            const kernel::NamedShape cutter = kernel::crowded(cuts) ? kernel::fuseInPairs(cuts, &error) : compoundOf(cuts);
            bool touched = false;
            if (cutter.isNull()) {
                return failed();
            }
            if (!applyToolTo(state, cutter, true, true, QUuid(), f.id, &touched, why, true)) {
                return false;
            }
        }
        return additions.empty() || addCopies(state, additions, true, f.id, why);
    }
    for (const auto& [n, move] : moves) {
        for (const BodyChange& change : changes) {
            const kernel::NamedShape image = moved(change.was, n, move, &error);
            if (image.isNull()) {
                return failed();
            }
            // The body that lies here as the original lies there.
            BuiltBody* target = nullptr;
            double most = 1e-6;
            Bnd_Box here;
            BRepBndLib::Add(image.shape, here);
            for (BuiltBody& b : state.bodies) {
                Bnd_Box box;
                BRepBndLib::Add(b.shape.shape, box);
                if (b.isSurface() || here.IsOut(box)) {
                    continue;
                }
                const kernel::NamedShape both = kernel::common(image, b.shape);
                GProp_GProps props;
                if (!both.isNull()) {
                    BRepGProp::VolumeProperties(both.shape, props);
                }
                if (props.Mass() > most) {
                    most = props.Mass();
                    target = &b;
                }
            }
            if (!target) {
                ++*missed;
                continue;
            }
            for (const bool add : {false, true}) {
                const kernel::NamedShape& part = add ? change.added : change.removed;
                if (part.isNull()) {
                    continue;
                }
                const kernel::NamedShape copy = moved(part, n, move, &error);
                kernel::NamedShape result = copy.isNull() ? copy : add ? kernel::fuse(target->shape, copy, &error) : kernel::cut(target->shape, copy, &error);
                if (result.isNull() || !kernel::hasSolid(result.shape)) {
                    return failed();
                }
                target->shape = std::move(result);
                dropLostThreads(state, copy.shape);
            }
        }
    }
    return true;
}

// Mirror: a mirror image of each body, merged into its original when they touch.
// Mirror of features (and of the features that made picked faces): each one's solid again, mirrored,
// added or cut like the original.
void mirrorFeatures(const PartModel& m, Feature& f, int index, BuildState& state, const gp_Ax2& plane,
                    kernel::RefStatus status) {
    const MirrorParams& p = f.mirror;
    std::vector<QUuid> seeds = p.features;
    int missing = 0;
    if (!p.faces.empty()) {
        // A face stands for the feature its name starts with ("<feature key>/...").
        const std::vector<const kernel::NamedShape*> shapes = shapesOf(state);
        const FoundFaces found = findFaces(shapes, p.faces);
        missing = found.missing;
        for (const auto& [shape, faces] : found.byBody) {
            for (const TopoDS_Face& face : faces) {
                const std::vector<std::string> names = shapes[static_cast<size_t>(shape)]->namesOf(face);
                const std::string key = names.empty() ? std::string() : names.front().substr(0, names.front().find('/'));
                const auto maker = std::find_if(m.features.begin(), m.features.begin() + index,
                                                [&](const Feature& g) { return namingKey(g.id) == key; });
                if (maker == m.features.begin() + index) {
                    setError(f, tr("A picked face was not made by a feature that can be mirrored. Mirror its body "
                                   "instead."));
                    return;
                }
                if (std::find(seeds.begin(), seeds.end(), maker->id) == seeds.end()) {
                    seeds.push_back(maker->id);
                }
            }
        }
        if (seeds.empty()) {
            setError(f, tr("The picked faces are gone. Edit the feature and pick them again."));
            return;
        }
    }
    const std::string key = namingKey(f.id);
    int missed = 0;
    gp_Trsf reflect;
    reflect.SetMirror(plane);
    QString why;
    const auto jobs = copyJobs(m, seeds, {{1, reflect}}, index, &why);
    if (!jobs) {
        setError(f, why);
        return;
    }
    for (const CopyJob& job : *jobs) {
        const Feature* seed = m.feature(job.seed);
        if (job.moves.size() != 1 || job.moves.front().first != 1 || copiedByChange(seed->type)) {
            int misses = 0;
            if (!copyFeature(m, f, *seed, job.moves, state, &misses, &why)) {
                setError(f, why);
                return;
            }
            missed += misses;
            continue;
        }
        bool cut = false, merge = true;
        if (seed->type == FeatureType::Fillet || seed->type == FeatureType::Chamfer) {
            if (!copyEdgeFeature(m, f, *seed, m.featureIndex(job.seed), job.moves, state, &why)) {
                setError(f, why);
                return;
            }
            continue;
        }
        const kernel::NamedShape tool = featureTool(m, *seed, state, &cut, &merge, &why);
        if (tool.isNull()) {
            setError(f, tr("%1 could not be mirrored: %2").arg(seed->name, why));
            return;
        }
        std::string error;
        kernel::NamedShape image = kernel::mirrored(tool, plane, key, &error);
        if (image.isNull()) {
            setError(f, tr("The mirror failed: %1.").arg(QString::fromStdString(error)));
            return;
        }
        if (cut) {
            // A tapped hole's image is tapped too (as deep as the material there: measured before the cut).
            std::vector<BuiltThread> threads;
            for (const BuiltThread& t : threadsOf(state, seed->id)) {
                threads.push_back(copiedThread(state, t, reflect, f.id));
            }
            bool touched = false;
            if (!applyToolTo(state, image, true, merge, QUuid(), f.id, &touched, &why, true)) {
                setError(f, why);
                return;
            }
            missed += touched || samePlace(image.shape, tool.shape) ? 0 : 1;
            if (touched) {
                state.threads.insert(state.threads.end(), threads.begin(), threads.end());
            }
            continue;
        }
        std::vector<std::pair<kernel::NamedShape, QUuid>> copies;
        copies.emplace_back(std::move(image), QUuid::createUuidV5(f.id, seed->id.toString()));
        if (!addCopies(state, copies, merge, f.id, &why)) {
            setError(f, why);
            return;
        }
    }
    if (missed > 0) {
        f.state = FeatureState::Warning;
        f.message = tr("%n mirrored cut(s) miss the body and cut nothing.", nullptr, missed);
    } else if (missing > 0) {
        f.state = FeatureState::Warning;
        f.message = tr("%n of the picked faces are gone; the others were used. Edit the feature to pick again.",
                       nullptr, missing);
    } else if (status != kernel::RefStatus::Exact) {
        f.state = FeatureState::Warning;
        f.message = tr("The face this mirror uses changed upstream and was found by its shape. Check the result.");
    }
}

void buildMirror(const PartModel& m, Feature& f, int index, BuildState& state) {
    const MirrorParams& p = f.mirror;
    QString why;
    kernel::RefStatus status = kernel::RefStatus::Exact;
    const std::optional<gp_Ax3> axes = resolvePlane(p.plane, state, &why, &status);
    if (!axes) {
        setError(f, why);
        return;
    }
    const gp_Ax2 plane(axes->Location(), axes->Direction());
    if (!p.features.empty() || !p.faces.empty()) {
        mirrorFeatures(m, f, index, state, plane, status);
        return;
    }
    std::vector<size_t> targets;
    for (size_t i = 0; i < state.bodies.size(); ++i) {
        if (p.bodies.empty() || std::find(p.bodies.begin(), p.bodies.end(), state.bodies[i].id) != p.bodies.end()) {
            targets.push_back(i);
        }
    }
    if (targets.empty()) {
        setError(f, p.bodies.empty() ? tr("There is no body to mirror yet.")
                                     : tr("The bodies to mirror are gone. Edit the feature and pick them again."));
        return;
    }
    const auto solids = [](const TopoDS_Shape& s) {
        int n = 0;
        for (TopExp_Explorer it(s, TopAbs_SOLID); it.More(); it.Next()) {
            ++n;
        }
        return n;
    };
    int apart = 0;
    gp_Trsf reflect;
    reflect.SetMirror(plane);
    std::vector<BuiltThread> images; // the tapped holes of the mirrored bodies, mirrored too
    for (const size_t i : targets) {
        for (const size_t k : threadsIn(state.threads, state.bodies, i)) {
            images.push_back(movedThread(state.threads[k], reflect, f.id));
        }
    }
    state.threads.insert(state.threads.end(), images.begin(), images.end());
    for (const size_t i : targets) {
        const QUuid source = state.bodies[i].id;
        std::string error;
        kernel::NamedShape copy = kernel::mirrored(state.bodies[i].shape, plane, namingKey(f.id), &error);
        if (copy.isNull()) {
            setError(f, tr("The mirror failed: %1.").arg(QString::fromStdString(error)));
            return;
        }
        if (p.merge && !state.bodies[i].isSurface() && kernel::touches(state.bodies[i].shape.shape, copy.shape)) {
            kernel::NamedShape merged = kernel::fuse(state.bodies[i].shape, copy, &error);
            if (merged.isNull()) {
                setError(f, tr("The mirror failed: %1.").arg(QString::fromStdString(error)));
                return;
            }
            if (solids(merged.shape) == 1) {
                state.bodies[i].shape = std::move(merged);
                continue;
            }
        }
        apart += p.merge && !state.bodies[i].isSurface() ? 1 : 0;
        // The copy's id is the same on every rebuild, so its name and colour stay.
        auto stock = copiedStock(state.bodies[i], reflect, copy.shape);
        state.bodies.push_back({QUuid::createUuidV5(f.id, source.toString()), f.id, std::move(copy), {}, std::move(stock)});
    }
    if (apart > 0) {
        f.state = FeatureState::Warning;
        f.message = tr("%n mirror image(s) do not touch their body, so they are bodies of their own.", nullptr, apart);
    } else if (status != kernel::RefStatus::Exact) {
        f.state = FeatureState::Warning;
        f.message = tr("The face this mirror uses changed upstream and was found by its shape. Check the result.");
    }
}

// Hole: the hole solids cut from the bodies they meet.
void buildHole(PartModel& m, Feature& f, int index, BuildState& state) {
    const HoleParams& p = f.hole;
    const SketchFeature* sk = usableSketch(m, f, index, p.sketch);
    if (!sk) {
        return;
    }
    QString why;
    int missing = 0;
    std::vector<gp_Ax1> axes;
    std::vector<double> lengths;
    const std::vector<kernel::NamedShape> tools =
        holeTools(*sk, p, state, namingKey(f.id), &missing, &why, &axes, &lengths);
    if (tools.empty()) {
        setError(f, missing > 0 && why.isEmpty() ? tr("No hole meets a body.") : why);
        return;
    }
    int missed = missing;
    std::vector<kernel::NamedShape> hits;
    std::vector<BuiltThread> threads;
    for (size_t i = 0; i < tools.size(); ++i) {
        const kernel::NamedShape& tool = tools[i];
        const bool hit = std::any_of(state.bodies.begin(), state.bodies.end(),
                                     [&](const BuiltBody& b) { return !b.isSurface() && kernel::touches(b.shape.shape, tool.shape); });
        if (hit) {
            hits.push_back(tool);
            if (p.type == HoleType::Tapped) {
                const double bore = p.throughAll ? materialDepth(state, axes[i], lengths[i]) : lengths[i];
                const double depth = p.threadThrough ? std::numeric_limits<double>::infinity() : p.threadDepth;
                threads.push_back({f.id, axes[i], p.threadDiameter, std::min(depth, bore), p.throughAll, depth});
            }
        } else {
            ++missed;
        }
    }
    if (hits.empty()) {
        setError(f, tr("No hole meets a body."));
        return;
    }
    // A hole that only grazes a face (drilled out of the material) cuts nothing.
    const auto solids = [&state] {
        TopoDS_Compound all;
        BRep_Builder().MakeCompound(all);
        for (const BuiltBody& b : state.bodies) {
            if (!b.isSurface() && !b.shape.isNull()) {
                BRep_Builder().Add(all, b.shape.shape);
            }
        }
        return all;
    };
    const TopoDS_Compound before = solids();
    bool touched = false;
    if (!applyToolTo(state, compoundOf(hits), true, true, {}, f.id, &touched, &why)) {
        setError(f, why);
        return;
    }
    double scale = 0.0;
    if (const double removed = kernel::removedVolume(before, solids(), &scale); removed < 1e-9 * std::max(1.0, scale)) {
        setError(f, p.reverse ? tr("The holes cut nothing: they go out of the material. Untick Reverse direction.")
                              : tr("The holes cut nothing. Check the direction."));
        return;
    }
    state.threads.insert(state.threads.end(), threads.begin(), threads.end());
    if (missed > 0) {
        f.state = FeatureState::Warning;
        f.message = missed == 1 ? tr("A hole misses the body and cuts nothing.")
                                : tr("%1 holes miss the body and cut nothing.").arg(missed);
    } else if (const int left = undrilledCircles(sk->sketch); left > 0) {
        f.state = FeatureState::Warning;
        f.message = left == 1 ? tr("The sketch has points, so its circle is not drilled. Put a point in its middle, or make it construction.")
                              : tr("The sketch has points, so its %1 circles are not drilled. Put points in their middles, or make them "
                                   "construction.").arg(left);
    }
}

// The edges of the bodies by where they are.
class EdgesByPlace {
public:
    EdgesByPlace(const BuildState& state, double tol) : m_tol(tol) {
        for (size_t i = 0; i < state.bodies.size(); ++i) {
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
            TopExp::MapShapes(state.bodies[i].shape.shape, TopAbs_EDGE, edges);
            for (int k = 1; k <= edges.Extent(); ++k) {
                const TopoDS_Edge& edge = TopoDS::Edge(edges(k));
                if (!BRep_Tool::Degenerated(edge)) {
                    m_edges.push_back({static_cast<int>(i), edge, edgePoints(edge)});
                }
            }
        }
    }
    // The one where `points` (an edge's, moved) are: its body index and the edge.
    std::optional<std::pair<int, TopoDS_Edge>> at(const std::array<gp_Pnt, 3>& points) const {
        for (const Entry& e : m_edges) {
            const std::array<gp_Pnt, 3>& here = e.points;
            const bool same = here[1].Distance(points[1]) < m_tol &&
                              ((here[0].Distance(points[0]) < m_tol && here[2].Distance(points[2]) < m_tol) ||
                               (here[0].Distance(points[2]) < m_tol && here[2].Distance(points[0]) < m_tol));
            if (same) {
                return std::make_pair(e.body, e.edge);
            }
        }
        return std::nullopt;
    }

private:
    struct Entry {
        int body;
        TopoDS_Edge edge;
        std::array<gp_Pnt, 3> points;
    };
    std::vector<Entry> m_edges;
    double m_tol;
};

// The normal of `face` where `edge` is (at the edge's middle), pointing out of the material.
std::optional<gp_Dir> normalBeside(const TopoDS_Face& face, const TopoDS_Edge& edge) {
    double first = 0.0, last = 0.0;
    const Handle(Geom2d_Curve) curve = BRep_Tool::CurveOnSurface(edge, face, first, last);
    if (curve.IsNull()) {
        return std::nullopt;
    }
    const gp_Pnt2d uv = curve->Value(0.5 * (first + last));
    BRepAdaptor_Surface surface(face);
    gp_Pnt p;
    gp_Vec du, dv;
    surface.D1(uv.X(), uv.Y(), p, du, dv);
    gp_Vec n = du.Crossed(dv);
    if (n.Magnitude() < 1e-12) {
        return std::nullopt;
    }
    if (face.Orientation() == TopAbs_REVERSED) {
        n.Reverse();
    }
    return gp_Dir(n);
}

// All the copies of a fillet or chamfer in one go: one after another, each works on a body with more
// faces than the last, and a hundred take minutes. False, and nothing done, when some of them meet or it
// does not work out; one by one then says which.
template <class EdgesOfCopy>
bool copyEdgesAtOnce(const Feature& seed, const PatternMoves& moves, BuildState& state, const std::string& key,
                     const std::string& seedKey, const EdgesOfCopy& edgesOfCopy, double tol) {
    const EdgesByPlace places(state, tol);
    std::map<int, std::vector<kernel::ChamferEdge>> all;
    std::map<std::string, std::string> copyOf; // the name of an edge, to that of what copies it
    NCollection_DataMap<TopoDS_Shape, int, TopTools_ShapeMapHasher> corners;
    for (const auto& [n, move] : moves) {
        std::map<int, std::vector<kernel::ChamferEdge>> here;
        if (!edgesOfCopy(n, move, places, here)) {
            return false;
        }
        for (const auto& [index, edges] : here) {
            const BuiltBody& body = state.bodies[static_cast<size_t>(index)];
            if (body.isSurface()) {
                return false;
            }
            for (const kernel::ChamferEdge& e : edges) {
                for (TopExp_Explorer v(e.edge, TopAbs_VERTEX); v.More(); v.Next()) {
                    if (corners.IsBound(v.Current()) && corners.Find(v.Current()) != n) {
                        return false;
                    }
                    corners.Bind(v.Current(), n);
                }
                const std::string name = kernel::edgeName(body.shape, e.edge);
                const std::string copy = key + "/" + std::to_string(n) + "/" + seedKey;
                if (name.empty() || copyOf.emplace(name, copy).first->second != copy) {
                    return false;
                }
                all[index].push_back(e);
            }
        }
    }
    const std::string stand = key + "/*"; // for the copy each new face belongs to
    std::map<int, kernel::NamedShape> results;
    for (const auto& [index, edges] : all) {
        std::string error;
        kernel::NamedShape result = edgeFeatureOn(seed, state.bodies[static_cast<size_t>(index)].shape, edges, stand, &error);
        if (result.isNull()) {
            return false;
        }
        for (auto& [face, name] : result.faces) {
            if (name.compare(0, stand.size(), stand) != 0) {
                continue;
            }
            const size_t open = name.find('('), close = name.rfind(')');
            const auto copy = open == std::string::npos || close <= open ? copyOf.end()
                                                                         : copyOf.find(name.substr(open + 1, close - open - 1));
            if (copy == copyOf.end()) {
                return false; // a corner between edges, or an edge that came with one
            }
            name = copy->second + name.substr(stand.size());
        }
        results.emplace(index, std::move(result));
    }
    for (auto& [index, result] : results) {
        state.bodies[static_cast<size_t>(index)].shape = std::move(result);
    }
    return true;
}

// A fillet or chamfer copied as a pattern copies it: on the edges where the pattern moves the edges it
// worked on, which the copies of the features it rounds made. Instance n's faces are named as the
// copies of other features are. False with `why` when a copy's edges are not all there.
bool copyEdgeFeature(const PartModel& m, const Feature& f, const Feature& seed, int seedIndex, const PatternMoves& moves,
                     BuildState& state, QString* why) {
    const auto before = seedIndex > 0 ? m.features[static_cast<size_t>(seedIndex - 1)].after : nullptr;
    if (!before) {
        *why = tr("%1 could not be copied: what it rounds is not built.").arg(seed.name);
        return false;
    }
    const EdgeFeatureEdges found = edgeFeatureEdges(seed, *before);
    if (found.byBody.empty()) {
        *why = tr("%1 could not be copied: %2").arg(seed.name, found.error);
        return false;
    }
    Bnd_Box box;
    for (const BuiltBody& b : state.bodies) {
        BRepBndLib::Add(b.shape.shape, box);
    }
    const double tol = box.IsVoid() ? 1e-4 : std::max(1e-4, 1e-6 * std::sqrt(box.SquareExtent()));
    const std::string key = namingKey(f.id), seedKey = namingKey(seed.id);
    using ByBody = std::map<int, std::vector<kernel::ChamferEdge>>;
    // The edges of one copy, in the bodies as they are now; false when some are missing.
    const auto edgesOfCopy = [&](std::int64_t n, const gp_Trsf& move, const EdgesByPlace& places, ByBody& here) {
        int lost = 0;
        for (const auto& [shape, edges] : found.byBody) {
            for (const kernel::ChamferEdge& e : edges) {
                std::array<gp_Pnt, 3> points = edgePoints(e.edge);
                for (gp_Pnt& p : points) {
                    p.Transform(move);
                }
                const auto at = places.at(points);
                if (!at) {
                    ++lost;
                    continue;
                }
                kernel::ChamferEdge copy{at->second, {}};
                if (!e.face.IsNull()) {
                    // The face beside the edge that faces the way the original one, moved, does.
                    const std::optional<gp_Dir> wanted = normalBeside(e.face, e.edge);
                    double best = -2.0;
                    for (const TopoDS_Face& side : kernel::adjacentFaces(state.bodies[static_cast<size_t>(at->first)].shape.shape, at->second)) {
                        const std::optional<gp_Dir> normal = normalBeside(side, at->second);
                        if (wanted && normal && normal->Dot(wanted->Transformed(move)) > best) {
                            best = normal->Dot(wanted->Transformed(move));
                            copy.face = side;
                        }
                    }
                }
                here[at->first].push_back(copy);
            }
        }
        if (lost > 0) {
            *why = tr("The copy %1 of %2 is missing %n of its edges: the copies of what it rounds changed them.", nullptr, lost)
                       .arg(n)
                       .arg(seed.name);
        }
        return lost == 0;
    };
    if (moves.size() > 1 && copyEdgesAtOnce(seed, moves, state, key, seedKey, edgesOfCopy, tol)) {
        return true;
    }
    for (const auto& [n, move] : moves) {
        ByBody here;
        if (!edgesOfCopy(n, move, EdgesByPlace(state, tol), here)) {
            return false;
        }
        for (auto& [index, edges] : here) {
            BuiltBody& body = state.bodies[static_cast<size_t>(index)];
            if (body.isSurface()) {
                *why = tr("%1 could not be copied: it would go on a surface body.").arg(seed.name);
                return false;
            }
            std::string error;
            kernel::NamedShape result =
                edgeFeatureOn(seed, body.shape, edges, key + "/" + std::to_string(n) + "/" + seedKey, &error);
            if (result.isNull()) {
                *why = tr("The copy %1 of %2 failed: %3.").arg(n).arg(seed.name, QString::fromStdString(error));
                return false;
            }
            body.shape = std::move(result);
        }
    }
    return true;
}

// Copies one feature to `moves` for the pattern or mirror `f`. False, with `why`, if that fails; `missed` counts
// the copies of cuts that cut nothing.
bool copyFeature(const PartModel& m, const Feature& f, const Feature& seed, const PatternMoves& moves, BuildState& state, int* missed, QString* why) {
    const std::string key = namingKey(f.id);
    // Instance n's faces: "<pattern>/<n>/<name in the original>".
    const auto instanceName = [&key](std::int64_t n) {
        return [prefix = key + "/" + std::to_string(n) + "/"](const std::string& name) { return prefix + name; };
    };
    if (copiedByChange(seed.type)) {
        return copyChanges(m, f, seed, moves, state, missed, why);
    }
    if (seed.type == FeatureType::Fillet || seed.type == FeatureType::Chamfer) {
        if (!copyEdgeFeature(m, f, seed, m.featureIndex(seed.id), moves, state, why)) {
            return false;
        }
        return true;
    }
    bool cut = false, merge = true;
    const kernel::NamedShape tool = featureTool(m, seed, state, &cut, &merge, why);
    if (tool.isNull()) {
        *why = tr("%1 could not be copied: %2").arg(seed.name, *why);
        return false;
    }
    if (cut) {
        // All the copies cut in one go: one boolean on the body instead of one per copy,
        // each on a body with more faces than the last (that went quadratic).
        std::vector<kernel::NamedShape> copies;
        for (const auto& [n, move] : moves) {
            std::string error;
            copies.push_back(kernel::transformed(tool, move, instanceName(n), &error));
            if (copies.back().isNull()) {
                *why = tr("The pattern failed: %1.").arg(QString::fromStdString(error));
                return false;
            }
        }
        // The copies of a tapped hole are tapped too (as deep as the material where each one
        // is: measured before the cut).
        std::map<std::int64_t, std::vector<BuiltThread>> threads;
        for (const BuiltThread& t : threadsOf(state, seed.id)) {
            for (const auto& [n, move] : moves) {
                threads[n].push_back(copiedThread(state, t, move, f.id));
            }
        }
        // Copies crowded together are joined first, in pairs (as in addCopies).
        std::string error;
        const kernel::NamedShape cutter =
            kernel::crowded(copies) ? kernel::fuseInPairs(copies, &error) : compoundOf(copies);
        if (cutter.isNull()) {
            *why = tr("The pattern failed: %1.").arg(QString::fromStdString(error));
            return false;
        }
        bool touched = false;
        if (!applyToolTo(state, cutter, true, merge, QUuid(), f.id, &touched, why,
                         seed.type == FeatureType::Primitive)) {
            return false;
        }
        // A copy that cut something left faces of its own in a body:
        // "<pattern>/<n>/<seed>/...", this seed's (another seed's copy n may have cut).
        const std::string prefix = key + "/";
        const std::string seedKey = namingKey(seed.id) + "/";
        std::set<std::int64_t> cutting;
        for (const BuiltBody& b : state.bodies) {
            for (const auto& [face, name] : b.shape.faces) {
                if (name.compare(0, prefix.size(), prefix) != 0) {
                    continue;
                }
                const char* number = name.c_str() + prefix.size();
                char* end = nullptr;
                const long long n = std::strtoll(number, &end, 10);
                if (end != number && *end == '/' && std::string_view(end + 1).starts_with(seedKey)) {
                    cutting.insert(n);
                }
            }
        }
        for (const auto& [n, move] : moves) {
            // A copy that lands on the original, or on another copy, has nothing left to cut.
            const auto copy = std::find_if(copies.begin(), copies.end(),
                                           [&, k = size_t{0}](const kernel::NamedShape&) mutable { return moves[k++].first == n; });
            const bool there = !cutting.count(n) && copy != copies.end() &&
                               (samePlace(copy->shape, tool.shape) ||
                                std::any_of(copies.begin(), copy, [&](const kernel::NamedShape& c) { return samePlace(copy->shape, c.shape); }));
            *missed += cutting.count(n) || there ? 0 : 1;
            if (cutting.count(n) && threads.count(n)) {
                state.threads.insert(state.threads.end(), threads[n].begin(), threads[n].end());
            }
        }
        return true;
    }
    std::vector<std::pair<kernel::NamedShape, QUuid>> copies;
    for (const auto& [n, move] : moves) {
        std::string error;
        kernel::NamedShape copy = kernel::transformed(tool, move, instanceName(n), &error);
        if (copy.isNull()) {
            *why = tr("The pattern failed: %1.").arg(QString::fromStdString(error));
            return false;
        }
        copies.emplace_back(std::move(copy), QUuid::createUuidV5(f.id, seed.id.toString() + QString::number(n)));
    }
    if (!addCopies(state, copies, merge, f.id, why)) {
        return false;
    }
    return true;
}

// How many of these moves go where another one does, or nowhere.
int sameMoves(const PatternMoves& moves) {
    std::vector<gp_XYZ> places{gp_XYZ()};
    for (const auto& [n, move] : moves) {
        places.push_back(move.TranslationPart());
    }
    int same = 0;
    for (size_t i = 1; i < places.size(); ++i) {
        same += std::any_of(places.begin(), places.begin() + static_cast<std::ptrdiff_t>(i),
                            [&](const gp_XYZ& p) { return (p - places[i]).SquareModulus() < 1e-12; }) ? 1 : 0;
    }
    return same;
}

void buildPattern(PartModel& m, Feature& f, int index, BuildState& state) {
    const PatternParams& p = f.pattern;
    QString why;
    if (!p.sketch.isNull() && !usableSketch(m, f, index, p.sketch)) {
        return;
    }
    bool repaired = false;
    const auto moves = layoutPattern(p, state, m, &why, &repaired);
    if (!moves) {
        setError(f, why);
        return;
    }
    const std::string key = namingKey(f.id);
    // Instance n's faces: "<pattern>/<n>/<name in the original>".
    const auto instanceName = [&key](std::int64_t n) {
        return [prefix = key + "/" + std::to_string(n) + "/"](const std::string& name) { return prefix + name; };
    };
    int missed = 0;
    if (!p.features.empty()) {
        const auto jobs = copyJobs(m, p.features, *moves, index, &why);
        if (!jobs) {
            setError(f, why);
            return;
        }
        for (const CopyJob& job : *jobs) {
            if (!copyFeature(m, f, *m.feature(job.seed), job.moves, state, &missed, &why)) {
                setError(f, why);
                return;
            }
        }
    } else {
        std::vector<BuiltBody> sources;
        for (const BuiltBody& b : state.bodies) {
            if (p.bodies.empty() || std::find(p.bodies.begin(), p.bodies.end(), b.id) != p.bodies.end()) {
                sources.push_back(b);
            }
        }
        if (sources.empty()) {
            setError(f, p.bodies.empty() ? tr("There is no body to pattern yet.")
                                         : tr("The bodies to pattern are gone. Edit the pattern and pick them again."));
            return;
        }
        for (size_t j = 0; j < sources.size(); ++j) {
            const BuiltBody& source = sources[j];
            std::vector<BuiltThread> threads;
            for (const size_t k : threadsIn(state.threads, sources, j)) {
                threads.push_back(state.threads[k]);
            }
            for (const auto& instance : *moves) {
                for (const BuiltThread& t : threads) {
                    state.threads.push_back(movedThread(t, instance.second, f.id));
                }
            }
            std::vector<std::pair<kernel::NamedShape, QUuid>> copies;
            std::vector<std::pair<QUuid, std::shared_ptr<const kernel::Stock>>> stocks; // copies of a member are members too
            for (const auto& [n, move] : *moves) {
                std::string error;
                kernel::NamedShape copy = kernel::transformed(source.shape, move, instanceName(n), &error);
                if (copy.isNull()) {
                    setError(f, tr("The pattern failed: %1.").arg(QString::fromStdString(error)));
                    return;
                }
                if (source.stock) {
                    stocks.emplace_back(QUuid::createUuidV5(f.id, source.id.toString() + QString::number(n)), copiedStock(source, move, copy.shape));
                }
                copies.emplace_back(std::move(copy), QUuid::createUuidV5(f.id, source.id.toString() + QString::number(n)));
            }
            if (!addCopies(state, copies, p.merge && !source.isSurface(), f.id, &why)) {
                setError(f, why);
                return;
            }
            for (auto& [id, stock] : stocks) {
                for (BuiltBody& b : state.bodies) {
                    if (b.id == id) {
                        b.stock = std::move(stock);
                        break;
                    }
                }
            }
        }
    }
    if (repaired) {
        f.state = FeatureState::Warning;
        f.message = tr("A path edge or fill face was matched by shape. Check the pattern.");
    } else if (missed > 0) {
        f.state = FeatureState::Warning;
        f.message = missed == 1 ? tr("A copy misses the body and cuts nothing.")
                                : tr("%1 copies miss the body and cut nothing.").arg(missed);
    } else if (const int twice = p.type == PatternType::Linear && p.useDirection2 ? sameMoves(*moves) : 0; twice > 0) {
        f.state = FeatureState::Warning;
        f.message = tr("%1 of the copies are where others are, or the original: the two directions are along one line.").arg(twice);
    }
}

// The colours a file gave an imported body. Its faces are named by their place in the imported shape
// (kernel::namedImport).
void takeColors(Body& body, const ImportParams& import, const std::string& key) {
    const auto qcolor = [](const kernel::Rgb& c) { return QColor::fromRgbF(float(c[0]), float(c[1]), float(c[2])); };
    if (import.colors.all) {
        body.color = qcolor(*import.colors.all);
    }
    if (import.colors.faces.empty()) {
        return;
    }
    const kernel::NamedShape named = kernel::namedImport(import.shape, key);
    NCollection_DataMap<TopoDS_Shape, std::string, TopTools_ShapeMapHasher> names;
    for (const auto& [face, name] : named.faces) {
        names.Bind(face, name);
    }
    for (const auto& [face, color] : import.colors.faces) {
        if (const std::string* name = names.Seek(face)) {
            // By name alone: these names do not change, and a file can colour thousands of faces.
            body.faceColors.emplace_back(kernel::FaceRef{*name, {}}, qcolor(color));
        }
    }
}

// Bodies for display from the final state, keeping what the user set on them.
void publishBodies(PartModel& m, const BuildState& state, const PartModel* previous) {
    std::vector<Body> out;
    out.reserve(state.bodies.size());
    for (const BuiltBody& b : state.bodies) {
        Body body;
        body.id = b.id;
        body.feature = b.creator;
        body.named = b.shape;
        body.stock = b.stock;
        body.shape = b.shape.shape;
        const Feature* creator = m.feature(b.creator);
        const Body* old = m.body(b.id);
        if (!old) {
            const auto away = std::find_if(m.awayBodies.begin(), m.awayBodies.end(), [&b](const Body& a) { return a.id == b.id; });
            old = away != m.awayBodies.end() ? &*away : nullptr;
        }
        if (old) {
            body.name = old->name;
            body.visible = old->visible;
            body.color = old->color;
            body.faceColors = old->faceColors;
        } else if (!b.pieceName.isEmpty()) {
            body.name = b.pieceName;
            body.color = b.color;
            body.faceColors = b.faceColors;
        } else if (creator) {
            body.color = b.color;
            body.faceColors = b.faceColors;
            body.name = creator->type == FeatureType::Import && !creator->import.bodyName.isEmpty()
                            ? creator->import.bodyName
                            : creator->name;
            if (creator->type == FeatureType::Import) {
                takeColors(body, creator->import, namingKey(creator->id));
            }
        }
        if (creator && creator->routed && creator->routed->finishes.contains(b.id)) {
            const auto finish = creator->routed->finishes.value(b.id);
            const auto* prior = previous ? previous->feature(b.creator) : nullptr;
            if (!old || (prior && prior->routed && body.color == prior->routed->finishes.value(b.id).colour)) {
                body.color = finish.colour;
            }
            // Refresh only the stripes the sweep owns. Keep colours set on the other faces.
            std::erase_if(body.faceColors, [](const auto& face) { return face.first.name.ends_with("/Stripe"); });
            body.faceColors.insert(body.faceColors.end(), finish.stripes.begin(), finish.stripes.end());
        }
        if (creator && creator->type == FeatureType::Import) {
            body.sourceFile = creator->import.sourceFile;
        }
        out.push_back(std::move(body));
    }
    // A body that is not there at this point of the history comes back as the user left it, for as
    // long as the feature that makes it exists.
    std::vector<Body> away;
    const auto keep = [&](std::vector<Body>& bodies) {
        for (Body& b : bodies) {
            const auto isIt = [&b](const Body& other) { return other.id == b.id; };
            if (!b.feature.isNull() && m.feature(b.feature) && std::none_of(out.begin(), out.end(), isIt) &&
                std::none_of(away.begin(), away.end(), isIt)) {
                b.shape.Nullify();
                b.named = {};
                away.push_back(std::move(b));
            }
        }
    };
    keep(m.bodies);
    keep(m.awayBodies);
    m.awayBodies = std::move(away);
    m.bodies = std::move(out);
}

} // namespace

std::string namingKey(const QUuid& id) { return id.toString(QUuid::WithoutBraces).left(8).toStdString(); }

bool canBeCopied(const Feature& f) {
    switch (f.type) {
    case FeatureType::Primitive:
    case FeatureType::Extrude:
    case FeatureType::Revolve:
    case FeatureType::Hole:
    case FeatureType::Sweep:
    case FeatureType::Loft:
    case FeatureType::Fillet:
    case FeatureType::Chamfer: return true;
    case FeatureType::Pattern: return !f.pattern.features.empty();
    case FeatureType::Mirror: return !f.mirror.features.empty();
    default: return copiedByChange(f.type);
    }
}

kernel::NamedShape featureTool(const PartModel& m, const Feature& f, const BuildState& state, bool* cut, bool* merge,
                               QString* why) {
    const std::string key = namingKey(f.id);
    const auto sketchOf = [&m](const QUuid& id) { return m.sketch(id); };
    *cut = false;
    *merge = true;
    switch (f.type) {
    case FeatureType::Primitive: {
        *cut = f.primitive.cut;
        *merge = f.primitive.merge;
        // A boss may cover its support face and a pipe may consume its path edges.
        // Resolve a copy against the bodies just before the original was built.
        const int index = m.featureIndex(f.id);
        const auto before = index > 0 ? m.features[static_cast<size_t>(index - 1)].after : nullptr;
        return primitiveTool(m, f.primitive, before ? *before : state, key, why);
    }
    case FeatureType::Extrude:
        if (const SketchFeature* sk = sketchOf(f.extrude.sketch)) {
            *cut = f.extrude.cut;
            *merge = f.extrude.merge;
            return extrudeTool(*sk, f.extrude, state, key, why);
        }
        break;
    case FeatureType::Revolve:
        if (const SketchFeature* sk = sketchOf(f.revolve.sketch)) {
            *cut = f.revolve.cut;
            *merge = f.revolve.merge;
            return revolveTool(*sk, f.revolve, &state, key, why);
        }
        break;
    case FeatureType::Hole:
        if (const SketchFeature* sk = sketchOf(f.hole.sketch)) {
            *cut = true;
            const std::vector<kernel::NamedShape> holes = holeTools(*sk, f.hole, state, key, nullptr, why);
            return holes.empty() ? kernel::NamedShape{} : compoundOf(holes);
        }
        break;
    case FeatureType::Sweep: {
        const SketchFeature* profile = sketchOf(f.sweep.profile);
        if (profile && isCurve(m, f.sweep.path)) {
            *cut = f.sweep.cut;
            *merge = f.sweep.merge;
            const TopoDS_Wire wire = curveWire(state, f.sweep.path);
            if (wire.IsNull()) {
                if (why) {
                    *why = tr("Its path curve is unavailable.");
                }
                return {};
            }
            return sweepTool(*profile, wire, f.sweep.keepNormal, key, why);
        }
        const SketchFeature* path = sketchOf(f.sweep.path);
        if (profile && path) {
            *cut = f.sweep.cut;
            *merge = f.sweep.merge;
            return sweepTool(*profile, *path, f.sweep.keepNormal, key, why);
        }
        break;
    }
    case FeatureType::Loft: {
        std::vector<const SketchFeature*> profiles;
        for (const QUuid& id : f.loft.profiles) {
            if (const SketchFeature* sk = sketchOf(id)) {
                profiles.push_back(sk);
            }
        }
        *cut = f.loft.cut;
        *merge = f.loft.merge;
        const std::vector<TopoDS_Wire> rails = railWires(m, f.loft.rails, state, why);
        if (rails.size() != f.loft.rails.size()) {
            return {};
        }
        return loftTool(profiles, f.loft.ruled, key, why, rails);
    }
    default:
        if (why) {
            *why = tr("%1 cannot be copied. Choose features that add or cut a shape, fillets and chamfers, or patterns and mirrors of them.").arg(f.name);
        }
        return {};
    }
    if (why) {
        *why = tr("The sketch of %1 is gone.").arg(f.name);
    }
    return {};
}

std::optional<gp_Ax1> resolveAxis(const AxisRef& ref, const BuildState& state, QString* why) {
    const auto fail = [why](const QString& text) {
        if (why) {
            *why = text;
        }
        return std::nullopt;
    };
    if (!ref.feature.isNull()) {
        for (const BuiltAxis& a : state.axes) {
            if (a.id == ref.feature) {
                return a.axis;
            }
        }
        return fail(tr("The reference axis is gone or comes later in the history."));
    }
    if (ref.edge) {
        const kernel::ResolvedEdge r = kernel::resolveEdge(shapesOf(state), *ref.edge);
        if (r.status == kernel::RefStatus::Missing) {
            return fail(tr("The edge giving the direction is gone. Edit the feature and pick it again."));
        }
        BRepAdaptor_Curve curve(r.edge);
        if (curve.GetType() == GeomAbs_Line) {
            return gp_Ax1(curve.Value(curve.FirstParameter()), curve.Line().Direction());
        }
        if (curve.GetType() == GeomAbs_Circle) {
            return curve.Circle().Axis();
        }
        return fail(tr("The edge giving the direction is neither straight nor round."));
    }
    if (ref.face) {
        const kernel::Resolved r = kernel::resolve(shapesOf(state), *ref.face);
        if (r.status == kernel::RefStatus::Missing) {
            return fail(tr("The face giving the direction is gone. Edit the feature and pick it again."));
        }
        BRepAdaptor_Surface surface(r.face);
        switch (surface.GetType()) {
        case GeomAbs_Plane: {
            const std::optional<gp_Pln> plane = kernel::planeOfFace(r);
            return plane ? std::optional<gp_Ax1>(plane->Axis()) : std::nullopt;
        }
        case GeomAbs_Cylinder: return surface.Cylinder().Axis();
        case GeomAbs_Cone: return surface.Cone().Axis();
        default: return fail(tr("The face giving the direction is neither flat, cylindrical nor conical."));
        }
    }
    switch (ref.standard) {
    case 1: return gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0));
    case 2: return gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1));
    default: return gp_Ax1(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0));
    }
}

std::optional<gp_Pnt> resolvePoint(const PointRef& ref, const BuildState& state, QString* why) {
    const auto fail = [why](const QString& text) {
        if (why) {
            *why = text;
        }
        return std::nullopt;
    };
    if (ref.edge) {
        const kernel::ResolvedEdge r = kernel::resolveEdge(shapesOf(state), *ref.edge);
        if (r.status == kernel::RefStatus::Missing) {
            return fail(tr("The edge giving the point is gone. Edit the feature and pick it again."));
        }
        BRepAdaptor_Curve curve(r.edge);
        switch (ref.at) {
        case PointAt::Start:
        case PointAt::End: {
            // The end nearest where the picked one was: an edge may run the other way after a rebuild.
            const gp_Pnt a = curve.Value(curve.FirstParameter());
            const gp_Pnt b = curve.Value(curve.LastParameter());
            const gp_Pnt hint(ref.hint[0], ref.hint[1], ref.hint[2]);
            return a.Distance(hint) <= b.Distance(hint) ? a : b;
        }
        case PointAt::Middle: return curve.Value((curve.FirstParameter() + curve.LastParameter()) / 2);
        case PointAt::Centre:
            if (curve.GetType() == GeomAbs_Circle) {
                return curve.Circle().Location();
            }
            if (curve.GetType() == GeomAbs_Ellipse) {
                return curve.Ellipse().Location();
            }
            return fail(tr("The edge giving the centre is not round."));
        }
    }
    if (ref.face) {
        const kernel::Resolved r = kernel::resolve(shapesOf(state), *ref.face);
        if (r.status == kernel::RefStatus::Missing) {
            return fail(tr("The face giving the point is gone. Edit the feature and pick it again."));
        }
        GProp_GProps props;
        BRepGProp::SurfaceProperties(r.face, props);
        return props.CentreOfMass();
    }
    if (!ref.feature.isNull()) {
        for (const BuiltPoint& p : state.points) {
            if (p.id == ref.feature) {
                return p.point;
            }
        }
        return fail(tr("The reference point is gone or comes later in the history."));
    }
    return gp_Pnt(0, 0, 0);
}

std::optional<gp_Ax3> csysOf(const CsysParams& p, const BuildState& state, QString* why) {
    const auto fail = [why](const QString& text) {
        if (why) {
            *why = text;
        }
        return std::nullopt;
    };
    QString reason;
    gp_Pnt origin(0, 0, 0);
    if (p.origin.isSet()) {
        const std::optional<gp_Pnt> o = resolvePoint(p.origin, state, &reason);
        if (!o) {
            return fail(reason);
        }
        origin = *o;
    }
    const std::optional<gp_Ax1> z = resolveAxis(p.zAxis, state, &reason);
    if (!z) {
        return fail(tr("Z direction: %1").arg(reason));
    }
    const std::optional<gp_Ax1> x = resolveAxis(p.xAxis, state, &reason);
    if (!x) {
        return fail(tr("X direction: %1").arg(reason));
    }
    const gp_Dir zd = p.flipZ ? z->Direction().Reversed() : z->Direction();
    gp_Vec xv(p.flipX ? x->Direction().Reversed() : x->Direction());
    xv -= gp_Vec(zd) * xv.Dot(gp_Vec(zd)); // squared up to Z
    if (xv.Magnitude() < 1e-6) {
        return fail(tr("The X and Z directions are parallel: choose another X direction."));
    }
    return gp_Ax3(origin, zd, gp_Dir(xv));
}

std::optional<gp_Ax1> axisOf(const AxisParams& p, const BuildState& state, QString* why) {
    const auto fail = [why](const QString& text) {
        if (why) {
            *why = text;
        }
        return std::nullopt;
    };
    switch (p.kind) {
    case AxisKind::Reference: return resolveAxis(p.ref, state, why);
    case AxisKind::TwoPlanes: {
        const std::optional<gp_Ax3> a = resolvePlane(p.plane1, state, why);
        const std::optional<gp_Ax3> b = a ? resolvePlane(p.plane2, state, why) : std::nullopt;
        if (!a || !b) {
            return std::nullopt;
        }
        // The line where n1·x = h1 and n2·x = h2 meet: x = (h1 (n2 × d) + h2 (d × n1)) / |d|².
        const gp_XYZ n1 = a->Direction().XYZ(), n2 = b->Direction().XYZ();
        const gp_XYZ d = n1.Crossed(n2);
        const double d2 = d.SquareModulus();
        if (d2 < 1e-12) {
            return fail(tr("The two planes are parallel, so they never cross."));
        }
        const double h1 = n1.Dot(a->Location().XYZ()), h2 = n2.Dot(b->Location().XYZ());
        const gp_XYZ x = (n2.Crossed(d) * h1 + d.Crossed(n1) * h2) / d2;
        return gp_Ax1(gp_Pnt(x), gp_Dir(d));
    }
    case AxisKind::TwoPoints: {
        const std::optional<gp_Pnt> a = resolvePoint(p.point1, state, why);
        const std::optional<gp_Pnt> b = a ? resolvePoint(p.point2, state, why) : std::nullopt;
        if (!a || !b) {
            return std::nullopt;
        }
        if (a->Distance(*b) < 1e-6) {
            return fail(tr("The two points are in the same place."));
        }
        return gp_Ax1(*a, gp_Dir(gp_Vec(*a, *b)));
    }
    }
    return fail(tr("Unknown kind of axis."));
}

std::optional<gp_Ax1> curveAt(const PointRef& ref, const BuildState& state, QString* why) {
    const auto fail = [why](const QString& text) {
        if (why) {
            *why = text;
        }
        return std::nullopt;
    };
    if (!ref.edge || ref.at == PointAt::Centre) {
        return fail(tr("Pick an edge, and where on it: its start, middle or end."));
    }
    const kernel::ResolvedEdge r = kernel::resolveEdge(shapesOf(state), *ref.edge);
    if (r.status == kernel::RefStatus::Missing) {
        return fail(tr("The edge is gone. Edit the feature and pick it again."));
    }
    BRepAdaptor_Curve curve(r.edge);
    const double u0 = curve.FirstParameter(), u1 = curve.LastParameter();
    double u = 0.5 * (u0 + u1);
    if (ref.at != PointAt::Middle) {
        // The end nearest where the picked one was: an edge may run the other way after a rebuild.
        const gp_Pnt hint(ref.hint[0], ref.hint[1], ref.hint[2]);
        u = curve.Value(u0).Distance(hint) <= curve.Value(u1).Distance(hint) ? u0 : u1;
    }
    gp_Pnt at;
    gp_Vec along;
    curve.D1(u, at, along);
    if (along.Magnitude() < 1e-9) {
        return fail(tr("The edge has no direction there."));
    }
    return gp_Ax1(at, gp_Dir(along));
}

std::optional<gp_Ax3> planeOf(const PlaneParams& p, const BuildState& state, QString* why) {
    const auto fail = [why](const QString& text) {
        if (why) {
            *why = text;
        }
        return std::nullopt;
    };
    // `axes` moved along its normal to pass through `at`.
    const auto through = [](gp_Ax3 axes, const gp_Pnt& at) {
        axes.Translate(gp_Vec(axes.Direction()) * gp_Vec(axes.Location(), at).Dot(gp_Vec(axes.Direction())));
        return axes;
    };
    std::optional<gp_Ax3> axes;
    switch (p.kind) {
    case PlaneKind::Offset: {
        axes = resolvePlane(p.base, state, why);
        if (axes) {
            axes->Translate(gp_Vec(axes->Direction()) * (p.flip ? -p.distance : p.distance));
        }
        return axes; // Flip moves it to the other side instead of turning it round
    }
    case PlaneKind::Angle: {
        const std::optional<gp_Ax3> base = resolvePlane(p.base, state, why);
        const std::optional<gp_Ax1> line = base ? resolveAxis(p.axis, state, why) : std::nullopt;
        if (!line) {
            return std::nullopt;
        }
        if (std::abs(line->Direction().Dot(base->Direction())) > 1e-6) {
            return fail(tr("The line it turns about must run along the plane (parallel to it)."));
        }
        axes = through(*base, line->Location());
        axes->Rotate(*line, p.angle * std::numbers::pi / 180.0);
        break;
    }
    case PlaneKind::ThreePoints: {
        const std::optional<gp_Pnt> a = resolvePoint(p.point1, state, why);
        const std::optional<gp_Pnt> b = a ? resolvePoint(p.point2, state, why) : std::nullopt;
        const std::optional<gp_Pnt> c = b ? resolvePoint(p.point3, state, why) : std::nullopt;
        if (!c) {
            return std::nullopt;
        }
        const gp_Vec ab(*a, *b), ac(*a, *c);
        const gp_Vec normal = ab.Crossed(ac);
        if (ab.Magnitude() < 1e-6 || normal.Magnitude() < 1e-6 * std::max(1.0, ab.Magnitude() * ac.Magnitude())) {
            return fail(tr("The three points are in a line, so they make no plane: pick another point."));
        }
        axes = gp_Ax3(*a, gp_Dir(normal), gp_Dir(ab));
        break;
    }
    case PlaneKind::ParallelAtPoint: {
        const std::optional<gp_Ax3> base = resolvePlane(p.base, state, why);
        const std::optional<gp_Pnt> at = base ? resolvePoint(p.point1, state, why) : std::nullopt;
        if (!at) {
            return std::nullopt;
        }
        axes = through(*base, *at);
        break;
    }
    case PlaneKind::NormalToCurve: {
        const std::optional<gp_Ax1> at = curveAt(p.point1, state, why);
        if (!at) {
            return std::nullopt;
        }
        axes = gp_Ax3(at->Location(), at->Direction());
        break;
    }
    case PlaneKind::MidPlane: {
        const std::optional<gp_Ax3> a = resolvePlane(p.base, state, why);
        const std::optional<gp_Ax3> b = a ? resolvePlane(p.plane2, state, why) : std::nullopt;
        if (!b) {
            return std::nullopt;
        }
        if (a->Direction().XYZ().Crossed(b->Direction().XYZ()).Modulus() > 1e-6) {
            return fail(tr("The two planes are not parallel, so there is no plane midway between them."));
        }
        const double gap = gp_Vec(a->Location(), b->Location()).Dot(gp_Vec(a->Direction()));
        axes = *a;
        axes->Translate(gp_Vec(a->Direction()) * (0.5 * gap));
        break;
    }
    }
    if (!axes) {
        return fail(tr("Unknown kind of plane."));
    }
    if (p.flip) {
        axes = gp_Ax3(axes->Location(), axes->Direction().Reversed(), axes->XDirection());
    }
    return axes;
}

std::optional<gp_Pnt> pointOf(const PointParams& p, const BuildState& state, QString* why) {
    if (p.kind == PointKind::Coordinates) {
        return gp_Pnt(p.x, p.y, p.z);
    }
    if (!p.ref.isSet()) {
        if (why) {
            *why = tr("Pick a corner, an edge or a face for the point.");
        }
        return std::nullopt;
    }
    return resolvePoint(p.ref, state, why);
}

std::optional<std::vector<std::pair<std::int64_t, gp_Trsf>>> patternMoves(const PatternParams& p, const BuildState& state,
                                                                 QString* why) {
    const auto fail = [why](const QString& text) {
        if (why) {
            *why = text;
        }
        return std::nullopt;
    };
    const std::optional<gp_Ax1> axis = resolveAxis(p.direction, state, why);
    if (!axis) {
        return std::nullopt;
    }
    const auto skip = [&p](int n) { return std::find(p.skip.begin(), p.skip.end(), n) != p.skip.end(); };
    std::vector<std::pair<std::int64_t, gp_Trsf>> moves;
    if (p.type == PatternType::Circular) {
        if (p.count < 2 || p.count > 1000) {
            return fail(tr("A circular pattern needs 2 to 1000 instances."));
        }
        // A negative angle goes the other way round, as Reverse does.
        const double total = std::abs(p.angle);
        if (!(total >= 1e-6)) {
            return fail(tr("The angle cannot be zero."));
        }
        if (total > 360.0 + 1e-9) {
            return fail(tr("The angle is at most a whole turn (360°)."));
        }
        // All the way round: instances spread evenly with no double at 360; otherwise the last
        // one sits at the full angle.
        const double step = (total >= 360.0 - 1e-9 ? 360.0 / p.count : total / (p.count - 1)) * std::numbers::pi / 180.0;
        const gp_Ax1 about = p.reverse != (p.angle < 0.0) ? axis->Reversed() : *axis;
        for (int k = 1; k < p.count; ++k) {
            if (!skip(k)) {
                gp_Trsf t;
                t.SetRotation(about, step * k);
                moves.emplace_back(k, t);
            }
        }
        return moves;
    }
    const int rows = p.useDirection2 ? p.count2 : 1;
    if (p.count < 1 || rows < 1 || static_cast<long long>(p.count) * rows > 1000) {
        return fail(tr("A linear pattern needs 1 to 1000 instances in all."));
    }
    if (p.count * rows < 2) {
        return fail(tr("The pattern has only the original: add instances."));
    }
    if ((p.count > 1 && !(std::abs(p.spacing) >= 1e-6)) || (rows > 1 && !(std::abs(p.spacing2) >= 1e-6))) {
        return fail(tr("The spacing cannot be zero: every copy would be where the original is."));
    }
    const gp_Vec d1 = gp_Vec(axis->Direction()) * (p.reverse ? -p.spacing : p.spacing);
    gp_Vec d2;
    if (p.useDirection2) {
        const std::optional<gp_Ax1> second = resolveAxis(p.direction2, state, why);
        if (!second) {
            return std::nullopt;
        }
        d2 = gp_Vec(second->Direction()) * (p.reverse2 ? -p.spacing2 : p.spacing2);
    }
    for (int j = 0; j < rows; ++j) {
        for (int i = 0; i < p.count; ++i) {
            const int n = i + j * p.count;
            if (n == 0 || skip(n)) {
                continue;
            }
            gp_Trsf t;
            t.SetTranslation(d1 * i + d2 * j);
            moves.emplace_back(n, t);
        }
    }
    return moves;
}

gp_Ax3 standardPlane(int which) {
    switch (which) {
    case 1: return gp_Ax3(gp_Pnt(0, 0, 0), gp_Dir(0, 1, 0), gp_Dir(1, 0, 0));  // Top: sketch Y is -Z
    case 2: return gp_Ax3(gp_Pnt(0, 0, 0), gp_Dir(1, 0, 0), gp_Dir(0, 0, -1)); // Right: sketch X is -Z
    default: return gp_Ax3(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0)); // Front
    }
}

std::optional<gp_Ax3> resolvePlane(const PlaneRef& ref, const BuildState& state, QString* why,
                                   kernel::RefStatus* status) {
    if (status) {
        *status = kernel::RefStatus::Exact;
    }
    if (!ref.feature.isNull()) {
        for (const BuiltPlane& p : state.planes) {
            if (p.id == ref.feature) {
                return p.axes;
            }
        }
        if (why) {
            *why = tr("The reference plane it uses is gone or failed.");
        }
        return std::nullopt;
    }
    if (ref.face) {
        const kernel::Resolved r = kernel::resolve(shapesOf(state), *ref.face);
        if (status) {
            *status = r.status;
        }
        if (r.status == kernel::RefStatus::Missing) {
            if (why) {
                *why = tr("The face it uses is gone. Edit the feature and pick it again.");
            }
            return std::nullopt;
        }
        const std::optional<gp_Pln> plane = kernel::planeOfFace(r);
        if (!plane) {
            if (why) {
                *why = tr("The face it uses is no longer flat.");
            }
            return std::nullopt;
        }
        return kernel::sketchAxesOnFace(*plane);
    }
    return standardPlane(ref.standard);
}

namespace {

// --- What a feature did to the bodies ------------------------------------------------------------

int countOf(const TopoDS_Shape& shape, TopAbs_ShapeEnum kind) {
    int n = 0;
    for (TopExp_Explorer it(shape, kind); it.More(); it.Next()) {
        ++n;
    }
    return n;
}

// Whether two states of a body are the same solid: as many faces, edges and corners, the corners in
// the same places, and the same volume and area (measured only when all the rest agrees).
bool sameSolid(const TopoDS_Shape& a, const TopoDS_Shape& b) {
    if (a.IsSame(b)) {
        return true;
    }
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> cornersA, cornersB;
    TopExp::MapShapes(a, TopAbs_VERTEX, cornersA);
    TopExp::MapShapes(b, TopAbs_VERTEX, cornersB);
    if (cornersA.Extent() != cornersB.Extent() || countOf(a, TopAbs_FACE) != countOf(b, TopAbs_FACE) ||
        countOf(a, TopAbs_EDGE) != countOf(b, TopAbs_EDGE)) {
        return false;
    }
    const auto places = [](const auto& corners) {
        std::vector<std::array<double, 3>> out;
        for (int i = 1; i <= corners.Extent(); ++i) {
            const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(corners(i)));
            out.push_back({std::round(p.X() * 1e5), std::round(p.Y() * 1e5), std::round(p.Z() * 1e5)});
        }
        std::sort(out.begin(), out.end());
        return out;
    };
    const auto pa = places(cornersA), pb = places(cornersB);
    for (size_t i = 0; i < pa.size(); ++i) {
        for (size_t k = 0; k < 3; ++k) {
            if (std::abs(pa[i][k] - pb[i][k]) > 1.0) {
                return false;
            }
        }
    }
    const kernel::MassProperties before = kernel::massProperties(a, 0), after = kernel::massProperties(b, 0);
    return std::abs(before.volume - after.volume) <= 1e-9 * std::max(1.0, std::abs(before.volume)) &&
           std::abs(before.area - after.area) <= 1e-9 * std::max(1.0, before.area);
}

// Whether a feature takes material away (a copy of features: whether all of them do).
bool takesAway(const PartModel& m, const Feature& f) {
    const auto all = [&m](const std::vector<QUuid>& seeds) {
        return !seeds.empty() && std::all_of(seeds.begin(), seeds.end(), [&m](const QUuid& id) {
            const Feature* seed = m.feature(id);
            return seed && takesAway(m, *seed);
        });
    };
    switch (f.type) {
    case FeatureType::Extrude: return f.extrude.cut;
    case FeatureType::Revolve: return f.revolve.cut;
    case FeatureType::Primitive: return f.primitive.cut;
    case FeatureType::Sweep: return f.sweep.cut;
    case FeatureType::Loft: return f.loft.cut;
    case FeatureType::Surface: return f.surface.cut;
    case FeatureType::Hole: return true;
    case FeatureType::Pattern: return all(f.pattern.features);
    case FeatureType::Mirror: return all(f.mirror.features);
    default: return false;
    }
}

// What a feature that built did to the bodies and its user can hardly want: nothing at all, a whole
// body gone, or pieces that hang on nothing. Empty when there is nothing to say.
QString doubtfulResult(const PartModel& m, const Feature& f, const BuildState& before, const BuildState& after) {
    switch (f.type) {
    case FeatureType::Import:
    case FeatureType::Sketch:
    case FeatureType::Plane:
    case FeatureType::Axis:
    case FeatureType::Point:
    case FeatureType::Csys:
    case FeatureType::Connection:
    case FeatureType::Curve:
    case FeatureType::Move: // says so itself
    case FeatureType::SplitBody:
    case FeatureType::SplitFace:
    case FeatureType::Weld:
    case FeatureType::Unknown: return {};
    case FeatureType::SheetMetal:
        if (f.sheet.kind == SheetKind::Flat || f.sheet.kind == SheetKind::Unfold || f.sheet.kind == SheetKind::Fold) {
            return {}; // the same sheet, laid out another way
        }
        break;
    default: break;
    }
    const auto in = [](const BuildState& state, const QUuid& id) {
        const auto at = std::find_if(state.bodies.begin(), state.bodies.end(), [&id](const BuiltBody& b) { return b.id == id; });
        return at == state.bodies.end() ? nullptr : &*at;
    };
    const auto nameOf = [&m](const BuiltBody& b) {
        const Body* body = m.body(b.id);
        const Feature* maker = m.feature(b.creator);
        return body ? body->name : !b.pieceName.isEmpty() ? b.pieceName : maker ? maker->name : tr("a body");
    };
    if (takesAway(m, f)) {
        if (after.bodies.empty() && !before.bodies.empty()) {
            return tr("It removes the whole part: nothing is left.");
        }
        QStringList gone;
        for (const BuiltBody& b : before.bodies) {
            if (!in(after, b.id)) {
                gone << nameOf(b);
            }
        }
        if (!gone.isEmpty()) {
            return tr("It removes all of %1.").arg(gone.join(QStringLiteral(", ")));
        }
    }
    for (const BuiltBody& b : after.bodies) {
        const BuiltBody* old = in(before, b.id);
        if (!old || old->shape.shape.IsSame(b.shape.shape)) {
            continue;
        }
        const int pieces = countOf(b.shape.shape, TopAbs_SOLID);
        if (pieces > 1 && pieces > countOf(old->shape.shape, TopAbs_SOLID)) {
            return tr("It leaves %1 in %2 pieces that do not touch. They still count as one body.").arg(nameOf(b)).arg(pieces);
        }
    }
    // Copies of something that joins the part should join it too.
    if (f.type == FeatureType::Pattern || f.type == FeatureType::Mirror) {
        const std::vector<QUuid>& seeds = f.type == FeatureType::Pattern ? f.pattern.features : f.mirror.features;
        const bool joined = !seeds.empty() && std::none_of(seeds.begin(), seeds.end(), [&](const QUuid& id) {
            return std::any_of(before.bodies.begin(), before.bodies.end(), [&id](const BuiltBody& b) { return b.creator == id; });
        });
        const auto loose = std::count_if(after.bodies.begin(), after.bodies.end(), [&f](const BuiltBody& b) { return b.creator == f.id; });
        if (joined && loose > 0) {
            return tr("%n of the copies do not touch the part, so they are bodies of their own.", nullptr, static_cast<int>(loose));
        }
    }
    if (before.bodies.size() == after.bodies.size() && !after.bodies.empty() &&
        std::all_of(after.bodies.begin(), after.bodies.end(), [&](const BuiltBody& b) {
            const BuiltBody* old = in(before, b.id);
            return old && sameSolid(old->shape.shape, b.shape.shape);
        })) {
        // A thread that is only drawn changes no solid.
        if (std::any_of(after.threads.begin(), after.threads.end(), [&f](const BuiltThread& t) { return t.feature == f.id && t.cosmetic; })) {
            return {};
        }
        return f.type == FeatureType::Extrude || f.type == FeatureType::Revolve || f.type == FeatureType::Primitive ||
                       f.type == FeatureType::Sweep || f.type == FeatureType::Loft
                   ? tr("It changes nothing: all it adds is inside the part already.")
                   : tr("It changes nothing in the part.");
    }
    return {};
}

// Builds feature `f`, the one at `index`, on `next`.
void buildOne(PartModel& m, Feature& f, int index, BuildState& next, const PartModel* previous) {
    switch (f.type) {
    case FeatureType::Board: buildBoard(f, next, previous ? previous->feature(f.id) : nullptr); break;
    case FeatureType::Openings: buildOpenings(f, next); break;
    case FeatureType::Route: buildRoute(f, next, m.routeDefaults.get()); break;
    case FeatureType::Fitting: buildFitting(f, next); break;
    case FeatureType::Import: buildImport(f, next); break;
    case FeatureType::Sketch: buildSketch(m, f, next); break;
    case FeatureType::Primitive: buildPrimitive(m, f, index, next); break;
    case FeatureType::SheetMetal: buildSheet(m, f, index, next); break;
    case FeatureType::Rib: buildRib(m, f, index, next); break;
    case FeatureType::Dome: buildDome(f, next); break;
    case FeatureType::Weld: {
        std::vector<const SketchFeature*> paths;
        for (const auto& id : f.weld.paths) {
            if (auto* sk = usableSketch(m, f, index, id)) {
                paths.push_back(sk);
            } else {
                break;
            }
        }
        if (paths.size() == f.weld.paths.size()) {
            buildWeld(m, f, paths, next);
        }
        break;
    }
    case FeatureType::Plastic: {
        const auto id = f.plastic.sketch;
        const auto* sk = id.isNull() ? nullptr : usableSketch(m, f, index, id);
        if (id.isNull() || sk) {
            buildPlastic(f, sk, next);
        }
        break;
    }
    case FeatureType::Joint: buildJoint(f, next); break;
    case FeatureType::Dogbone: buildDogbone(f, next); break;
    case FeatureType::Curve: buildCurve(m, f, index, next); break;
    case FeatureType::Thread: buildThread(f, next); break;
    case FeatureType::Emboss: buildEmboss(m, f, index, next); break;
    case FeatureType::Extrude: buildExtrude(m, f, index, next); break;
    case FeatureType::Revolve: buildRevolve(m, f, index, next); break;
    case FeatureType::Fillet:
    case FeatureType::Chamfer: buildEdgeFeature(m, f, next); break;
    case FeatureType::FaceEdit: buildFaceEdit(m, f, next); break;
    case FeatureType::Shell: buildShell(m, f, next); break;
    case FeatureType::Draft: buildDraft(f, next); break;
    case FeatureType::Plane: buildPlane(f, next); break;
    case FeatureType::Mirror: buildMirror(m, f, index, next); break;
    case FeatureType::Pattern: buildPattern(m, f, index, next); break;
    case FeatureType::Hole: buildHole(m, f, index, next); break;
    case FeatureType::Surface: {
        TopoDS_Wire path;
        for (const auto& id : f.surface.sketches) {
            if (f.surface.kind == SurfaceKind::Swept && isCurve(m, id)) {
                path = usableCurve(m, f, index, id, next);
            } else if (!usableSketch(m, f, index, id)) {
                break;
            }
        }
        std::vector<TopoDS_Wire> rails;
        if (f.state != FeatureState::Error && usableRails(m, f, index, f.surface.rails, next, rails)) {
            const auto solid = buildSurface(m, f, next, path, rails);
            if (!solid.isNull()) {
                applyTool(f, solid, f.surface.cut, f.surface.merge, next);
            }
        }
        break;
    }
    case FeatureType::Sweep: buildSweep(m, f, index, next); break;
    case FeatureType::Loft: buildLoft(m, f, index, next); break;
    case FeatureType::Axis: buildAxis(f, next); break;
    case FeatureType::Point: buildPoint(f, next); break;
    case FeatureType::Combine: buildCombine(f, next); break;
    case FeatureType::Move: buildMove(f, next); break;
    case FeatureType::SplitBody:
    case FeatureType::SplitFace: buildSplit(m, f, index, next); break;
    case FeatureType::Scale: buildScale(f, next); break;
    case FeatureType::Csys: buildCsys(f, next); break;
    case FeatureType::Connection: buildConnection(f, next); break;
    case FeatureType::Unknown:
        setError(f, f.unknown.addon.isEmpty()
                        ? tr("This version of BrokenLiquid does not know this feature (\"%1\"): it was made "
                             "by a newer version or an add-on. It is kept in the file unchanged.")
                              .arg(QString::fromStdString(f.unknown.type))
                        : tr("Made with the %1 add-on, which is not installed. It is kept in the file "
                             "unchanged.")
                              .arg(f.unknown.addon));
        break;
    }
}

// The flat pattern of the sheet as it is at the end, also where features come after the one that made it.
std::shared_ptr<const kernel::FlatPattern> currentFlat(PartModel& m, const BuildState& state, const PartModel* previous) {
    const auto sheet = std::find_if(state.bodies.begin(), state.bodies.end(), [&](const auto& b) { return b.id == state.sheetBody; });
    if (!state.flat || sheet == state.bodies.end() || state.unfolded || state.flat->folded.IsSame(sheet->shape.shape)) {
        return state.flat;
    }
    const auto maker = std::find_if(m.features.rbegin(), m.features.rend(), [](const Feature& f) {
        return f.type == FeatureType::SheetMetal && f.sheet.kind == SheetKind::Flat && (f.state == FeatureState::Ok || f.state == FeatureState::Warning);
    });
    if (maker == m.features.rend()) {
        return state.flat;
    }
    maker->state = FeatureState::Ok;
    maker->message.clear();
    for (const auto& known : {previous ? previous->flat : nullptr, m.flat}) { // m.flat: it came with the file
        if (known && known->folded.IsSame(sheet->shape.shape) && known->grain == maker->sheet.grain) {
            return known;
        }
    }
    std::string why;
    std::shared_ptr<kernel::FlatPattern> flat;
    try {
        std::string fault;
        const kernel::RefLog references;
        if (!kernel::catchingFaults([&] {
                flat = std::make_shared<kernel::FlatPattern>(kernel::develop(sheet->shape, state.sheetRules, maker->sheet.fixed, {}));
            }, &fault)) {
            flat.reset();
        }
    } catch (const std::exception& e) {
        why = e.what();
    }
    if (!flat) {
        maker->state = FeatureState::Warning;
        maker->message = tr("The features after it cannot be laid flat, so there is no flat pattern: %1").arg(QString::fromStdString(why));
        return nullptr;
    }
    flat->grain = maker->sheet.grain;
    return flat;
}

// Whether a body the feature made or changed has no face: there is nothing of it, whatever the library says.
bool leavesNothing(const BuildState& before, const BuildState& after) {
    return std::ranges::any_of(after.bodies, [&](const auto& body) {
        return !TopExp_Explorer(body.shape.shape, TopAbs_FACE).More() && std::ranges::none_of(before.bodies, [&](const auto& b) {
            return b.id == body.id && b.shape.shape.IsSame(body.shape.shape);
        });
    });
}

// Openings of the sketch an extrusion uses that a change moved out over its outline: what is outside becomes material.
QString openingsOutside(const PartModel& m, const Feature& f, const PartModel& previous) {
    if (f.type != FeatureType::Extrude || f.extrude.thin.enabled) {
        return {};
    }
    const Feature* before = previous.feature(f.id);
    const SketchFeature *now = m.sketch(f.extrude.sketch), *was = previous.sketch(f.extrude.sketch);
    if (!now || !was || !before || before->state == FeatureState::Error || before->extrude.sketch != f.extrude.sketch ||
        now->sketch.curves().size() != was->sketch.curves().size() || now->sketch.curves().size() > 500 || !now->sketch.texts().empty() ||
        now->sketch == was->sketch) {
        return {};
    }
    const auto count = [](const sketch::Sketch& s) {
        const sketch::Contours contours = sketch::findRegions(s);
        std::pair<int, int> found{0, 0}; // areas, openings in them
        for (const int i : kernel::defaultRegions(contours)) {
            ++found.first;
            found.second += static_cast<int>(contours.regions[static_cast<size_t>(i)].holes.size());
        }
        return found;
    };
    const auto [areas, openings] = count(now->sketch);
    const auto [areasBefore, openingsBefore] = count(was->sketch);
    if (areas <= areasBefore || openings >= openingsBefore) {
        return {};
    }
    return QObject::tr("%n opening(s) of %1 reach outside its outline since the last change, and what is outside is built as material. "
                       "Check the sketch.", nullptr, openingsBefore - openings).arg(now->name);
}

} // namespace

void rebuild(PartModel& m, const PartModel* previous) {
    const auto started = std::chrono::steady_clock::now();
    normalizeHistory(m);
    std::erase_if(m.external, [&](const auto& link) { return !m.feature(link.feature); });
    applyConfiguration(m); // equations and overrides affect the reusable prefix
    const size_t n = m.features.size();
    const int rollback = m.rollback < 0 ? INT_MAX : m.rollback;

    // First feature whose result cannot be reused.
    size_t k = 0;
    if (previous) {
        const int oldRollback = previous->rollback < 0 ? INT_MAX : previous->rollback;
        const size_t limit = static_cast<size_t>(std::min({rollback, oldRollback, INT_MAX - 1}));
        while (k < n && k < previous->features.size() && k < limit) {
            const Feature& a = m.features[k];
            const Feature& b = previous->features[k];
            if (!a.sameInput(b) || !b.after || (a.route && m.routeDefaults != previous->routeDefaults) ||
                (a.type == FeatureType::Sketch && !sameSketchInput(m.sketch(a.id), previous->sketch(b.id)))) {
                break;
            }
            m.features[k].after = b.after;
            m.features[k].routed = b.routed;
            m.features[k].state = b.state;
            m.features[k].message = b.message;
            m.features[k].buildTime = b.buildTime;
            if (b.ofWhole) { // found on the finished part, which is looked at again
                m.features[k].state = FeatureState::Ok;
                m.features[k].message.clear();
            }
            ++k;
        }
    }

    if (std::exchange(m.stored, false) && !previous) {
        for (; k < n && m.features[k].after; ++k) {
            if (m.features[k].ofWhole) {
                m.features[k].state = FeatureState::Ok;
                m.features[k].message.clear();
                m.features[k].ofWhole = false;
            }
        }
    }

    std::shared_ptr<const BuildState> state =
        k > 0 ? m.features[k - 1].after : std::make_shared<const BuildState>();
    for (size_t i = k; i < n; ++i) {
        Feature& f = m.features[i];
        f.message.clear();
        f.state = FeatureState::Ok;
        f.ofWhole = false;
        f.buildTime = 0.0;
        f.routed.reset();
        if (static_cast<int>(i) >= rollback) {
            f.state = FeatureState::RolledBack;
            f.after = state;
            continue;
        }
        if (f.suppressed) {
            f.state = FeatureState::Suppressed;
            f.after = state;
            continue;
        }
        BuildState next = *state;
        const auto began = std::chrono::steady_clock::now();
        // The modelling library reports most failures, but can also throw one; it then fails
        // this feature alone instead of ending the program.
        try {
            std::string fault;
            const kernel::RefLog references;
            if (!kernel::catchingFaults([&] { buildOne(m, f, static_cast<int>(i), next, previous); }, &fault)) {
                spdlog::error("rebuild: {} faulted ({})", m.featureName(f).toStdString(), fault);
                setError(f, tr("The geometry library failed on this shape. Try other sizes or fewer items at once."));
            }
            if (f.state != FeatureState::Error) {
                measureMembers(*state, next);
            }
            if (const kernel::RefStatus found = references.worst(); f.state == FeatureState::Ok && found != kernel::RefStatus::Exact) {
                f.state = FeatureState::Warning;
                f.message = found == kernel::RefStatus::Ambiguous
                                ? tr("A face or edge it uses was divided or has a twin now; the closest was used. Check the result.")
                                : tr("A face or edge it uses was replaced; one that looks the same was used. Check the result.");
            }
            if (f.state == FeatureState::Ok) {
                QString doubt = doubtfulResult(m, f, *state, next);
                if (doubt.isEmpty() && previous) {
                    doubt = openingsOutside(m, f, *previous);
                }
                if (!doubt.isEmpty()) {
                    f.state = FeatureState::Warning;
                    f.message = doubt;
                }
            }
        } catch (const std::exception& e) {
            const QString what = QString::fromUtf8(e.what()).trimmed();
            setError(f, what.isEmpty() ? tr("It could not be built.") : tr("It could not be built: %1").arg(what));
        } catch (...) {
            setError(f, tr("It could not be built."));
        }
        // What a board took over from the last build was looked at then.
        const Feature* last = f.type == FeatureType::Board && previous ? previous->feature(f.id) : nullptr;
        if (f.state != FeatureState::Error && f.type != FeatureType::Import && reachesTooFar(last && last->after ? *last->after : *state, next)) {
            setError(f, tr("The result reaches more than 1 km from the origin, beyond the largest model."));
        }
        if (f.state != FeatureState::Error && f.type != FeatureType::Import && leavesNothing(*state, next)) {
            setError(f, tr("Nothing came out of it: the body has no faces. Try other sizes."));
        }
        f.buildTime = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
        if (f.buildTime > 500.0) {
            spdlog::info("{} took {:.0f} ms to build", f.name.toStdString(), f.buildTime);
        }
        if (f.state == FeatureState::Error) {
            f.after = state; // a failed feature changes nothing
            spdlog::warn("rebuild: {} failed: {}", m.featureName(f).toStdString(), f.message.toStdString());
            continue;
        }
        f.after = std::make_shared<const BuildState>(std::move(next));
        state = f.after;
    }
    publishBodies(m, *state, previous);
    if (!m.features.empty() && m.features.front().state == FeatureState::Ok) {
        updateFittingProperties(m, m.features.front(), previous);
    }
    m.planes = state->planes;
    m.axes = state->axes;
    m.points = state->points;
    m.csystems = state->csystems;
    m.connections = state->connections;
    m.threads = state->threads;
    m.curves = state->curves;
    m.flat = currentFlat(m, *state, previous);
    try {
        warnAboutOverlaps(m, *state);
    } catch (const Standard_Failure&) {
        // no answer
    }
    m.bends.clear();
    if (!state->sheetBody.isNull()) {
        if (const auto* body = m.body(state->sheetBody)) {
            m.bends = kernel::sheetBends(body->named, state->sheetRules);
        }
    }
    const double ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    if (k < n) {
        spdlog::debug("rebuild: features {}..{} of {} in {:.1f} ms", k + 1, n, n, ms);
    }
}

void dropBuildResults(PartModel& model) {
    model.flat.reset();
    model.bends.clear();
    for (Feature& f : model.features) {
        f.after.reset();
        f.routed.reset();
    }
    for (Body& b : model.bodies) {
        b.shape.Nullify();
        b.named = {};
    }
}

bool hasBuildResults(const PartModel& model) {
    return std::all_of(model.features.begin(), model.features.end(), [](const Feature& f) { return f.after != nullptr; });
}

void addImport(PartModel& model, const TopoDS_Shape& shape, const QString& name, const QString& sourceFile,
               kernel::ShapeColors colors) {
    Feature f;
    f.type = FeatureType::Import;
    f.name = QStringLiteral("Imported%1").arg(++model.importCount);
    f.body = QUuid::createUuid();
    f.import.shape = shape;
    f.import.colors = std::move(colors);
    f.import.sourceFile = sourceFile;
    f.import.bodyName = name.isEmpty() ? f.name : name;
    model.features.push_back(std::move(f));
}

} // namespace bl::doc
