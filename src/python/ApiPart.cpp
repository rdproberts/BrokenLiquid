#include "python/Api.h"
#include "python/ApiContext.h"
#include "python/ApiBoardShape.h"

#include "assembly/Bom.h"
#include "assembly/Mass.h"
#include "exchange/Share.h"

#include "doc/Configurations.h"
#include "doc/Equations.h"
#include "doc/HoleTables.h"
#include "doc/Materials.h"
#include "doc/PartExchange.h"
#include "doc/Rebuild.h"
#include "doc/ThinProfile.h"
#include "kernel/ShapeInfo.h"
#include "kernel/Threads.h"
#include "sketch/Solver.h"

#include <QColor>
#include <QFileInfo>

#include <algorithm>
#include <cmath>

namespace bl::python {

using doc::FeatureType;

void defineAnalysis(py::class_<PyPart, PyDocument>& part);
void defineConfigurations(py::class_<PyPart, PyDocument>& part);
void defineSheetMetal(py::class_<PyPart, PyDocument>& cls,
                      PyFeature (*add)(const PyPart&, doc::Feature, const std::string&));
void defineWeld(py::class_<PyPart, PyDocument>& cls,
                PyFeature (*add)(const PyPart&, doc::Feature, const std::string&));
void defineRoutes(py::class_<PyPart, PyDocument>& cls, py::class_<PyFeature>& features);
void defineBoardShape(py::class_<PyPart, PyDocument>& cls,
                      PyFeature (*add)(const PyPart&, doc::Feature, const std::string&));
void defineConnections(py::module_& m, py::class_<PyPart, PyDocument>& cls,
                       PyFeature (*add)(const PyPart&, doc::Feature, const std::string&));
void definePlastic(py::class_<PyPart, PyDocument>& cls,
                   PyFeature (*add)(const PyPart&, doc::Feature, const std::string&));

const doc::Feature& PyFeature::get() const {
    const doc::Feature* f = part.part().model().feature(id);
    if (!f) {
        throw Error("The feature has been deleted.");
    }
    return *f;
}

const doc::Body& PyBody::get() const {
    const doc::Body* b = part.part().model().body(id);
    if (!b) {
        throw Error("The body is gone.");
    }
    return *b;
}

namespace {

// --- Adding features ------------------------------------------------------------------------------------

// The name the Feature Tree gives a new feature of this kind.
QString nextName(doc::PartModel& m, const doc::Feature& f) {
    const auto numbered = [](const char* name, int& count) { return QString::fromLatin1(name) + QString::number(++count); };
    switch (f.type) {
    case FeatureType::Extrude: return f.extrude.cut ? numbered("ExtrudeCut", m.cutCount) : numbered("Extrude", m.extrudeCount);
    case FeatureType::Revolve: return f.revolve.cut ? numbered("RevolveCut", m.revolveCutCount) : numbered("Revolve", m.revolveCount);
    case FeatureType::Fillet: return numbered("Fillet", m.filletCount);
    case FeatureType::Chamfer: return numbered("Chamfer", m.chamferCount);
    case FeatureType::SheetMetal: {
        const size_t i = static_cast<size_t>(f.sheet.kind);
        return numbered(doc::sheetNames.at(i), m.sheetCounts.at(i));
    }
    case FeatureType::Weld: {
        const auto i = static_cast<size_t>(f.weld.kind);
        return numbered(doc::weldNames.at(i), m.weldCounts.at(i));
    }
    case FeatureType::Plastic: {
        const size_t i = static_cast<size_t>(f.plastic.kind);
        return numbered(doc::plasticNames.at(i), m.plasticCounts.at(i));
    }
    case FeatureType::Primitive: {
        const size_t i = static_cast<size_t>(f.primitive.kind);
        return numbered(doc::primitiveNames.at(i), m.primitiveCounts.at(i));
    }
    case FeatureType::Rib: return f.rib.web ? numbered("Web", m.webCount) : numbered("Rib", m.ribCount);
    case FeatureType::Dome: return numbered("Dome", m.domeCount);
    case FeatureType::Joint: return numbered("Joint", m.jointCount);
    case FeatureType::Dogbone: return numbered("Dogbone", m.dogboneCount);
    case FeatureType::Thread: return numbered("Thread", m.threadCount);
    case FeatureType::Emboss: return f.emboss.engrave ? numbered("Engrave", m.engraveCount) : numbered("Emboss", m.embossCount);
    case FeatureType::Curve:
        switch (f.curve.kind) {
        case doc::CurveKind::Helix: return numbered("Helix", m.helixCount);
        case doc::CurveKind::Spiral: return numbered("Spiral", m.spiralCount);
        case doc::CurveKind::Projected: return numbered("Projected Curve", m.projectedCount);
        case doc::CurveKind::Intersection: return numbered("Intersection Curve", m.intersectionCount);
        }
        return QStringLiteral("Curve");
    case FeatureType::FaceEdit: {
        const auto i = static_cast<size_t>(f.faceEdit.kind);
        return numbered(doc::faceEditNames.at(i), m.faceEditCounts.at(i));
    }
    case FeatureType::Shell: return numbered("Shell", m.shellCount);
    case FeatureType::Draft: return numbered("Draft", m.draftCount);
    case FeatureType::Plane: return numbered("Plane", m.planeCount);
    case FeatureType::Mirror: return numbered("Mirror", m.mirrorCount);
    case FeatureType::Pattern:
        if (f.pattern.type == doc::PatternType::Curve) {
            return numbered("CurvePattern", m.curvePatternCount);
        }
        if (f.pattern.type == doc::PatternType::Fill) {
            return numbered("FillPattern", m.fillPatternCount);
        }
        return f.pattern.type == doc::PatternType::Linear ? numbered("LinearPattern", m.linearPatternCount)
                                                          : numbered("CircularPattern", m.circularPatternCount);
    case FeatureType::Hole: return numbered("Hole", m.holeCount);
    case FeatureType::Surface: {
        const auto i = static_cast<size_t>(f.surface.kind);
        return QString::fromLatin1(doc::surfaceNames.at(i)) + numbered("Surface", m.surfaceCounts.at(i));
    }
    case FeatureType::Sweep: return f.sweep.cut ? numbered("SweepCut", m.sweepCutCount) : numbered("Sweep", m.sweepCount);
    case FeatureType::Loft: return f.loft.cut ? numbered("LoftCut", m.loftCutCount) : numbered("Loft", m.loftCount);
    case FeatureType::Axis: return numbered("Axis", m.axisCount);
    case FeatureType::Point: return numbered("Point", m.pointCount);
    case FeatureType::Combine: return numbered("Combine", m.combineCount);
    case FeatureType::Move: return numbered(f.move.copy ? "Copy" : "Move", m.moveCount);
    case FeatureType::SplitBody: return numbered("SplitBody", m.splitBodyCount);
    case FeatureType::SplitFace: return numbered("SplitFace", m.splitFaceCount);
    case FeatureType::Scale: return numbered("Scale", m.scaleCount);
    case FeatureType::Csys: return numbered("Coordinate System", m.csysCount);
    case FeatureType::Board: return numbered("Board", m.boardCount);
    case FeatureType::Openings: return numbered("ConnectorOpenings", m.openingsCount);
    case FeatureType::Route: return numbered("Route", m.routeCount);
    case FeatureType::Fitting: return QStringLiteral("Fitting");
    case FeatureType::Connection:
        return f.connection.kind == doc::ConnectionKind::Clip ? numbered("Clip", m.clipCount) : numbered("Connection", m.connectionCount);
    default: return QStringLiteral("Feature");
    }
}

// Where a new feature goes: the end of the history, or the rollback bar.
void insertFeature(doc::PartModel& m, const doc::Feature& f) {
    if (m.rollback >= 0 && m.rollback <= static_cast<int>(m.features.size())) {
        m.features.insert(m.features.begin() + m.rollback, f);
        ++m.rollback;
    } else {
        m.features.push_back(f);
    }
}

PyFeature add(const PyPart& part, doc::Feature f, const std::string& name) {
    doc::Document& d = part.part();
    if (f.type == FeatureType::Extrude || f.type == FeatureType::Revolve || f.type == FeatureType::Sweep ||
        f.type == FeatureType::Loft || f.type == FeatureType::Primitive) {
        f.body = QUuid::createUuid();
    }
    const QString own = [&] {
        doc::PartModel counters = d.model();
        return nextName(counters, f);
    }();
    f.name = name.empty() ? own : q(name);
    d.transact(
        QStringLiteral("New %1").arg(f.name),
        [&f](doc::PartModel& m) {
            nextName(m, f); // counts it
            insertFeature(m, f);
            for (const QUuid& sketch : f.sketchesUsed()) {
                if (doc::SketchFeature* s = m.sketch(sketch)) {
                    s->visible = false; // the feature shows the result
                }
            }
            return true;
        },
        [&f](const doc::PartModel& m) {
            const doc::Feature* built = m.feature(f.id);
            if (!built || built->state == doc::FeatureState::Error) {
                fail(QStringLiteral("%1: %2").arg(f.name, built ? built->message : QStringLiteral("it could not be built.")));
            }
            if (built->state == doc::FeatureState::Warning &&
                PyErr_WarnEx(PyExc_UserWarning, u8(f.name + QStringLiteral(": ") + built->message).c_str(), 2) < 0) {
                throw py::error_already_set(); // warnings are errors in this run
            }
            return true;
        });
    if (!part.part().editError().isEmpty()) fail(part.part().editError());
    return {part, f.id};
}

// Changes the model as one undo step; `what` for the undo list.
void change(const PyPart& part, const QString& what, const std::function<void(doc::PartModel&)>& edit) {
    auto& document = part.part();
    if (!document.transact(what, [&edit](doc::PartModel& m) {
            edit(m);
            return true;
        }) && !document.editError().isEmpty()) {
        fail(document.editError());
    }
}

// A change to one size can make another impossible, for instance a pipe narrower than its wall.
void changeDimensions(const PyPart& part, const QString& what, const std::function<void(doc::PartModel&)>& edit) {
    doc::Document& d = part.part();
    d.transact(what, [&](doc::PartModel& m) {
        edit(m);
        return true;
    }, [&](const doc::PartModel& m) {
        // Dimension edits keep the history in order. Check dependent features too, and
        // validate changed sizes even when suppression skips the build.
        for (size_t i = 0; i < m.features.size(); ++i) {
            const auto& f = m.features[i];
            const bool extrude = f.type == FeatureType::Extrude && f.extrude.thin.enabled;
            const bool revolve = f.type == FeatureType::Revolve && f.revolve.thin.enabled;
            const bool pattern = f.type == FeatureType::Pattern &&
                (f.pattern.type == doc::PatternType::Curve || f.pattern.type == doc::PatternType::Fill);
            if (!extrude && !revolve && !pattern && f.type != FeatureType::Primitive && f.type != FeatureType::Rib &&
                f.type != FeatureType::Dome && f.type != FeatureType::Scale && f.type != FeatureType::Surface &&
                f.type != FeatureType::SheetMetal && f.type != FeatureType::FaceEdit &&
                f.type != FeatureType::Weld && f.type != FeatureType::Plastic) {
                continue;
            }
            const auto& old = d.model().features[i];
            const bool changed = !f.sameInput(old);
            if (f.state == doc::FeatureState::Error && (changed || old.state != doc::FeatureState::Error)) {
                fail(QStringLiteral("%1: %2").arg(f.name, f.message));
            }
            if (changed && (f.state == doc::FeatureState::Suppressed || f.state == doc::FeatureState::RolledBack)) {
                if (f.type == FeatureType::Surface) {
                    if (f.surface.kind == doc::SurfaceKind::Revolved && f.surface.angle > 360) {
                        throw Error("Choose an angle up to 360 degrees.");
                    }
                    continue;
                }
                if (pattern) {
                    if (f.pattern.count < 2 || f.pattern.count > 1000) {
                        throw Error("Choose 2 to 1000 instances.");
                    }
                    continue;
                }
                if (extrude || revolve) {
                    const auto* sk = m.sketch(extrude ? f.extrude.sketch : f.revolve.sketch);
                    const auto& thin = extrude ? f.extrude.thin : f.revolve.thin;
                    const auto axis = revolve && !f.revolve.axisRef ? f.revolve.axis : 0;
                    QString why;
                    if (sk && !doc::ThinProfile{}.prepare(sk->sketch, thin, axis, &why)) {
                        fail(QStringLiteral("%1: %2").arg(f.name, why));
                    }
                    continue;
                }
                if (f.type == FeatureType::Dome && std::abs(f.dome.height) <= 1e-6) {
                    throw Error("Give the dome a non-zero height.");
                }
                if (f.type == FeatureType::Rib && (f.rib.draft < 0 || f.rib.draft >= 89)) {
                    throw Error("Use a draft from 0 to less than 89 degrees.");
                }
                if (const auto why = kernel::primitiveSizeError(f.primitive); !why.empty()) {
                    fail(QStringLiteral("%1: %2").arg(f.name, QString::fromStdString(why)));
                }
            }
        }
        return true;
    });
}

// --- References -----------------------------------------------------------------------------------------

template <class T>
void sameDocument(const PyPart& part, const T& thing) {
    if (thing.document.base != part.base) {
        throw Error("That belongs to another document.");
    }
}

int standardPlaneNamed(const std::string& name) {
    const QString text = q(name).trimmed().toLower();
    for (const auto& [plane, index] : {std::pair{"front", 0}, std::pair{"top", 1}, std::pair{"right", 2}}) {
        if (text == QLatin1String(plane) || text == QLatin1String(plane) + QLatin1String(" plane")) {
            return index;
        }
    }
    return -1;
}

const doc::Feature* featureNamed(const doc::PartModel& m, const QString& name) {
    for (const doc::Feature& f : m.features) {
        if (m.featureName(f) == name) {
            return &f;
        }
    }
    return nullptr;
}

doc::PlaneRef planeRef(const PyPart& part, const py::handle& value) {
    doc::PlaneRef ref;
    if (py::isinstance<py::str>(value)) {
        const std::string name = value.cast<std::string>();
        ref.standard = standardPlaneNamed(name);
        if (ref.standard >= 0) {
            return ref;
        }
        const doc::Feature* f = featureNamed(part.part().model(), q(name));
        if (!f || f->type != FeatureType::Plane) {
            throw Error("There is no plane called '" + name + "'.");
        }
        ref.standard = 0;
        ref.feature = f->id;
        return ref;
    }
    if (py::isinstance<PyFeature>(value)) {
        const auto f = value.cast<PyFeature>();
        if (!(f.part == part) || f.get().type != FeatureType::Plane) {
            throw Error("That feature is not a plane of this part.");
        }
        ref.feature = f.id;
        return ref;
    }
    if (py::isinstance<PyFace>(value)) {
        const auto f = value.cast<PyFace>();
        sameDocument(part, f);
        if (!kernel::planeOfFace(f.shape)) {
            throw Error("The face is not flat.");
        }
        ref.face = f.ref;
        return ref;
    }
    throw py::type_error("a plane is \"Front\", \"Top\", \"Right\", a plane feature or a flat face");
}

doc::AxisRef axisRef(const PyPart& part, const py::handle& value) {
    doc::AxisRef ref;
    if (py::isinstance<py::str>(value)) {
        const std::string name = value.cast<std::string>();
        const QString text = q(name).trimmed().toUpper();
        ref.standard = text == QLatin1String("X") ? 0 : text == QLatin1String("Y") ? 1 : text == QLatin1String("Z") ? 2 : -1;
        if (ref.standard >= 0) {
            return ref;
        }
        ref.standard = 0;
        const doc::Feature* f = featureNamed(part.part().model(), q(name));
        if (!f || f->type != FeatureType::Axis) {
            throw Error("There is no axis called '" + name + "'.");
        }
        ref.feature = f->id;
        return ref;
    }
    if (py::isinstance<PyFeature>(value)) {
        const auto f = value.cast<PyFeature>();
        if (!(f.part == part) || f.get().type != FeatureType::Axis) {
            throw Error("That feature is not an axis of this part.");
        }
        ref.feature = f.id;
        return ref;
    }
    if (py::isinstance<PyEdge>(value)) {
        const auto e = value.cast<PyEdge>();
        sameDocument(part, e);
        ref.edge = e.ref();
        return ref;
    }
    if (py::isinstance<PyFace>(value)) {
        const auto f = value.cast<PyFace>();
        sameDocument(part, f);
        ref.face = f.ref;
        return ref;
    }
    throw py::type_error("an axis is \"X\", \"Y\", \"Z\", an axis feature, an edge or a face");
}

template <class T>
std::vector<T> listOf(const py::handle& value) {
    return py::isinstance<T>(value) ? std::vector<T>{value.cast<T>()} : value.cast<std::vector<T>>();
}

// Edges, faces and features to round or bevel, in any mix.
template <class Params>
void corners(const PyPart& part, const py::handle& value, Params& params) {
    const auto take = [&](const py::handle& item) {
        if (py::isinstance<PyEdge>(item)) {
            const auto e = item.cast<PyEdge>();
            sameDocument(part, e);
            params.edges.push_back(e.ref());
        } else if (py::isinstance<PyFace>(item)) {
            const auto f = item.cast<PyFace>();
            sameDocument(part, f);
            params.faces.push_back(f.ref);
        } else if (py::isinstance<PyFeature>(item)) {
            params.features.push_back(item.cast<PyFeature>().get().id);
        } else {
            throw py::type_error("edges, faces or features are needed");
        }
    };
    if (py::isinstance<PyEdge>(value) || py::isinstance<PyFace>(value) || py::isinstance<PyFeature>(value)) {
        take(value);
    } else {
        for (const py::handle item : value.cast<py::iterable>()) {
            take(item);
        }
    }
    if (params.edges.empty() && params.faces.empty() && params.features.empty()) {
        throw Error("There are no edges to work on.");
    }
}

// The keyword options both fillets share: a variable radius and setback corners.
void filletOptions(const PyPart& part, doc::FilletParams& p, const py::object& endRadius, const py::object& setback) {
    if (!endRadius.is_none()) {
        p.variable = true;
        p.endRadius = lengthOf(endRadius, part.get().units());
    }
    if (!setback.is_none()) {
        p.setback = true;
        p.setbackDistance = lengthOf(setback, part.get().units());
    }
}

std::vector<kernel::FaceRef> faceRefs(const PyPart& part, const py::handle& value) {
    std::vector<kernel::FaceRef> refs;
    for (const PyFace& f : listOf<PyFace>(value)) {
        sameDocument(part, f);
        refs.push_back(f.ref);
    }
    return refs;
}

std::vector<QUuid> featureIds(const py::handle& value) {
    std::vector<QUuid> ids;
    if (!value.is_none()) {
        for (const PyFeature& f : listOf<PyFeature>(value)) {
            ids.push_back(f.get().id);
        }
    }
    return ids;
}

std::vector<QUuid> bodyIds(const py::handle& value) {
    std::vector<QUuid> ids;
    if (!value.is_none()) {
        for (const PyBody& b : listOf<PyBody>(value)) {
            ids.push_back(b.get().id);
        }
    }
    return ids;
}

QUuid sketchId(const PyPart& part, const PySketch& s) {
    if (!(s.part == part)) {
        throw Error("The sketch belongs to another part.");
    }
    return s.get().id;
}

// The path of a sweep or pipe: a sketch of the part or one of its curves; nothing for others.
QUuid pathId(const PyPart& part, const py::handle& path) {
    if (py::isinstance<PySketch>(path)) {
        return sketchId(part, path.cast<PySketch>());
    }
    if (py::isinstance<PyFeature>(path)) {
        const auto f = path.cast<PyFeature>();
        if (f.part == part && f.get().type == FeatureType::Curve) {
            return f.id;
        }
        throw Error("A path is a sketch or a curve (helix, spiral, projected or intersection curve) of this part.");
    }
    return {};
}

std::vector<QUuid> railIds(const PyPart& part, const py::sequence& rails) {
    std::vector<QUuid> ids;
    for (const py::handle rail : rails) {
        ids.push_back(pathId(part, rail));
        if (ids.back().isNull()) {
            throw Error("A rail is a sketch or a curve (helix, spiral, projected or intersection curve) of this part.");
        }
    }
    return ids;
}

doc::Feature editFaces(const PyPart& part, doc::FaceEditKind kind, const py::object& faces) {
    doc::Feature f;
    f.type = FeatureType::FaceEdit;
    f.faceEdit.kind = kind;
    try {
        f.faceEdit.faces = faceRefs(part, faces);
    } catch (const py::cast_error&) {
        throw Error("Choose one or more faces of this part.");
    }
    return f;
}

doc::Feature surface(doc::SurfaceKind kind) {
    doc::Feature f;
    f.type = FeatureType::Surface;
    f.surface.kind = kind;
    return f;
}

void surfaceEdges(const PyPart& part, const py::handle& value, doc::SurfaceParams& params) {
    try {
        for (const auto& e : listOf<PyEdge>(value)) {
            sameDocument(part, e);
            params.edges.push_back(e.ref());
        }
    } catch (const py::cast_error&) {
        throw Error("Choose one or more model edges.");
    }
}

std::vector<kernel::FaceRef> surfaceFaces(const PyPart& part, const py::handle& value) {
    try {
        return faceRefs(part, value);
    } catch (const py::cast_error&) {
        throw Error("Choose one or more model faces.");
    }
}

QUuid surfaceBody(const PyPart& part, const PyBody& body) {
    if (!(part == body.part)) {
        throw Error("The body belongs to another part.");
    }
    return body.get().id;
}

PyFeature addCurve(const PyPart& part, doc::CurveParams p, const std::string& name) {
    doc::Feature f;
    f.type = FeatureType::Curve;
    f.curve = std::move(p);
    return add(part, std::move(f), name);
}

PySketch newSketch(const PyPart& part, const py::object& on, const std::string& name) {
    doc::Document& d = part.part();
    const doc::PlaneRef ref = planeRef(part, on);
    doc::SketchFeature s;
    QString why;
    doc::BuildState state;
    const doc::PartModel& model = d.model();
    for (const doc::Body& b : model.bodies) {
        state.bodies.push_back({b.id, b.feature, b.named});
    }
    state.planes = model.planes;
    const std::optional<gp_Ax3> plane = doc::resolvePlane(ref, state, &why);
    if (!plane) {
        fail(why);
    }
    s.plane = *plane;
    s.face = ref.face;
    s.onPlane = ref.feature;
    if (ref.face) {
        s.planeName = QStringLiteral("Face");
        const auto face = on.cast<PyFace>();
        if (const doc::Body* b = model.body(face.owner)) {
            s.planeName = QStringLiteral("Face of %1").arg(b->name);
        }
    } else if (const doc::Feature* f = model.feature(ref.feature)) {
        s.planeName = f->name;
    } else {
        s.planeName = QLatin1String(ref.standard == 0 ? "Front Plane" : ref.standard == 1 ? "Top Plane" : "Right Plane");
    }
    change(part, QStringLiteral("New Sketch"), [&](doc::PartModel& m) {
        ++m.sketchCount;
        s.name = name.empty() ? QStringLiteral("Sketch%1").arg(m.sketchCount) : q(name);
        doc::Feature entry;
        entry.id = s.id;
        entry.type = FeatureType::Sketch;
        insertFeature(m, entry);
        m.sketches.push_back(s);
    });
    return {part, s.id};
}

// --- Features -------------------------------------------------------------------------------------------

// part.emboss and part.engrave.
auto emboss(bool engrave) {
    return [engrave](const PyPart& part, const PySketch& sketch, const PyFace& face, const py::object& height,
                     const std::string& name) {
        sameDocument(part, face);
        doc::Feature f;
        f.type = FeatureType::Emboss;
        f.emboss.sketch = sketchId(part, sketch);
        f.emboss.face = face.ref;
        f.emboss.engrave = engrave;
        f.emboss.height = lengthOf(height, part.get().units());
        if (!(f.emboss.height > 0)) {
            throw Error(engrave ? "Give the engraving a depth above zero." : "Give the emboss a height above zero.");
        }
        return add(part, std::move(f), name);
    };
}

auto wall(bool web) {
    return [web](const PyPart& part, const PySketch& sketch, const py::object& thickness, const std::string& side,
                 bool normal, bool reverse, const py::object& draft, const std::string& name) {
        doc::Feature f;
        f.type = FeatureType::Rib;
        auto& p = f.rib;
        p.web = web;
        p.sketch = sketchId(part, sketch);
        p.thickness = lengthOf(thickness, part.get().units());
        p.normal = normal;
        p.reverse = reverse;
        p.draft = degreesOf(draft);
        if (side == "first") {
            p.side = kernel::RibSide::First;
        } else if (side == "second") {
            p.side = kernel::RibSide::Second;
        } else if (side != "both") {
            throw Error("Choose 'first', 'second' or 'both' for the thickness side.");
        }
        return add(part, std::move(f), name);
    };
}

// merge=False asks for a new body, and a cut makes none.
void cutOrBody(bool cut, bool merge) {
    if (cut && !merge) {
        throw Error("merge=False makes a new body, and a cut makes none: give one of the two.");
    }
}

PyFeature addPrimitive(const PyPart& part, doc::PrimitiveParams p, const py::object& on, const py::object& at,
                       const py::object& angle, bool reverse, bool cut, bool merge, const std::string& name) {
    if (!on.is_none()) {
        p.plane = planeRef(part, on);
    }
    if (!at.is_none()) {
        const auto xy = at.cast<std::vector<py::object>>();
        if (xy.size() != 2) {
            throw Error("Give the position as (x, y) on the plane.");
        }
        p.x = lengthOf(xy[0], part.get().units());
        p.y = lengthOf(xy[1], part.get().units());
    }
    p.angle = degreesOf(angle);
    p.reverse = reverse;
    cutOrBody(cut, merge);
    p.cut = cut;
    p.merge = merge;
    if (p.kind == doc::PrimitiveKind::Pipe) {
        p.followPath = on.is_none() && at.is_none() && p.angle == 0;
    }
    doc::Feature f;
    f.type = FeatureType::Primitive;
    f.primitive = std::move(p);
    return add(part, std::move(f), name);
}

doc::ThinParams thinOptions(const py::object& thickness, const std::string& side, bool cap, const Units& units) {
    doc::ThinParams p;
    if (thickness.is_none()) {
        if (cap || side != "both") {
            throw Error("Give a wall thickness with thin= before choosing sides or caps.");
        }
        return p;
    }
    p.enabled = true;
    p.thickness = lengthOf(thickness, units);
    p.capEnds = cap;
    if (side == "first") {
        p.side = doc::ThinSide::First;
    } else if (side == "second") {
        p.side = doc::ThinSide::Second;
    } else if (side != "both") {
        throw Error("Choose 'first', 'second' or 'both' for thin_side.");
    }
    return p;
}

PyFeature extrude(const PyPart& part, const PySketch& sketch, const py::object& depth, bool cut, bool midPlane,
                  bool reverse, const py::object& depth2, const py::object& draft, bool merge, const py::object& upTo,
                  const py::object& thin, const std::string& thinSide, bool capEnds, const std::string& name) {
    const Units u = part.get().units();
    doc::Feature f;
    f.type = FeatureType::Extrude;
    doc::ExtrudeParams& p = f.extrude;
    p.thin = thinOptions(thin, thinSide, capEnds, u);
    p.sketch = sketchId(part, sketch);
    cutOrBody(cut, merge);
    p.cut = cut;
    p.reverse = reverse;
    p.merge = merge;
    if (!upTo.is_none() && !depth.is_none()) {
        throw Error("Give a depth or up_to, not both: up_to says how far it goes.");
    }
    if (midPlane && (!upTo.is_none() || !depth2.is_none())) {
        throw Error("mid_plane spreads one depth over both sides: leave out up_to and depth2.");
    }
    if (!upTo.is_none()) {
        p.end = doc::EndCondition::UpToSurface;
        if (py::isinstance<PyFace>(upTo)) {
            const auto face = upTo.cast<PyFace>();
            sameDocument(part, face);
            p.upToFace = face.ref;
        } else {
            p.upToPlane = planeRef(part, upTo);
        }
    } else if (depth.is_none()) {
        if (!cut) {
            throw py::type_error("extrude() needs a depth or up_to");
        }
        if (midPlane) {
            throw Error("mid_plane needs a depth, which is centred on the sketch; without one a cut goes all the way "
                        "through on one side.");
        }
        p.end = doc::EndCondition::ThroughAll;
    } else {
        p.end = midPlane ? doc::EndCondition::MidPlane : doc::EndCondition::Blind;
        p.depth = lengthOf(depth, u);
    }
    if (!depth2.is_none()) {
        p.direction2 = true;
        p.depth2 = lengthOf(depth2, u);
    }
    if (!draft.is_none()) {
        p.draft = degreesOf(draft);
    }
    return add(part, std::move(f), name);
}

PyFeature revolve(const PyPart& part, const PySketch& sketch, const py::object& axis, const py::object& angle, bool cut,
                  bool midPlane, bool reverse, bool merge, const py::object& thin, const std::string& thinSide,
                  bool capEnds, const std::string& name) {
    doc::Feature f;
    f.type = FeatureType::Revolve;
    f.revolve.sketch = sketchId(part, sketch);
    f.revolve.thin = thinOptions(thin, thinSide, capEnds, part.get().units());
    if (py::isinstance<PyEntity>(axis)) {
        const auto line = axis.cast<PyEntity>();
        if (!(line.sketch.part == part) || line.sketch.id != f.revolve.sketch) {
            throw Error("That line is of another sketch: draw the axis in the sketch that is revolved, or give an edge or an axis.");
        }
        f.revolve.axis = line.id;
    } else if (!axis.is_none()) {
        f.revolve.axisRef = axisRef(part, axis);
    }
    f.revolve.angle = degreesOf(angle);
    cutOrBody(cut, merge);
    f.revolve.cut = cut;
    f.revolve.midPlane = midPlane;
    f.revolve.reverse = reverse;
    f.revolve.merge = merge;
    return add(part, std::move(f), name);
}

std::string noThread(const std::string& wanted) {
    return "There is no thread size '" + wanted +
           "': try \"M6\", \"M10x1.25\", \"1/4-20\", \"3/8-24 UNF\" or \"G1/4\".";
}

PyFeature hole(const PyPart& part, const py::object& face, const py::object& positions, const py::object& sketch,
               const std::string& kind, const py::object& size, const py::object& diameter, const py::object& depth, bool inch,
               const std::string& name) {
    const Units u = part.get().units();
    doc::Feature f;
    f.type = FeatureType::Hole;
    doc::HoleParams& p = f.hole;
    p.standard = inch ? doc::HoleStandard::Inch : doc::HoleStandard::Metric;
    if (kind == "simple") {
        p.type = doc::HoleType::Simple;
    } else if (kind == "counterbore") {
        p.type = doc::HoleType::Counterbore;
    } else if (kind == "countersink") {
        p.type = doc::HoleType::Countersink;
        p.countersinkAngle = doc::standardCountersinkAngle(p.standard);
    } else if (kind == "tapped") {
        p.type = doc::HoleType::Tapped;
    } else {
        throw Error("A hole is \"simple\", \"counterbore\", \"countersink\" or \"tapped\", not '" + kind + "'.");
    }
    if (size.is_none() && diameter.is_none()) {
        throw py::type_error("hole() needs a size (\"M6\") or a diameter");
    }
    if (kind == "simple" && !size.is_none() && !diameter.is_none()) {
        throw Error("A simple hole has one diameter: give a size or a diameter, not both.");
    }
    if (size.is_none() && inch) {
        throw Error("inch says which table a size is from: give a size, or leave it out.");
    }
    if (!sketch.is_none() && (!face.is_none() || !positions.is_none())) {
        throw Error("Give a face and positions, or a sketch with points, not both.");
    }
    if (!size.is_none()) {
        const std::string wanted = size.cast<std::string>();
        if (p.type == doc::HoleType::Tapped) {
            const auto named = doc::threadNamed(q(wanted));
            if (!named) {
                throw Error(noThread(wanted));
            }
            const doc::ThreadSpec* found = named->spec;
            p.standard = named->family == doc::ThreadFamily::UnifiedCoarse || named->family == doc::ThreadFamily::UnifiedFine
                             ? doc::HoleStandard::Inch
                             : doc::HoleStandard::Metric;
            p.thread = QString::fromUtf8(found->name);
            p.threadDiameter = found->major;
            p.threadPitch = found->pitch;
            p.diameter = found->tapDrill;
            p.threadThrough = depth.is_none();
        } else {
            const doc::ClearanceSize* found = doc::findClearance(p.standard, q(wanted));
            if (!found && !inch) { // "1/4" can only be the inch one
                found = doc::findClearance(doc::HoleStandard::Inch, q(wanted));
                if (found) {
                    p.standard = doc::HoleStandard::Inch;
                    p.countersinkAngle = doc::standardCountersinkAngle(p.standard);
                }
            }
            if (!found) {
                throw Error("There is no size '" + wanted + "' in the table: try \"M6\" or \"1/4\", or give a diameter.");
            }
            p.diameter = found->clearance;
            p.counterboreDiameter = found->counterbore;
            p.counterboreDepth = found->counterboreDepth;
            p.countersinkDiameter = found->countersink;
        }
    }
    if (!diameter.is_none()) {
        p.diameter = lengthOf(diameter, u);
    }
    p.throughAll = depth.is_none();
    if (!depth.is_none()) {
        p.depth = lengthOf(depth, u);
        p.threadDepth = std::max(0.8 * p.depth, std::min(p.depth, p.threadDiameter));
    }
    if (!sketch.is_none()) {
        p.sketch = sketchId(part, sketch.cast<PySketch>());
        return add(part, std::move(f), name);
    }
    if (face.is_none() || positions.is_none()) {
        throw py::type_error("hole() needs a face and positions, or a sketch");
    }
    const PySketch drawn = newSketch(part, face, {});
    try {
        std::vector<std::pair<double, double>> points;
        for (const py::handle at : positions.cast<py::iterable>()) {
            const auto v = at.cast<py::sequence>();
            if (v.size() != 2) {
                throw Error("A position needs two numbers: (x, y) on the face.");
            }
            points.emplace_back(lengthOf(v[0], u), lengthOf(v[1], u));
        }
        drawn.edit(QStringLiteral("Points"), [&points](::bl::sketch::Sketch& s) {
            for (const auto& [x, y] : points) {
                s.addPoint(x, y);
            }
        });
        p.sketch = drawn.id;
        return add(part, std::move(f), name);
    } catch (...) {
        // No hole: no sketch of it either.
        change(part, QStringLiteral("Delete"), [&drawn](doc::PartModel& m) {
            std::erase_if(m.features, [&drawn](const doc::Feature& x) { return x.id == drawn.id; });
            std::erase_if(m.sketches, [&drawn](const doc::SketchFeature& x) { return x.id == drawn.id; });
        });
        throw;
    }
}

// The copies a pattern leaves out, checked against how many places it has.
std::vector<int> skipped(const std::vector<int>& skip, int places) {
    for (const int n : skip) {
        if (n < 1 || n >= places) {
            throw Error("skip lists copy numbers, from 1 (the original is 0) to " + std::to_string(std::max(places - 1, 1)) +
                        "; " + std::to_string(n) + " is no copy of this pattern.");
        }
    }
    return skip;
}

void patternSource(const PyPart& /*part*/, const py::object& what, doc::PatternParams& p) {
    if (what.is_none()) {
        return; // every body
    }
    if (py::isinstance<PyBody>(what) ||
        (py::isinstance<py::sequence>(what) && py::len(what) > 0 && py::isinstance<PyBody>(what.cast<py::sequence>()[0]))) {
        p.bodies = bodyIds(what);
    } else {
        p.features = featureIds(what);
    }
    if (p.bodies.empty() && p.features.empty()) {
        throw Error("Choose what to copy."); // an empty list is not every body
    }
}

// --- Reading ----------------------------------------------------------------------------------------------

const char* typeName(FeatureType type) {
    switch (type) {
    case FeatureType::Import: return "import";
    case FeatureType::Sketch: return "sketch";
    case FeatureType::Extrude: return "extrude";
    case FeatureType::Revolve: return "revolve";
    case FeatureType::Fillet: return "fillet";
    case FeatureType::Chamfer: return "chamfer";
    case FeatureType::SheetMetal: return "sheet metal";
    case FeatureType::Weld: return "weld";
    case FeatureType::Plastic: return "plastic";
    case FeatureType::Primitive: return "primitive";
    case FeatureType::Rib: return "rib";
    case FeatureType::Dome: return "dome";
    case FeatureType::Joint: return "joint";
    case FeatureType::Dogbone: return "dogbone";
    case FeatureType::Curve: return "curve";
    case FeatureType::Thread: return "thread";
    case FeatureType::Emboss: return "emboss";
    case FeatureType::FaceEdit: return "face edit";
    case FeatureType::Shell: return "shell";
    case FeatureType::Draft: return "draft";
    case FeatureType::Plane: return "plane";
    case FeatureType::Mirror: return "mirror";
    case FeatureType::Pattern: return "pattern";
    case FeatureType::Hole: return "hole";
    case FeatureType::Surface: return "surface";
    case FeatureType::Sweep: return "sweep";
    case FeatureType::Loft: return "loft";
    case FeatureType::Axis: return "axis";
    case FeatureType::Point: return "point";
    case FeatureType::Combine: return "combine";
    case FeatureType::Move: return "move";
    case FeatureType::SplitBody: return "split_body";
    case FeatureType::SplitFace: return "split_faces";
    case FeatureType::Scale: return "scale";
    case FeatureType::Csys: return "coordinate system";
    case FeatureType::Board: return "board";
    case FeatureType::Openings: return "openings";
    case FeatureType::Route: return "route";
    case FeatureType::Fitting: return "fitting";
    case FeatureType::Connection: return "connection";
    case FeatureType::Unknown: return "unknown";
    }
    return "unknown";
}

const char* stateName(doc::FeatureState state) {
    switch (state) {
    case doc::FeatureState::Ok: return "ok";
    case doc::FeatureState::Warning: return "warning";
    case doc::FeatureState::Error: return "error";
    case doc::FeatureState::Suppressed: return "suppressed";
    case doc::FeatureState::RolledBack: return "rolled back";
    }
    return "ok";
}

template <class T, class Get>
std::vector<T> ofBodies(const PyPart& part, Get&& get) {
    std::vector<T> all;
    for (const doc::Body& b : part.part().model().bodies) {
        std::vector<T> some = get(b);
        all.insert(all.end(), std::make_move_iterator(some.begin()), std::make_move_iterator(some.end()));
    }
    return all;
}

std::vector<PyFace> partFaces(const PyPart& part, const ShapeFilter& filter) {
    return ofBodies<PyFace>(part, [&](const doc::Body& b) { return facesOf(part, b.id, b.named, {}, filter); });
}
std::vector<PyEdge> partEdges(const PyPart& part, const ShapeFilter& filter) {
    return ofBodies<PyEdge>(part, [&](const doc::Body& b) { return edgesOf(part, b.id, b.named, {}, filter); });
}

py::dict massProperties(const doc::PartModel& m, const std::vector<TopoDS_Shape>& shapes) {
    double volume = 0.0, area = 0.0, mass = 0.0;
    gp_XYZ moment, volumeMoment;
    std::vector<assembly::Weight> weights;
    for (const TopoDS_Shape& shape : shapes) {
        const kernel::MassProperties p = kernel::massProperties(shape, m.material.density);
        weights.push_back({p.mass, p.centre, assembly::tensorOf(p)});
        volume += p.volume;
        area += p.area;
        mass += p.mass;
        moment += p.centre.XYZ() * p.mass;
        volumeMoment += p.centre.XYZ() * p.volume;
    }
    py::dict d;
    d["volume"] = volume;
    d["area"] = area;
    d["mass"] = m.material.isSet() ? py::object(py::float_(mass)) : py::object(py::none());
    const gp_XYZ centre = mass > 0.0 ? moment / mass : volume > 0.0 ? volumeMoment / volume : gp_XYZ();
    d["center"] = tupleOf(centre);
    d["inertia"] = m.material.isSet() ? rowsOf(assembly::inertiaOf(weights, gp_Pnt(centre))) : py::object(py::none());
    return d;
}

py::tuple boundsOf(const std::vector<TopoDS_Shape>& shapes) {
    double box[6] = {1e300, 1e300, 1e300, -1e300, -1e300, -1e300};
    for (const TopoDS_Shape& s : shapes) {
        const std::array<double, 6> b = kernel::shapeBounds(s);
        for (int i = 0; i < 3; ++i) {
            box[i] = std::min(box[i], b[i]);
            box[i + 3] = std::max(box[i + 3], b[i + 3]);
        }
    }
    if (shapes.empty()) {
        throw Error("The part has no bodies.");
    }
    return py::make_tuple(py::make_tuple(box[0], box[1], box[2]), py::make_tuple(box[3], box[4], box[5]));
}

std::vector<TopoDS_Shape> shapesOf(const PyPart& part) {
    std::vector<TopoDS_Shape> shapes;
    for (const doc::Body& b : part.part().model().bodies) {
        shapes.push_back(b.shape);
    }
    return shapes;
}

std::vector<TopoDS_Shape> visibleShapesOf(const PyPart& part) {
    std::vector<TopoDS_Shape> shapes;
    for (const doc::Body& b : part.part().model().bodies) {
        if (b.visible) {
            shapes.push_back(b.shape);
        }
    }
    return shapes;
}

std::optional<QColor> colorFrom(const py::object& value) {
    if (value.is_none()) {
        return std::nullopt;
    }
    if (py::isinstance<py::str>(value)) {
        const QColor c(q(value.cast<std::string>()));
        if (c.isValid()) {
            return c;
        }
        throw Error("'" + value.cast<std::string>() + "' is not a colour: use \"#RRGGBB\" or a name.");
    }
    const auto v = value.cast<std::vector<double>>();
    if (v.size() != 3) {
        throw Error("A colour needs three numbers from 0 to 1.");
    }
    return QColor::fromRgbF(static_cast<float>(std::clamp(v[0], 0.0, 1.0)), static_cast<float>(std::clamp(v[1], 0.0, 1.0)),
                            static_cast<float>(std::clamp(v[2], 0.0, 1.0)));
}

py::object colorTo(const std::optional<QColor>& c) { return c ? py::object(py::str(u8(c->name()))) : py::object(py::none()); }

py::dict exportPart(const PyPart& part, const py::object& path, const std::string& quality, const py::object& tolerance, bool atOrigin) {
    const QString file = outputPath(path);
    const std::optional<kernel::ExportFormat> format = kernel::exportFormatFor(file.toStdWString());
    if (!format) {
        throw Error("The file name has to end in .step, .iges, .brep, .stl, .obj, .glb or .3mf.");
    }
    kernel::ExportOptions options = exportOptions(quality, tolerance, kernel::isMeshFormat(*format));
    options.atOrigin = atOrigin;
    const std::vector<kernel::ExportBody> bodies = doc::exportBodiesOf(part.part().model(), kernel::isMeshFormat(*format));
    if (bodies.empty()) {
        throw Error("The part has no visible bodies to export.");
    }
    const kernel::ExportResult r = kernel::exportBodies(bodies, file.toStdWString(), *format, options);
    if (!r.ok) {
        throw Error(r.error);
    }
    if (!r.warning.empty()) {
        warn(QString::fromStdString(r.warning));
    }
    return exported(file, r, atOrigin);
}

} // namespace

static doc::Feature splitFeature(const PyPart& p, const py::object& cutter, FeatureType type) {
    doc::Feature f;
    f.type = type;
    if (py::isinstance<PySketch>(cutter)) {
        f.split.sketch = sketchId(p, cutter.cast<PySketch>());
    } else {
        f.split.plane = planeRef(p, cutter);
    }
    return f;
}

void definePart(py::module_& m) {
    py::class_<PyBody>(m, "Body", "A solid or surface body of a part.")
        .def_property_readonly("profile", [](const PyBody& b) {
            const auto& stock = b.get().stock;
            return stock ? stock->section.name : std::string();
        }, "Member section name, empty for other bodies.")
        .def_property_readonly("length", [](const PyBody& b) -> py::object {
            const auto& stock = b.get().stock;
            if (stock) {
                return py::float_(stock->length);
            }
            return py::none();
        }, "Member cut length in mm, or None for other bodies.")
        .def_property_readonly("is_surface", [](const PyBody& b) { return b.get().isSurface(); },
                               "True for a sheet with area and no volume.")
        .def_property(
            "name", [](const PyBody& b) { return u8(b.get().name); },
            [](const PyBody& b, const std::string& name) {
                b.get();
                change(b.part, QStringLiteral("Rename Body"), [&](doc::PartModel& model) { model.body(b.id)->name = q(name); });
            })
        .def_property(
            "visible", [](const PyBody& b) { return b.get().visible; },
            [](const PyBody& b, bool on) {
                b.get();
                change(b.part, on ? QStringLiteral("Show Body") : QStringLiteral("Hide Body"),
                       [&](doc::PartModel& model) { model.body(b.id)->visible = on; });
            })
        .def_property(
            "color", [](const PyBody& b) { return colorTo(b.get().color); },
            [](const PyBody& b, const py::object& value) {
                b.get();
                const std::optional<QColor> c = colorFrom(value);
                change(b.part, QStringLiteral("Body Colour"), [&](doc::PartModel& model) { model.body(b.id)->color = c; });
            },
            "\"#RRGGBB\", (r, g, b) from 0 to 1, or None for the part's own.")
        .def_property_readonly("volume", [](const PyBody& b) { return kernel::shapeVolume(b.get().shape); }, "mm³")
        .def_property_readonly("area", [](const PyBody& b) { return kernel::shapeArea(b.get().shape); }, "mm²")
        .def_property_readonly("bounds", [](const PyBody& b) { return boundsOf({b.get().shape}); }, "((xmin, ymin, zmin), (xmax, ymax, zmax))")
        .def(
            "faces",
            [](const PyBody& b, const py::kwargs& kwargs) {
                return facesOf(b.part, b.id, b.get().named, {}, filterOf(kwargs, b.part.get().units()));
            },
            "Filters as for Part.faces().")
        .def(
            "edges",
            [](const PyBody& b, const py::kwargs& kwargs) {
                return edgesOf(b.part, b.id, b.get().named, {}, filterOf(kwargs, b.part.get().units()));
            },
            "Filters as for Part.edges().")
        .def("__eq__", [](const PyBody& a, const PyBody& b) { return a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyBody& b) { return qHash(b.id); })
        .def("__repr__", [](const PyBody& b) {
            return reprOf("Body", [&] { return "<Body " + u8(b.get().name) + ">"; });
        });

    const auto capOf = [](const char* cap) {
        return [cap](const PyFeature& f) {
            const std::string name = doc::namingKey(f.get().id) + "/" + cap;
            for (const PyFace& face : partFaces(f.part, {})) {
                const std::vector<std::string> names = face.body->namesOf(face.own);
                if (std::find(names.begin(), names.end(), name) != names.end()) {
                    return face;
                }
            }
            fail(QStringLiteral("%1 has no such face (any more).").arg(f.get().name));
        };
    };
    py::class_<PyFeature> featureClass(m, "Feature", "An entry of a part's history.");
    defineBoardReload(featureClass);
    featureClass
        .def_property(
            "name", [](const PyFeature& f) { return u8(f.part.part().model().featureName(f.get())); },
            [](const PyFeature& f, const std::string& name) {
                f.get();
                const QString wanted = q(name).trimmed();
                if (wanted.isEmpty()) {
                    throw Error("A feature needs a name.");
                }
                if (doc::featureNameTaken(f.part.part().model(), wanted, f.id)) {
                    fail(QStringLiteral("There already is a feature called \"%1\".").arg(wanted));
                }
                change(f.part, QStringLiteral("Rename"), [&](doc::PartModel& model) {
                    doc::Feature& x = *model.feature(f.id);
                    doc::renameInEquations(model, model.featureName(x), wanted);
                    if (doc::SketchFeature* s = model.sketch(f.id)) {
                        s->name = wanted;
                    } else {
                        x.name = wanted;
                    }
                });
            })
        .def_property_readonly("type", [](const PyFeature& f) {
            const auto& feature = f.get();
            if (feature.type == FeatureType::Rib && feature.rib.web) {
                return std::string("web");
            }
            if (feature.type == FeatureType::Curve) {
                static const char* const kinds[] = {"helix", "spiral", "projected curve", "intersection curve"};
                return std::string(kinds[static_cast<int>(feature.curve.kind)]);
            }
            if (feature.type == FeatureType::FaceEdit) {
                auto key = std::string(doc::faceEditKeys.at(static_cast<size_t>(feature.faceEdit.kind)));
                std::replace(key.begin(), key.end(), '-', '_');
                return key;
            }
            if (feature.type == FeatureType::SheetMetal) {
                return std::string(doc::sheetKeys.at(static_cast<size_t>(feature.sheet.kind)));
            }
            if (feature.type == FeatureType::Weld) {
                return std::string(doc::weldKeys.at(static_cast<size_t>(feature.weld.kind)));
            }
            if (feature.type == FeatureType::Plastic) {
                return std::string(doc::plasticKeys.at(static_cast<size_t>(feature.plastic.kind)));
            }
            if (feature.type == FeatureType::Primitive) {
                return u8(QString::fromLatin1(doc::primitiveNames.at(static_cast<size_t>(feature.primitive.kind))).toLower());
            }
            if (feature.type == FeatureType::Surface) {
                const auto kind = doc::surfaceNames.at(static_cast<size_t>(feature.surface.kind));
                return u8(QString::fromLatin1(kind).toLower()) + "_surface";
            }
            return std::string(typeName(feature.type));
        })
        .def_property_readonly("state", [](const PyFeature& f) { return std::string(stateName(f.get().state)); },
                               "\"ok\", \"warning\", \"error\", \"suppressed\" or \"rolled back\".")
        .def_property_readonly("message", [](const PyFeature& f) { return u8(f.get().message); }, "What is wrong, if something is.")
        .def_property(
            "suppressed", [](const PyFeature& f) { return f.get().suppressed; },
            [](const PyFeature& f, bool on) {
                f.get();
                change(f.part, on ? QStringLiteral("Suppress") : QStringLiteral("Unsuppress"),
                       [&](doc::PartModel& model) { model.feature(f.id)->suppressed = on; });
            })
        .def(
            "faces",
            [](const PyFeature& f, const py::kwargs& kwargs) {
                ShapeFilter filter = filterOf(kwargs, f.part.get().units());
                filter.madeBy = doc::namingKey(f.get().id);
                return partFaces(f.part, filter);
            },
            "The faces it made; filters as for Part.faces().")
        .def(
            "edges",
            [](const PyFeature& f, const py::kwargs& kwargs) {
                ShapeFilter filter = filterOf(kwargs, f.part.get().units());
                filter.madeBy = doc::namingKey(f.get().id);
                return partEdges(f.part, filter);
            },
            "The edges of the faces it made; filters as for Part.edges().")
        .def_property_readonly("end_cap", capOf("EndCap"), "The face at the far end of an extrude.")
        .def_property_readonly("start_cap", capOf("StartCap"), "The face an extrude starts with.")
        .def(
            "delete",
            [](const PyFeature& f) {
                f.get();
                change(f.part, QStringLiteral("Delete"), [&](doc::PartModel& model) {
                    const int index = model.featureIndex(f.id);
                    model.features.erase(model.features.begin() + index);
                    if (model.rollback > index) {
                        --model.rollback;
                    }
                    std::erase_if(model.sketches, [&](const doc::SketchFeature& s) { return s.id == f.id; });
                });
            },
            "Deletes it (a feature's sketches stay).")
        .def("__eq__", [](const PyFeature& a, const PyFeature& b) { return a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyFeature& f) { return qHash(f.id); })
        .def("__repr__", [](const PyFeature& f) {
            return reprOf("Feature", [&] { return "<Feature " + u8(f.part.part().model().featureName(f.get())) + ">"; });
        });

    using namespace py::literals;
    py::class_<PyPart, PyDocument> partClass(m, "Part", "A part document.");
    defineAnalysis(partClass);
    definePartReferences(partClass);
    defineConfigurations(partClass);
    defineAppearances(partClass);
    defineSheetMetal(partClass, &add);
    defineWeld(partClass, &add);
    definePlastic(partClass, &add);
    defineConnections(m, partClass, &add);
    defineBoardShape(partClass, &add);
    defineRoutes(partClass, featureClass);
    defineManufacturing(m, partClass);
    partClass
        .def("sketch", &newSketch, "on"_a = "Front", "name"_a = "",
             "A new sketch on \"Front\", \"Top\", \"Right\", a plane feature or a flat face.")
        .def(
            "box",
            [](const PyPart& part, const py::object& width, const py::object& depth, const py::object& height,
               const py::object& on, const py::object& at, const py::object& angle, bool reverse, bool cut,
               bool merge, const std::string& name) {
                doc::PrimitiveParams p;
                p.kind = doc::PrimitiveKind::Box;
                const Units u = part.get().units();
                p.width = lengthOf(width, u);
                p.depth = lengthOf(depth, u);
                p.height = lengthOf(height, u);
                return addPrimitive(part, p, on, at, angle, reverse, cut, merge, name);
            },
            "width"_a, "depth"_a, "height"_a, py::kw_only(), "on"_a = "Front", "at"_a = py::none(),
            "angle"_a = 0.0, "reverse"_a = false, "cut"_a = false, "merge"_a = true, "name"_a = "",
            "A box centred on its base. Give the centre as (x, y) on a plane or flat face. Turn by angle in degrees.")
        .def(
            "cylinder",
            [](const PyPart& part, const py::object& diameter, const py::object& height, const py::object& on,
               const py::object& at, const py::object& angle, bool reverse, bool cut, bool merge,
               const std::string& name) {
                doc::PrimitiveParams p;
                p.kind = doc::PrimitiveKind::Cylinder;
                const Units u = part.get().units();
                p.diameter = lengthOf(diameter, u);
                p.height = lengthOf(height, u);
                return addPrimitive(part, p, on, at, angle, reverse, cut, merge, name);
            },
            "diameter"_a, "height"_a, py::kw_only(), "on"_a = "Front", "at"_a = py::none(), "angle"_a = 0.0,
            "reverse"_a = false, "cut"_a = false, "merge"_a = true, "name"_a = "",
            "A cylinder from the base centre along the plane normal. Use reverse=True to go into a face.")
        .def(
            "sphere",
            [](const PyPart& part, const py::object& diameter, const py::object& on, const py::object& at,
               const py::object& angle, bool cut, bool merge, const std::string& name) {
                doc::PrimitiveParams p;
                p.kind = doc::PrimitiveKind::Sphere;
                const Units u = part.get().units();
                p.diameter = lengthOf(diameter, u);
                return addPrimitive(part, p, on, at, angle, false, cut, merge, name);
            },
            "diameter"_a, py::kw_only(), "on"_a = "Front", "at"_a = py::none(), "angle"_a = 0.0,
            "cut"_a = false, "merge"_a = true, "name"_a = "",
            "A sphere centred at (x, y) on a plane or flat face.")
        .def(
            "cone",
            [](const PyPart& part, const py::object& bottomDiameter, const py::object& height,
               const py::object& topDiameter, const py::object& on, const py::object& at,
               const py::object& angle, bool reverse, bool cut, bool merge, const std::string& name) {
                doc::PrimitiveParams p;
                p.kind = doc::PrimitiveKind::Cone;
                const Units u = part.get().units();
                p.bottomDiameter = lengthOf(bottomDiameter, u);
                p.height = lengthOf(height, u);
                p.topDiameter = lengthOf(topDiameter, u);
                return addPrimitive(part, p, on, at, angle, reverse, cut, merge, name);
            },
            "bottom_diameter"_a, "height"_a, "top_diameter"_a = 0.0, py::kw_only(), "on"_a = "Front",
            "at"_a = py::none(), "angle"_a = 0.0, "reverse"_a = false, "cut"_a = false, "merge"_a = true,
            "name"_a = "",
            "A cone from the base centre. Leave top_diameter at zero for a point.")
        .def(
            "torus",
            [](const PyPart& part, const py::object& ringDiameter, const py::object& tubeDiameter,
               const py::object& on, const py::object& at, const py::object& angle, bool cut, bool merge,
               const std::string& name) {
                doc::PrimitiveParams p;
                p.kind = doc::PrimitiveKind::Torus;
                const Units u = part.get().units();
                p.ringDiameter = lengthOf(ringDiameter, u);
                p.tubeDiameter = lengthOf(tubeDiameter, u);
                return addPrimitive(part, p, on, at, angle, false, cut, merge, name);
            },
            "ring_diameter"_a, "tube_diameter"_a, py::kw_only(), "on"_a = "Front", "at"_a = py::none(),
            "angle"_a = 0.0, "cut"_a = false, "merge"_a = true, "name"_a = "",
            "A torus centred on the plane. Measure ring_diameter through the centres of the tube.")
        .def(
            "spring",
            [](const PyPart& part, const py::object& coilDiameter, const py::object& wireDiameter,
               const py::object& pitch, double turns, bool leftHand, const py::object& on, const py::object& at,
               const py::object& angle, bool reverse, bool cut, bool merge, const std::string& name) {
                doc::PrimitiveParams p;
                p.kind = doc::PrimitiveKind::Spring;
                const Units u = part.get().units();
                p.coilDiameter = lengthOf(coilDiameter, u);
                p.wireDiameter = lengthOf(wireDiameter, u);
                p.pitch = lengthOf(pitch, u);
                p.turns = turns;
                p.leftHand = leftHand;
                return addPrimitive(part, p, on, at, angle, reverse, cut, merge, name);
            },
            "coil_diameter"_a, "wire_diameter"_a, "pitch"_a, "turns"_a, py::kw_only(), "left_hand"_a = false,
            "on"_a = "Front", "at"_a = py::none(), "angle"_a = 0.0, "reverse"_a = false, "cut"_a = false,
            "merge"_a = true, "name"_a = "",
            "A helical spring. Measure coil_diameter to the wire centre. Turns may be fractional.")
        .def(
            "pipe",
            [](const PyPart& part, const py::object& path, const py::object& outerDiameter,
               const py::object& wall, const py::object& on, const py::object& at, const py::object& angle,
               bool cut, bool merge, const std::string& name) {
                doc::PrimitiveParams p;
                p.kind = doc::PrimitiveKind::Pipe;
                const Units u = part.get().units();
                p.outerDiameter = lengthOf(outerDiameter, u);
                p.wall = lengthOf(wall, u);
                if (py::isinstance<PySketch>(path) || py::isinstance<PyFeature>(path)) {
                    p.path = pathId(part, path);
                } else {
                    for (const PyEdge& e : listOf<PyEdge>(path)) {
                        sameDocument(part, e);
                        p.edges.push_back(e.ref());
                    }
                }
                return addPrimitive(part, p, on, at, angle, false, cut, merge, name);
            },
            "path"_a, "outer_diameter"_a, "wall"_a = 0.0, py::kw_only(), "on"_a = py::none(),
            "at"_a = py::none(), "angle"_a = 0.0, "cut"_a = false, "merge"_a = true, "name"_a = "",
            "A pipe along a sketch, a curve (such as a helix), an edge or a chain of edges. Zero wall makes a rod. "
            "Give on or at to relocate its start.")
        .def(
            "helix",
            [](const PyPart& part, const PySketch& sketch, const py::object& pitch, const py::object& turns,
               const py::object& height, const py::object& taper, const py::object& startAngle, bool clockwise,
               bool reverse, const std::string& name) {
                doc::CurveParams p;
                p.kind = doc::CurveKind::Helix;
                p.sketch = sketchId(part, sketch);
                const Units u = part.get().units();
                if (pitch.is_none() + turns.is_none() + height.is_none() != 1) {
                    throw Error("Give two of pitch, turns and height: the third follows.");
                }
                if (height.is_none()) {
                    p.by = doc::HelixBy::PitchAndTurns;
                    p.pitch = lengthOf(pitch, u);
                    p.turns = turns.cast<double>();
                } else if (pitch.is_none()) {
                    p.by = doc::HelixBy::HeightAndTurns;
                    p.height = lengthOf(height, u);
                    p.turns = turns.cast<double>();
                } else {
                    p.by = doc::HelixBy::HeightAndPitch;
                    p.height = lengthOf(height, u);
                    p.pitch = lengthOf(pitch, u);
                }
                const kernel::HelixSizes s = p.sizes(); // the third one, as the panel shows it
                p.pitch = s.pitch;
                p.turns = s.turns;
                p.height = s.pitch * s.turns;
                p.taper = degreesOf(taper);
                p.startAngle = degreesOf(startAngle);
                p.clockwise = clockwise;
                p.reverse = reverse;
                return addCurve(part, std::move(p), name);
            },
            "sketch"_a, "pitch"_a = py::none(), "turns"_a = py::none(), "height"_a = py::none(), py::kw_only(),
            "taper"_a = 0.0, "start_angle"_a = 0.0, "clockwise"_a = false, "reverse"_a = false, "name"_a = "",
            "A helix starting on the one circle of the sketch and rising along its normal (below it with "
            "reverse=True). Give two of pitch, turns and height. taper in degrees widens it as it rises; "
            "start_angle turns its start round from the sketch's x axis; clockwise=True makes it left-handed. "
            "A path for sweeps and pipes.")
        .def(
            "spiral",
            [](const PyPart& part, const PySketch& sketch, const py::object& pitch, double turns,
               const py::object& startAngle, bool clockwise, const std::string& name) {
                doc::CurveParams p;
                p.kind = doc::CurveKind::Spiral;
                p.sketch = sketchId(part, sketch);
                p.pitch = lengthOf(pitch, part.get().units());
                p.turns = turns;
                p.startAngle = degreesOf(startAngle);
                p.clockwise = clockwise;
                return addCurve(part, std::move(p), name);
            },
            "sketch"_a, "pitch"_a, "turns"_a, py::kw_only(), "start_angle"_a = 0.0, "clockwise"_a = false, "name"_a = "",
            "A flat spiral in the sketch's plane starting on its one circle, each turn pitch further out "
            "(inwards for a negative pitch). A path for sweeps and pipes.")
        .def(
            "project_curve",
            [](const PyPart& part, const PySketch& sketch, const py::object& faces, const std::string& name) {
                doc::CurveParams p;
                p.kind = doc::CurveKind::Projected;
                p.sketch = sketchId(part, sketch);
                p.faces = faceRefs(part, faces);
                return addCurve(part, std::move(p), name);
            },
            "sketch"_a, "faces"_a, py::kw_only(), "name"_a = "",
            "The sketch's curves projected along its normal (both ways) onto a face or faces: curves lying on them.")
        .def(
            "intersection_curve",
            [](const PyPart& part, const py::object& faces, const py::object& other, const std::string& name) {
                doc::CurveParams p;
                p.kind = doc::CurveKind::Intersection;
                p.faces = faceRefs(part, faces);
                if (py::isinstance<py::str>(other) || py::isinstance<PyFeature>(other)) {
                    p.plane = planeRef(part, other);
                } else {
                    p.others = faceRefs(part, other);
                }
                return addCurve(part, std::move(p), name);
            },
            "faces"_a, "other"_a, py::kw_only(), "name"_a = "",
            "Where faces meet a plane (\"Front\", \"Top\", \"Right\" or a plane feature) or other faces: the curves along it.")
        .def(
            "thread",
            [](const PyPart& part, const PyFace& face, const py::object& size, const py::object& diameter,
               const py::object& pitch, const py::object& length, const py::object& offset,
               const py::object& clearance, bool leftHand, bool flip, const std::string& name) {
                sameDocument(part, face);
                const auto seat = kernel::threadSeat(face.own);
                if (!seat) {
                    throw Error("A thread goes on a cylindrical face: the side of a shaft or the wall of a hole.");
                }
                const Units u = part.get().units();
                doc::ThreadParams p;
                p.face = face.ref;
                p.flip = flip;
                p.leftHand = leftHand;
                if (!diameter.is_none() || !pitch.is_none()) {
                    if (diameter.is_none() || pitch.is_none() || !size.is_none()) {
                        throw Error("Give a size (\"M6x1\"), or a diameter and a pitch, not both.");
                    }
                    p.size.clear();
                    p.major = lengthOf(diameter, u);
                    p.pitch = lengthOf(pitch, u);
                } else {
                    const doc::ThreadSpec* spec = nullptr;
                    if (size.is_none()) {
                        spec = doc::nearestThreadSpec(doc::ThreadFamily::MetricCoarse, 2 * seat->radius, seat->internal);
                        if (!spec) {
                            throw Error("No metric thread suits this face's diameter: give a size, or a diameter and a pitch.");
                        }
                        p.family = doc::ThreadFamily::MetricCoarse;
                    } else {
                        const auto named = doc::threadNamed(q(size.cast<std::string>()));
                        if (!named) {
                            throw Error(noThread(size.cast<std::string>()));
                        }
                        p.family = named->family;
                        spec = named->spec;
                    }
                    p.size = QString::fromLatin1(spec->name);
                    p.major = spec->major;
                    p.pitch = spec->pitch;
                }
                if (!length.is_none()) {
                    p.fullLength = false;
                    p.length = lengthOf(length, u);
                }
                p.offset = lengthOf(offset, u);
                p.clearance = lengthOf(clearance, u);
                doc::Feature f;
                f.type = FeatureType::Thread;
                f.thread = std::move(p);
                return add(part, std::move(f), name);
            },
            "face"_a, "size"_a = py::none(), py::kw_only(), "diameter"_a = py::none(), "pitch"_a = py::none(),
            "length"_a = py::none(), "offset"_a = 0.0, "clearance"_a = 0.0, "left_hand"_a = false, "flip"_a = false,
            "name"_a = "",
            "A modelled thread on a shaft or in a hole: its cylindrical face. size is a standard one (\"M6\", "
            "\"M10x1.25\", \"1/4-20\", \"3/8-24 UNF\", \"G1/4\"), as for hole(); without it, the metric size that suits the face, "
            "or a custom diameter and pitch. It starts at one end of the face (the other with flip=True), offset from "
            "it, and runs its whole length or length: out of an end with nothing beyond it, and up to a shoulder, the "
            "floor of a hole or its own end elsewhere. clearance adds play for 3D printing.")
        .def("emboss", emboss(false), "sketch"_a, "face"_a, "height"_a = 1.0, py::kw_only(), "name"_a = "",
             "Raise a sketch's closed shapes and text from a face: a flat face parallel to the sketch, or a "
             "cylinder whose axis lies along the sketch plane, round which they wrap on the side the sketch's normal points to.")
        .def("engrave", emboss(true), "sketch"_a, "face"_a, "depth"_a = 0.5, py::kw_only(), "name"_a = "",
             "Cut a sketch's closed shapes and text into a face, flat or cylindrical, as for emboss.")
        .def("rib", wall(false), "sketch"_a, "thickness"_a, py::kw_only(), "side"_a = "both",
             "normal"_a = false, "reverse"_a = false, "draft"_a = 0.0, "name"_a = "",
             "Grow an open chain of lines or arcs to the body. Growth is to the right of the chord from "
             "start to end, or along the sketch normal with normal=True. Reverse flips growth. "
             "Use side='first', 'second' or 'both' (centred). Draft widens both sides towards the body in degrees.")
        .def("web", wall(true), "sketch"_a, "thickness"_a, py::kw_only(), "side"_a = "both",
             "normal"_a = false, "reverse"_a = false, "draft"_a = 0.0, "name"_a = "",
             "Bridge two walls with a rib. Put the open sketch ends on the walls. Growth stops at the floor "
             "or at the end of the shorter wall. The options are the same as for rib.")
        .def("dome", [](const PyPart& part, const py::object& faces, const py::object& height,
                        bool continuous, const std::string& name) {
            doc::Feature f;
            f.type = FeatureType::Dome;
            f.dome.faces = faceRefs(part, faces);
            f.dome.height = lengthOf(height, part.get().units());
            f.dome.continuous = continuous;
            return add(part, std::move(f), name);
        }, "faces"_a, "height"_a, py::kw_only(), "continuous"_a = false, "name"_a = "",
           "Raise an elliptical cap on one flat face or a list of faces. A negative height makes a dent. "
           "Use continuous=True for a smooth join to upright flat or cylindrical sides.")
        .def("joint", [](const PyPart& part, const PyBody& first, const PyBody& second, int fingers,
                         const py::object& clearance, bool flip, const std::string& name) {
            if (fingers < 2) {
                throw Error("A joint needs at least 2 fingers.");
            }
            doc::Feature f;
            f.type = FeatureType::Joint;
            f.joint.first = first.get().id;
            f.joint.second = second.get().id;
            f.joint.fingers = fingers;
            f.joint.clearance = lengthOf(clearance, part.get().units());
            if (f.joint.clearance < 0) {
                throw Error("The clearance cannot be negative.");
            }
            f.joint.flip = flip;
            return add(part, std::move(f), name);
        }, "first"_a, "second"_a, py::kw_only(), "fingers"_a = 5, "clearance"_a = 0.0, "flip"_a = false, "name"_a = "",
           "Join two plates that run into each other: where they overlap is cut into fingers that go to "
           "one plate and the other in turn. A finger joint at a corner; tabs and slots where one plate's "
           "edge runs into the other. The end fingers stay on the first plate (the second with flip=True). "
           "Each slot is `clearance` longer than its finger.")
        .def("dogbones", [](const PyPart& part, const py::object& faces, const py::object& toolDiameter,
                            const std::string& name) {
            doc::Feature f;
            f.type = FeatureType::Dogbone;
            f.dogbone.faces = faceRefs(part, faces);
            f.dogbone.toolDiameter = lengthOf(toolDiameter, part.get().units());
            if (!(f.dogbone.toolDiameter > 0)) {
                throw Error("The tool diameter must be more than 0.");
            }
            return add(part, std::move(f), name);
        }, "faces"_a, "tool_diameter"_a, py::kw_only(), "name"_a = "",
           "Relieve the inside corners a round milling tool leaves rounded: every inside corner of the face's "
           "body that runs square to the face (the side the tool comes from) gets a hole of the tool's "
           "diameter through it, so square-cornered parts fit.")
        .def("extrude", &extrude, "sketch"_a, "depth"_a = py::none(), py::kw_only(), "cut"_a = false, "mid_plane"_a = false,
             "reverse"_a = false, "depth2"_a = py::none(), "draft"_a = py::none(), "merge"_a = true, "up_to"_a = py::none(),
             "thin"_a = py::none(), "thin_side"_a = "both", "cap_ends"_a = false, "name"_a = "",
             "Extrudes a sketch. Use depth2 for the other direction or up_to for a face or plane. "
             "Set thin to the total wall thickness. thin_side='both' centres it, 'first' grows right along "
             "an open chain or outside a loop, 'second' grows left or inside. cap_ends closes both ends "
             "of a closed profile with the same thickness.")
        .def(
            "cut",
            [](const PyPart& p, const PySketch& s, const py::object& depth, bool reverse, bool midPlane, const py::object& upTo,
               const py::object& thin, const std::string& thinSide, bool capEnds, const std::string& name) {
                return extrude(p, s, depth, true, midPlane, reverse, py::none(), py::none(), true, upTo,
                               thin, thinSide, capEnds, name);
            },
            "sketch"_a, "depth"_a = py::none(), py::kw_only(), "reverse"_a = false, "mid_plane"_a = false, "up_to"_a = py::none(),
            "thin"_a = py::none(), "thin_side"_a = "both", "cap_ends"_a = false, "name"_a = "",
            "Cuts through everything unless given a depth or limit. Use thin, thin_side and cap_ends as in extrude.")
        .def("revolve", &revolve, "sketch"_a, "axis"_a = py::none(), "angle"_a = 360.0, py::kw_only(), "cut"_a = false,
             "mid_plane"_a = false, "reverse"_a = false, "merge"_a = true, "thin"_a = py::none(),
             "thin_side"_a = "both", "cap_ends"_a = false, "name"_a = "",
             "Turns a sketch about a line, axis or edge. Defaults to the first construction line. "
             "Use thin and thin_side as in extrude. cap_ends closes both ends of a partial turn of a closed loop.")
        .def("planar_surface", [](const PyPart& part, const py::object& boundary, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Planar);
            if (py::isinstance<PySketch>(boundary)) {
                f.surface.sketches = {sketchId(part, boundary.cast<PySketch>())};
            } else {
                surfaceEdges(part, boundary, f.surface);
            }
            return add(part, std::move(f), name);
        }, "boundary"_a, py::kw_only(), "name"_a = "",
           "Make a planar surface from a closed sketch or a loop of model edges.")
        .def("extruded_surface", [](const PyPart& part, const PySketch& sketch, const py::object& depth,
                                    const py::object& depth2, bool reverse, const py::object& upTo,
                                    const std::string& name) {
            auto f = surface(doc::SurfaceKind::Extruded);
            auto& p = f.surface;
            p.sketches = {sketchId(part, sketch)};
            if (depth.is_none() == upTo.is_none()) {
                throw Error("Give either a depth or an end face.");
            }
            if (!depth.is_none()) {
                p.length = lengthOf(depth, part.get().units());
            } else {
                p.faces = surfaceFaces(part, upTo);
                if (p.faces.size() != 1) {
                    throw Error("Choose one end face.");
                }
            }
            p.back = lengthOf(depth2, part.get().units());
            p.reverse = reverse;
            return add(part, std::move(f), name);
        }, "sketch"_a, "depth"_a = py::none(), py::kw_only(), "depth2"_a = 0.0, "reverse"_a = false,
           "up_to"_a = py::none(), "name"_a = "",
           "Extrude an open or closed chain by depth or up to a face. depth2 extends the opposite side.")
        .def("revolved_surface", [](const PyPart& part, const PySketch& sketch, const py::object& axis,
                                    const py::object& angle, bool reverse, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Revolved);
            auto& p = f.surface;
            p.sketches = {sketchId(part, sketch)};
            if (py::isinstance<PyEntity>(axis)) {
                const auto e = axis.cast<PyEntity>();
                if (sketchId(part, e.sketch) != sketch.id) {
                    throw Error("Choose a line of the profile sketch.");
                }
                p.line = e.id;
            } else if (!axis.is_none()) {
                p.axis = axisRef(part, axis);
            }
            p.angle = degreesOf(angle);
            p.reverse = reverse;
            return add(part, std::move(f), name);
        }, "sketch"_a, "axis"_a = py::none(), "angle"_a = 360.0, py::kw_only(), "reverse"_a = false, "name"_a = "",
           "Revolve a sketch about a line or axis, by default the sketch centreline. The angle is in degrees.")
        .def("swept_surface", [](const PyPart& part, const PySketch& profile, const py::object& path,
                                 bool keepNormal, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Swept);
            f.surface.sketches = {sketchId(part, profile)};
            if (const auto id = pathId(part, path); !id.isNull()) {
                f.surface.sketches.push_back(id);
            } else {
                surfaceEdges(part, path, f.surface);
            }
            f.surface.keepNormal = keepNormal;
            return add(part, std::move(f), name);
        }, "profile"_a, "path"_a, py::kw_only(), "keep_normal"_a = false, "name"_a = "",
           "Sweep a profile sketch along a sketch, a curve or joined model edges. keep_normal fixes its orientation.")
        .def("lofted_surface", [](const PyPart& part, const py::sequence& profiles, const py::sequence& rails, bool ruled,
                                 const std::string& name) {
            auto f = surface(doc::SurfaceKind::Lofted);
            f.surface.rails = railIds(part, rails);
            for (const auto& item : profiles) {
                if (py::isinstance<PySketch>(item) && f.surface.edges.empty()) {
                    f.surface.sketches.push_back(sketchId(part, item.cast<PySketch>()));
                } else if (py::isinstance<PyEdge>(item) && f.surface.sketches.empty()) {
                    surfaceEdges(part, item, f.surface);
                } else {
                    throw Error("Choose a list of sketches or a list of edges.");
                }
            }
            f.surface.ruled = ruled;
            return add(part, std::move(f), name);
        }, "profiles"_a, py::kw_only(), "rails"_a = py::tuple(), "ruled"_a = false, "name"_a = "",
           "Loft a sheet through sketches or model edges in order. Use ruled=True for straight spans. Between the "
           "profiles the sheet follows the rails: sketches or curves that touch every one.")
        .def("offset_surface", [](const PyPart& part, const py::object& faces, const py::object& distance,
                                  bool reverse, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Offset);
            f.surface.faces = surfaceFaces(part, faces);
            f.surface.length = lengthOf(distance, part.get().units());
            f.surface.reverse = reverse;
            return add(part, std::move(f), name);
        }, "faces"_a, "distance"_a = 0.0, py::kw_only(), "reverse"_a = false, "name"_a = "",
           "Copy one or more faces at a signed distance along their normals. Zero makes an independent copy.")
        .def("ruled_surface", [](const PyPart& part, const py::object& edges, const py::object& length,
                                 const py::object& direction, const py::object& face, bool tangent,
                                 bool reverse, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Ruled);
            auto& p = f.surface;
            surfaceEdges(part, edges, p);
            p.length = lengthOf(length, part.get().units());
            p.reverse = reverse;
            if (!face.is_none()) {
                p.faces = surfaceFaces(part, face);
                if (p.faces.size() != 1 || !direction.is_none()) {
                    throw Error("Choose one support face or a direction.");
                }
                p.ruling = tangent ? doc::Ruling::Tangent : doc::Ruling::Normal;
            } else if (tangent) {
                throw Error("Choose a support face for tangency.");
            } else if (!direction.is_none()) {
                p.axis = axisRef(part, direction);
            }
            return add(part, std::move(f), name);
        }, "edges"_a, "length"_a, py::kw_only(), "direction"_a = py::none(), "face"_a = py::none(),
           "tangent"_a = false, "reverse"_a = false, "name"_a = "",
           "Extend edges along a direction (default Z) or normal to a face. Use tangent=True along the face.")
        .def("boundary_surface", [](const PyPart& part, const py::sequence& curves,
                                    const py::object& tangent, const std::string& ends, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Boundary);
            if (ends != "nearest" && ends != "same" && ends != "opposite") {
                throw Error("ends is \"nearest\", \"same\" or \"opposite\", not '" + ends + "'.");
            }
            f.surface.ends = ends == "same" ? doc::RailEnds::Same : ends == "opposite" ? doc::RailEnds::Opposite : doc::RailEnds::Nearest;
            for (const auto& item : curves) {
                if (py::isinstance<PySketch>(item)) {
                    f.surface.sketches.push_back(sketchId(part, item.cast<PySketch>()));
                } else {
                    surfaceEdges(part, item, f.surface);
                }
            }
            if (!tangent.is_none()) {
                f.surface.faces = surfaceFaces(part, tangent);
            }
            return add(part, std::move(f), name);
        }, "curves"_a, py::kw_only(), "tangent"_a = py::none(), "ends"_a = "nearest", "name"_a = "",
           "Span two rails or a loop of two to four curves from sketches or edges. Pass adjacent faces for tangency. Two open "
           "rails are joined at the ends that are nearest, which a change of size can swap: ends=\"same\" joins start to start and "
           "\"opposite\" start to end, by the way they were drawn, whatever the sizes.")
        .def("patch_surface", [](const PyPart& part, const py::object& edges, const py::object& tangent,
                                 const py::sequence& points, const py::sequence& guides, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Patch);
            auto& p = f.surface;
            surfaceEdges(part, edges, p);
            if (!tangent.is_none()) {
                p.faces = surfaceFaces(part, tangent);
            }
            for (const auto& item : points) {
                auto& point = p.points.emplace_back();
                if (py::isinstance<PyFeature>(item)) {
                    const auto ref = item.cast<PyFeature>();
                    if (!(ref.part == part) || ref.get().type != FeatureType::Point) {
                        throw Error("Choose a reference point of this part.");
                    }
                    point.kind = doc::PointKind::Reference;
                    point.ref.feature = ref.id;
                } else {
                    const auto at = pointOf(item);
                    point.x = at.X();
                    point.y = at.Y();
                    point.z = at.Z();
                }
            }
            for (const auto& item : guides) {
                if (!py::isinstance<PySketch>(item)) {
                    throw Error("Choose sketches for the guide curves.");
                }
                p.sketches.push_back(sketchId(part, item.cast<PySketch>()));
            }
            return add(part, std::move(f), name);
        }, "edges"_a, py::kw_only(), "tangent"_a = py::none(), "points"_a = py::tuple(),
           "guides"_a = py::tuple(), "name"_a = "",
           "Fill a loop of edges. Supply tangent faces, points (XYZ triples in mm or reference points) and guide sketches.")
        .def("knit_surface", [](const PyPart& part, const py::sequence& bodies, const py::object& tolerance,
                                bool solid, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Knit);
            for (const auto& item : bodies) {
                if (!py::isinstance<PyBody>(item)) {
                    throw Error("Choose surface bodies to join.");
                }
                const auto id = surfaceBody(part, item.cast<PyBody>());
                auto& ids = f.surface.bodies;
                if (std::find(ids.begin(), ids.end(), id) != ids.end()) {
                    throw Error("Choose each sheet only once.");
                }
                ids.push_back(id);
            }
            f.surface.solid = solid;
            f.surface.tolerance = lengthOf(tolerance, part.get().units());
            return add(part, std::move(f), name);
        }, "bodies"_a, py::kw_only(), "tolerance"_a = 0.001, "solid"_a = false, "name"_a = "",
           "Join sheets that meet within the gap tolerance. Use solid=True to require a closed solid.")
        .def("trim_surface", [](const PyPart& part, const PyBody& body, const py::object& cutter,
                                const std::vector<int>& pieces, bool remove, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Trim);
            auto& p = f.surface;
            p.bodies = {surfaceBody(part, body)};
            if (py::isinstance<PySketch>(cutter)) {
                p.sketches = {sketchId(part, cutter.cast<PySketch>())};
            } else if (py::isinstance<PyBody>(cutter)) {
                p.cutter = surfaceBody(part, cutter.cast<PyBody>());
            } else {
                p.plane = planeRef(part, cutter);
            }
            p.pieces = pieces;
            p.remove = remove;
            return add(part, std::move(f), name);
        }, "body"_a, "cutter"_a, "pieces"_a = std::vector<int>{1}, py::kw_only(), "remove"_a = false, "name"_a = "",
           "Trim a sheet with a plane, sketch or body. Keep numbered pieces (from 1) or remove them. "
           "Plane cuts count from the negative side, sketch cuts along sketch X then Y, body cuts along Z then X and Y.")
        .def("untrim_surface", [](const PyPart& part, const PyFace& face, bool holesOnly, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Untrim);
            sameDocument(part, face);
            f.surface.faces = {face.ref};
            f.surface.holesOnly = holesOnly;
            return add(part, std::move(f), name);
        }, "face"_a, py::kw_only(), "holes_only"_a = false, "name"_a = "",
           "Restore the face bounds or just fill inner holes. A face of a solid makes a new sheet.")
        .def("extend_surface", [](const PyPart& part, const py::object& edges, const py::object& distance,
                                  bool linear, const std::string& name) {
            auto f = surface(doc::SurfaceKind::Extend);
            surfaceEdges(part, edges, f.surface);
            f.surface.length = lengthOf(distance, part.get().units());
            f.surface.linear = linear;
            return add(part, std::move(f), name);
        }, "edges"_a, "distance"_a, py::kw_only(), "linear"_a = false, "name"_a = "",
           "Extend free edges of one sheet along its surface or in straight tangent lines.")
        .def("thicken_surface", [](const PyPart& part, const PyBody& body, const py::object& thickness,
                                   bool reverse, bool both, bool merge, bool cut, const std::string& name) {
            if (merge && cut) {
                throw Error("Give merge or cut, not both.");
            }
            auto f = surface(doc::SurfaceKind::Thicken);
            auto& p = f.surface;
            p.bodies = {surfaceBody(part, body)};
            p.length = lengthOf(thickness, part.get().units());
            p.reverse = reverse;
            p.both = both;
            p.merge = merge;
            p.cut = cut;
            return add(part, std::move(f), name);
        }, "body"_a, "thickness"_a, py::kw_only(), "reverse"_a = false, "both"_a = false,
           "merge"_a = false, "cut"_a = false, "name"_a = "",
           "Turn a sheet into a solid. Reverse the side or split the total thickness equally on both sides. "
           "By default make a new body. Use merge or cut to change the solids it touches.")
        .def(
            "sweep",
            [](const PyPart& p, const PySketch& profile, const py::object& path, bool cut, bool keepNormal, bool merge,
               const std::string& name) {
                const QUuid along = pathId(p, path);
                if (along.isNull()) {
                    throw Error("A path is a sketch or a curve (helix, spiral, projected or intersection curve) of this part.");
                }
                cutOrBody(cut, merge);
                doc::Feature f;
                f.type = FeatureType::Sweep;
                f.sweep = {sketchId(p, profile), along, keepNormal, cut, merge};
                return add(p, std::move(f), name);
            },
            "profile"_a, "path"_a, py::kw_only(), "cut"_a = false, "keep_normal"_a = false, "merge"_a = true, "name"_a = "",
            "Sweeps the closed contours of the profile sketch along a path: a sketch, or a curve such as a helix. The profile "
             "turns with the path, about the axis of a helix, and meets in a mitre at corners; keep_normal=True keeps it as it "
             "was drawn.")
        .def(
            "loft",
            [](const PyPart& p, const std::vector<PySketch>& profiles, const py::sequence& rails, bool cut, bool ruled, bool merge,
               const std::string& name) {
                cutOrBody(cut, merge);
                doc::Feature f;
                f.type = FeatureType::Loft;
                f.loft.rails = railIds(p, rails);
                for (const PySketch& s : profiles) {
                    f.loft.profiles.push_back(sketchId(p, s));
                }
                f.loft.cut = cut;
                f.loft.ruled = ruled;
                f.loft.merge = merge;
                return add(p, std::move(f), name);
            },
            "profiles"_a, py::kw_only(), "rails"_a = py::tuple(), "cut"_a = false, "ruled"_a = false, "merge"_a = true,
            "name"_a = "",
            "A solid through the closed contours of the sketches in order, with smooth sides or, with ruled, flat ones. "
            "Between them the sides follow the rails: sketches or curves that touch every profile.")
        .def(
            "fillet",
            [](const PyPart& p, const py::object& what, const py::object& radius, const py::object& endRadius,
               const py::object& setback, const std::string& name) {
                doc::Feature f;
                f.type = FeatureType::Fillet;
                corners(p, what, f.fillet);
                f.fillet.radius = lengthOf(radius, p.get().units());
                filletOptions(p, f.fillet, endRadius, setback);
                return add(p, std::move(f), name);
            },
            "edges"_a, "radius"_a, py::kw_only(), "end_radius"_a = py::none(), "setback"_a = py::none(),
            "name"_a = "",
            "Rounds edges, all edges of faces, or of what features made. With end_radius the radius goes "
            "from radius at the start of each chain of edges to end_radius at its end, slowly at first and at last. "
            "With setback, each corner where three or more of the edges meet is cut back that far from its vertex and "
            "closed by one smooth patch.")
        .def(
            "face_fillet",
            [](const PyPart& p, const py::object& faces1, const py::object& faces2, const py::object& radius,
               const py::object& endRadius, const py::object& setback, const std::string& name) {
                doc::Feature f;
                f.type = FeatureType::Fillet;
                f.fillet.faceSet1 = faceRefs(p, faces1);
                f.fillet.faceSet2 = faceRefs(p, faces2);
                if (f.fillet.faceSet1.empty() || f.fillet.faceSet2.empty()) {
                    throw Error("Give faces on both sides.");
                }
                f.fillet.radius = lengthOf(radius, p.get().units());
                filletOptions(p, f.fillet, endRadius, setback);
                return add(p, std::move(f), name);
            },
            "faces1"_a, "faces2"_a, "radius"_a, py::kw_only(), "end_radius"_a = py::none(),
            "setback"_a = py::none(), "name"_a = "",
            "Rounds where faces of the first set meet faces of the second (a face or a list on each side).")
        .def(
            "chamfer",
            [](const PyPart& p, const py::object& what, const py::object& distance, const py::object& distance2,
               const py::object& angle, bool flip, const std::string& name) {
                const Units u = p.get().units();
                doc::Feature f;
                f.type = FeatureType::Chamfer;
                if (!distance2.is_none() && !angle.is_none()) {
                    throw Error("Give a chamfer a second distance or an angle, not both.");
                }
                if (flip && distance2.is_none() && angle.is_none()) {
                    throw Error("flip swaps the two sides of a chamfer: give distance2 or angle with it.");
                }
                corners(p, what, f.chamfer);
                f.chamfer.distance = lengthOf(distance, u);
                f.chamfer.flip = flip;
                if (!distance2.is_none()) {
                    f.chamfer.type = doc::ChamferType::TwoDistances;
                    f.chamfer.distance2 = lengthOf(distance2, u);
                } else if (!angle.is_none()) {
                    f.chamfer.type = doc::ChamferType::AngleDistance;
                    f.chamfer.angle = degreesOf(angle);
                }
                return add(p, std::move(f), name);
            },
            "edges"_a, "distance"_a, "distance2"_a = py::none(), "angle"_a = py::none(), py::kw_only(), "flip"_a = false,
            "name"_a = "",
            "Bevels edges, all edges of faces, or of what features made. With one distance both sides are cut back as "
            "far. With distance2 the second face is cut back by it, and with angle (degrees, measured from the first "
            "face) by what the angle makes. The first face is the flat one where the other is not, and otherwise the one "
            "that most of the edges given run round (give a face instead of its edges to choose it); flip=True swaps "
            "the two.")
        .def("push_pull", [](const PyPart& part, const py::object& face, const py::object& distance,
                             bool tangent, const std::string& name) {
            auto f = editFaces(part, doc::FaceEditKind::Push, face);
            f.faceEdit.tangent = tangent;
            f.faceEdit.distance = lengthOf(distance, part.get().units());
            return add(part, std::move(f), name);
        }, "face"_a, "distance"_a, py::kw_only(), "tangent"_a = true, "name"_a = "",
           "Move a planar face along its normal. Positive extends the solid, negative shortens it. Rounds that run "
           "smoothly into the face go with it; tangent=False moves the face alone.")
        .def("offset_faces", [](const PyPart& part, const py::object& faces, const py::object& distance,
                                const std::string& name) {
            auto f = editFaces(part, doc::FaceEditKind::Offset, faces);
            f.faceEdit.distance = lengthOf(distance, part.get().units());
            return add(part, std::move(f), name);
        }, "faces"_a, "distance"_a, py::kw_only(), "name"_a = "",
           "Offset faces along their outward normals. A positive offset shrinks a bore.")
        .def("move_faces", [](const PyPart& part, const py::object& faces, const py::sequence& by,
                              const py::object& axis, const py::object& angle, const std::string& name) {
            auto f = editFaces(part, doc::FaceEditKind::Move, faces);
            if (by.size() != 3) {
                throw Error("Enter three distances for the move.");
            }
            auto& p = f.faceEdit;
            p.dx = lengthOf(by[0], part.get().units());
            p.dy = lengthOf(by[1], part.get().units());
            p.dz = lengthOf(by[2], part.get().units());
            p.axis = axisRef(part, axis);
            p.angle = degreesOf(angle);
            return add(part, std::move(f), name);
        }, "faces"_a, "by"_a = py::make_tuple(0, 0, 0), py::kw_only(), "axis"_a = "Z", "angle"_a = 0.,
           "name"_a = "", "Turn faces about the given axis in degrees, then translate by (dx, dy, dz).")
        .def("replace_face", [](const PyPart& part, const py::object& faces, const py::object& target,
                                const std::string& name) {
            auto f = editFaces(part, doc::FaceEditKind::Replace, faces);
            if (py::isinstance<PyBody>(target)) {
                const auto body = target.cast<PyBody>();
                if (!(part == body.part)) {
                    throw Error("Choose a surface of this part.");
                }
                f.faceEdit.surface = body.get().id;
            } else if (py::isinstance<PyFace>(target)) {
                const auto face = target.cast<PyFace>();
                sameDocument(part, face);
                f.faceEdit.plane.face = face.ref;
            } else {
                f.faceEdit.plane = planeRef(part, target);
            }
            return add(part, std::move(f), name);
        }, "faces"_a, "target"_a, py::kw_only(), "name"_a = "",
           "Extend or trim the neighbouring faces to another face, plane or single-face surface body.")
        .def("delete_faces", [](const PyPart& part, const py::object& faces, bool heal, const std::string& name) {
            auto f = editFaces(part, doc::FaceEditKind::Delete, faces);
            f.faceEdit.heal = heal;
            return add(part, std::move(f), name);
        }, "faces"_a, py::kw_only(), "heal"_a = true, "name"_a = "",
           "Remove a detail and heal its neighbours. Use heal=False to leave an open surface body.")
        .def(
            "shell",
            [](const PyPart& p, const py::object& faces, const py::object& thickness, bool outward, const std::string& name) {
                doc::Feature f;
                f.type = FeatureType::Shell;
                f.shell.faces = faceRefs(p, faces);
                f.shell.thickness = lengthOf(thickness, p.get().units());
                f.shell.outward = outward;
                return add(p, std::move(f), name);
            },
            "open_faces"_a, "thickness"_a, py::kw_only(), "outward"_a = false, "name"_a = "", "Hollows the body, open at the faces given.")
        .def(
            "draft",
            [](const PyPart& p, const py::object& faces, const PyFace& neutral, const py::object& angle, bool reverse,
               const std::string& name) {
                doc::Feature f;
                f.type = FeatureType::Draft;
                f.draft.faces = faceRefs(p, faces);
                f.draft.neutral = neutral.ref;
                f.draft.angle = degreesOf(angle);
                f.draft.reverse = reverse;
                return add(p, std::move(f), name);
            },
            "faces"_a, "neutral"_a, "angle"_a, py::kw_only(), "reverse"_a = false, "name"_a = "",
            "Tilts faces about where they meet the neutral face.")
        .def("hole", &hole, "face"_a = py::none(), "positions"_a = py::none(), py::kw_only(), "sketch"_a = py::none(),
             "kind"_a = "simple", "size"_a = py::none(), "diameter"_a = py::none(), "depth"_a = py::none(), "inch"_a = false,
             "name"_a = "",
             "Holes at positions (x, y) on a face, or at the points of a sketch. `kind`: \"simple\", \"counterbore\", "
             "\"countersink\" or \"tapped\"; `size`: \"M6\", \"1/4\" ..., and for a tapped hole also \"M10x1.25\", "
             "\"3/8-24 UNF\" or \"G1/4\" (a pipe port); `diameter`: of a simple hole without a size, and with a size of "
             "the hole below a counterbore or countersink or before tapping, where it is not to be the table's; through "
             "everything without a depth. Circles in a sketch that has points are not drilled.")
        .def(
            "pattern",
            [](const PyPart& part, const py::object& what, const py::object& path, const py::object& fill,
               const py::object& count, const py::object& spacing, bool turn, bool reverse,
               const std::string& layout, const py::object& angle, const py::object& margin,
               const std::vector<int>& skip, bool merge, const std::string& name) {
                if (path.is_none() == fill.is_none()) {
                    throw Error("Choose either a path or a fill boundary.");
                }
                doc::Feature f;
                f.type = FeatureType::Pattern;
                auto& p = f.pattern;
                try {
                    patternSource(part, what, p);
                } catch (const py::cast_error&) {
                    throw Error("Choose a feature, a body or a list of the same kind.");
                }
                if (!path.is_none() && (layout != "square" || !angle.is_none() || !margin.is_none())) {
                    throw Error("layout, angle and margin are for filling a face or sketch, not for a path.");
                }
                if (!fill.is_none() && (turn || reverse)) {
                    throw Error("turn and reverse are for a path, not for filling a face or sketch.");
                }
                p.merge = merge;
                p.skip = skip;
                if (!count.is_none()) {
                    try {
                        p.count = count.cast<int>();
                    } catch (const py::cast_error&) {
                        throw Error("Give a whole number of instances.");
                    }
                }
                if (!spacing.is_none()) {
                    p.spacing = lengthOf(spacing, part.get().units());
                }
                for (const int n : skip) {
                    if (n < 1 || (!path.is_none() && n >= p.count)) {
                        throw Error("skip lists copy numbers, from 1 (the original is 0) to one less than the count; " +
                                    std::to_string(n) + " is no copy of this pattern.");
                    }
                }
                if (!path.is_none()) {
                    p.type = doc::PatternType::Curve;
                    p.equal = spacing.is_none();
                    p.turn = turn;
                    p.reverse = reverse;
                    if (py::isinstance<PySketch>(path)) {
                        p.sketch = sketchId(part, path.cast<PySketch>());
                    } else {
                        try {
                            for (const PyEdge& e : listOf<PyEdge>(path)) {
                                sameDocument(part, e);
                                p.edges.push_back(e.ref());
                            }
                        } catch (const py::cast_error&) {
                            throw Error("Choose a path sketch or a chain of model edges.");
                        }
                    }
                } else {
                    p.type = doc::PatternType::Fill;
                    p.limitFill = !count.is_none();
                    p.margin = margin.is_none() ? 0.0 : lengthOf(margin, part.get().units());
                    p.angle = angle.is_none() ? 0.0 : degreesOf(angle);
                    if (py::isinstance<PySketch>(fill)) {
                        p.sketch = sketchId(part, fill.cast<PySketch>());
                    } else if (py::isinstance<PyFace>(fill)) {
                        const auto face = fill.cast<PyFace>();
                        sameDocument(part, face);
                        p.face = face.ref;
                    } else {
                        throw Error("Fill a flat face or a closed sketch.");
                    }
                    if (layout == "staggered") {
                        p.layout = doc::FillLayout::Staggered;
                    } else if (layout == "rings") {
                        p.layout = doc::FillLayout::Rings;
                    } else if (layout != "square") {
                        throw Error("Choose 'square', 'staggered' or 'rings' for the layout.");
                    }
                }
                return add(part, std::move(f), name);
            },
            "what"_a, py::kw_only(), "path"_a = py::none(), "fill"_a = py::none(), "count"_a = py::none(),
            "spacing"_a = py::none(), "turn"_a = false, "reverse"_a = false, "layout"_a = "square",
            "angle"_a = py::none(), "margin"_a = py::none(), "skip"_a = std::vector<int>{}, "merge"_a = true, "name"_a = "",
            "Copy features or bodies along a path sketch or connected model edges. The original is at "
            "station zero. Give count (default 3) and optionally spacing, otherwise use the whole path. "
            "Use turn=True to follow its tangent. Or fill a flat face or closed sketch with features on "
            "a 'square' or 'staggered' grid or 'rings' centred on the seed. Set spacing (default 10 mm), "
            "angle, boundary margin and optionally a count limit. Count includes the original, skip lists "
            "copy numbers starting at 1. Use merge=False for separate body copies.")
        .def(
            "linear_pattern",
            [](const PyPart& p, const py::object& what, const py::object& direction, const py::object& spacing, int count,
               const py::object& direction2, const py::object& spacing2, const std::optional<int>& count2, bool reverse,
               bool reverse2, const std::vector<int>& skip, const std::string& name) {
                if (direction2.is_none() && (!spacing2.is_none() || count2 || reverse2)) {
                    throw Error("spacing2, count2 and reverse2 are for a second direction: give direction2 as well.");
                }
                doc::Feature f;
                f.type = FeatureType::Pattern;
                patternSource(p, what, f.pattern);
                f.pattern.direction = axisRef(p, direction);
                f.pattern.spacing = lengthOf(spacing, p.get().units());
                f.pattern.count = count;
                f.pattern.reverse = reverse;
                if (!direction2.is_none()) {
                    f.pattern.useDirection2 = true;
                    f.pattern.direction2 = axisRef(p, direction2);
                    f.pattern.spacing2 = spacing2.is_none() ? f.pattern.spacing : lengthOf(spacing2, p.get().units());
                    f.pattern.count2 = count2.value_or(2);
                    f.pattern.reverse2 = reverse2;
                }
                f.pattern.skip = skipped(skip, count * (direction2.is_none() ? 1 : count2.value_or(2)));
                return add(p, std::move(f), name);
            },
            "what"_a, "direction"_a, "spacing"_a, "count"_a, py::kw_only(), "direction2"_a = py::none(),
            "spacing2"_a = py::none(), "count2"_a = py::none(), "reverse"_a = false, "reverse2"_a = false,
            "skip"_a = std::vector<int>{}, "name"_a = "",
            "Copies features or bodies (None: every body) in rows. A fillet or chamfer among the features is put on "
            "the same edges of each copy. count2 (default 2) rows along direction2. skip lists the numbers of copies "
            "to leave out, counted from the original (0) along the first direction, then row by row.")
        .def(
            "circular_pattern",
            [](const PyPart& p, const py::object& what, const py::object& axis, int count, const py::object& angle,
               const std::vector<int>& skip, const std::string& name) {
                doc::Feature f;
                f.type = FeatureType::Pattern;
                f.pattern.type = doc::PatternType::Circular;
                patternSource(p, what, f.pattern);
                f.pattern.direction = axisRef(p, axis);
                f.pattern.count = count;
                f.pattern.angle = degreesOf(angle);
                f.pattern.skip = skipped(skip, count);
                return add(p, std::move(f), name);
            },
            "what"_a, "axis"_a, "count"_a, "angle"_a = 360.0, py::kw_only(), "skip"_a = std::vector<int>{}, "name"_a = "",
            "Copies round an axis, evenly all the way round, or over `angle` with the last one at its end. A fillet or "
            "chamfer among the features is put on the same edges of each copy. skip lists the numbers of copies to "
            "leave out; the original is 0.")
        .def(
            "mirror",
            [](const PyPart& p, const py::object& plane, const py::object& features, const py::object& bodies, bool merge,
               const std::string& name) {
                doc::Feature f;
                f.type = FeatureType::Mirror;
                f.mirror.plane = planeRef(p, plane);
                f.mirror.features = featureIds(features);
                f.mirror.bodies = bodyIds(bodies);
                if (!f.mirror.features.empty() && !f.mirror.bodies.empty()) {
                    throw Error("Mirror features or bodies, not both in one step.");
                }
                if ((!features.is_none() || !bodies.is_none()) && f.mirror.features.empty() && f.mirror.bodies.empty()) {
                    throw Error("Choose what to mirror."); // an empty list is not every body
                }
                f.mirror.merge = merge;
                return add(p, std::move(f), name);
            },
            "plane"_a, "features"_a = py::none(), py::kw_only(), "bodies"_a = py::none(), "merge"_a = true, "name"_a = "",
            "Mirrors features, or bodies (every body without either).")
        .def(
            "plane",
            [](const PyPart& p, const py::object& base, const py::object& distance, const py::object& axis, const py::object& angle,
               bool flip, const std::string& name) {
                if (!axis.is_none() && !distance.is_none() && std::abs(lengthOf(distance, p.get().units())) > 0.0) {
                    throw Error("A plane is at a distance from another, or turned from it about an axis: give one of the two.");
                }
                if (axis.is_none() && !angle.is_none()) {
                    throw Error("Give the axis the plane turns about.");
                }
                doc::Feature f;
                f.type = FeatureType::Plane;
                f.plane.base = planeRef(p, base);
                f.plane.flip = flip;
                if (!axis.is_none()) {
                    f.plane.kind = doc::PlaneKind::Angle;
                    f.plane.axis = axisRef(p, axis);
                    f.plane.angle = angle.is_none() ? 45.0 : degreesOf(angle);
                } else {
                    f.plane.distance = distance.is_none() ? 0.0 : lengthOf(distance, p.get().units());
                    if (f.plane.distance < 0.0) {
                        f.plane.distance = -f.plane.distance;
                        f.plane.flip = !flip;
                    }
                }
                return add(p, std::move(f), name);
            },
            "base"_a, "distance"_a = py::none(), py::kw_only(), "axis"_a = py::none(), "angle"_a = py::none(), "flip"_a = false,
            "name"_a = "", "A plane at a distance from another, or turned from it about an axis (45 degrees without an angle).")
        .def(
            "reference_point",
            [](const PyPart& p, const py::object& at, const std::string& name) {
                const auto location = pointOf(at);
                doc::Feature f;
                f.type = FeatureType::Point;
                f.point.x = location.X();
                f.point.y = location.Y();
                f.point.z = location.Z();
                return add(p, std::move(f), name);
            },
            "at"_a, "name"_a = "", "A reference point at (x, y, z) in mm, independent of imported faces.")
        .def(
            "coordinate_system",
            [](const PyPart& p, const py::object& origin, const py::object& x, const py::object& z,
               const std::string& name) {
                doc::Feature f;
                f.type = FeatureType::Csys;
                if (!origin.is_none()) {
                    if (!py::isinstance<PyFeature>(origin)) {
                        throw Error("Choose a reference point for the origin.");
                    }
                    const auto point = origin.cast<PyFeature>();
                    if (!(point.part == p) || point.get().type != FeatureType::Point) {
                        throw Error("Choose a reference point of this part.");
                    }
                    f.csys.origin.feature = point.id;
                }
                f.csys.xAxis = axisRef(p, x);
                f.csys.zAxis = axisRef(p, z);
                return add(p, std::move(f), name);
            },
            "origin"_a = py::none(), "x"_a = "X", "z"_a = "Z", "name"_a = "",
            "A coordinate system at a reference point or the part origin, with X and Z given by axes.")
        .def(
            "axis",
            [](const PyPart& p, const py::object& from, const py::object& other, const std::string& name) {
                doc::Feature f;
                f.type = FeatureType::Axis;
                if (other.is_none()) {
                    f.axis.ref = axisRef(p, from);
                } else {
                    f.axis.kind = doc::AxisKind::TwoPlanes;
                    f.axis.plane1 = planeRef(p, from);
                    f.axis.plane2 = planeRef(p, other);
                }
                return add(p, std::move(f), name);
            },
            "ref"_a, "plane2"_a = py::none(), "name"_a = "", "An axis from an edge or face, or where two planes cross.")
        .def(
            "combine",
            [](const PyPart& p, const PyBody& target, const py::object& tools, const std::string& op, bool keep, const std::string& name) {
                doc::Feature f;
                f.type = FeatureType::Combine;
                f.combine.target = target.get().id;
                f.combine.tools = bodyIds(tools);
                f.combine.keepTools = keep;
                if (op == "add") {
                    f.combine.op = doc::CombineOp::Add;
                } else if (op == "subtract") {
                    f.combine.op = doc::CombineOp::Subtract;
                } else if (op == "common" || op == "intersect") {
                    f.combine.op = doc::CombineOp::Common;
                } else {
                    throw Error("combine() can \"add\", \"subtract\" or \"common\", not '" + op + "'.");
                }
                return add(p, std::move(f), name);
            },
            "target"_a, "tools"_a, "op"_a = "add", py::kw_only(), "keep_tools"_a = false, "name"_a = "",
            "Joins the bodies `tools` to the body `target` (op=\"add\"), cuts them out of it (\"subtract\") or keeps what they "
            "have in common (\"common\"). The tools go, unless keep_tools=True.")
        .def("split_body", [](const PyPart& p, const py::object& bodies, const py::object& cutter,
                              const py::object& keep, const std::string& name) {
            auto f = splitFeature(p, cutter, FeatureType::SplitBody);
            f.split.bodies = bodyIds(bodies);
            if (!keep.is_none()) {
                try {
                    f.split.keep = keep.cast<std::vector<int>>();
                } catch (const py::cast_error&) {
                    throw Error("Give a list of piece numbers starting at 1.");
                }
                if (f.split.keep.empty()) {
                    throw Error("Keep at least one piece.");
                }
            }
            return add(p, std::move(f), name);
        }, "bodies"_a, "cutter"_a, py::kw_only(), "keep"_a = py::none(), "name"_a = "",
           "Split a body or list of bodies with a plane, flat face or sketch extended both ways. "
           "Keep all pieces or give one-based numbers in keep, in body order then along the plane "
           "normal or sketch X and Y. Bodies the cutter misses are unchanged.")
        .def("split_faces", [](const PyPart& p, const py::object& faces, const py::object& cutter,
                               const std::string& name) {
            auto f = splitFeature(p, cutter, FeatureType::SplitFace);
            f.split.faces = faceRefs(p, faces);
            return add(p, std::move(f), name);
        }, "faces"_a, "cutter"_a, py::kw_only(), "name"_a = "",
           "Divide a face or list of faces by a plane or a sketch projected along its normal. "
           "The body stays in one piece.")
        .def("scale", [](const PyPart& p, const py::object& bodies, const py::object& factor,
                         const py::object& about, const std::string& name) {
            doc::Feature f;
            f.type = FeatureType::Scale;
            auto& s = f.scale;
            s.bodies = bodyIds(bodies);
            try {
                if (py::isinstance<py::sequence>(factor)) {
                    const auto xyz = factor.cast<std::array<double, 3>>();
                    s.uniform = false;
                    s.x = xyz[0];
                    s.y = xyz[1];
                    s.z = xyz[2];
                } else {
                    s.x = factor.cast<double>();
                }
            } catch (const py::cast_error&) {
                throw Error("Give one positive factor or three factors for X, Y and Z.");
            }
            if (py::isinstance<py::str>(about)) {
                const auto key = about.cast<std::string>();
                if (key == "centre") {
                    s.aboutMass = true;
                } else if (key != "origin") {
                    throw Error("Choose 'origin', 'centre' or a point.");
                }
            } else if (py::isinstance<PyFeature>(about)) {
                const auto ref = about.cast<PyFeature>();
                if (!(ref.part == p) || ref.get().type != FeatureType::Point) {
                    throw Error("Choose a reference point of this part.");
                }
                s.point.kind = doc::PointKind::Reference;
                s.point.ref.feature = ref.id;
            } else if (py::isinstance<py::sequence>(about) && py::len(about) == 3) {
                const auto xyz = about.cast<py::sequence>();
                s.point.x = lengthOf(xyz[0], p.get().units());
                s.point.y = lengthOf(xyz[1], p.get().units());
                s.point.z = lengthOf(xyz[2], p.get().units());
            } else {
                throw Error("Give the point as (x, y, z).");
            }
            return add(p, std::move(f), name);
        }, "bodies"_a, "factor"_a, py::kw_only(), "about"_a = "origin", "name"_a = "",
           "Scale one or more bodies by a positive factor or (fx, fy, fz). Use about='origin', "
           "'centre' for each body's centre of mass, a reference point or (x, y, z). "
           "Drive Factor or FactorX, FactorY and FactorZ with equations or set_value.")
        .def(
            "move",
            [](const PyPart& p, const py::object& bodies, const py::object& by, const py::object& axis, const py::object& angle,
               bool copy, const std::string& name) {
                doc::Feature f;
                f.type = FeatureType::Move;
                f.move.bodies = bodyIds(bodies);
                const auto v = by.cast<py::sequence>();
                if (v.size() != 3) {
                    throw Error("`by` needs three numbers: (x, y, z).");
                }
                f.move.dx = lengthOf(v[0], p.get().units());
                f.move.dy = lengthOf(v[1], p.get().units());
                f.move.dz = lengthOf(v[2], p.get().units());
                f.move.axis = axisRef(p, axis);
                f.move.angle = degreesOf(angle);
                f.move.copy = copy;
                return add(p, std::move(f), name);
            },
            "bodies"_a, "by"_a = py::make_tuple(0, 0, 0), py::kw_only(), "axis"_a = "Z", "angle"_a = 0.0, "copy"_a = false,
            "name"_a = "", "Turns bodies about an axis, then moves them; copy=True leaves the originals.")
        .def(
            "insert",
            [](const PyPart& p, const py::object& path) {
                QString error;
                const std::optional<doc::PartModel> model = partFromFile(pathOf(path), p.get().units(), &error);
                if (!model) {
                    fail(error);
                }
                change(p, QStringLiteral("Import Body"), [&](doc::PartModel& m) {
                    for (const doc::Feature& f : model->features) {
                        doc::addImport(m, f.import.shape, f.import.bodyName, f.import.sourceFile, f.import.colors);
                    }
                });
            },
            "path"_a, "Adds the bodies of a STEP, IGES, BREP, STL, OBJ or 3MF file.")
        // Reading
        .def(
            "faces", [](const PyPart& p, const py::kwargs& kwargs) { return partFaces(p, filterOf(kwargs, p.get().units())); },
            "Faces of every body. Filters: type=\"plane\", normal=\"+Z\", parallel_to=\"X\" (their axis), radius=, diameter=.")
        .def(
            "edges", [](const PyPart& p, const py::kwargs& kwargs) { return partEdges(p, filterOf(kwargs, p.get().units())); },
            "Edges of every body. Filters: type=\"line\", parallel_to=\"Z\", radius=, diameter=.")
        .def("board_faces", [](const PyPart& p, const std::string& name, const py::kwargs& kwargs) {
            return boardFaces(p, {}, p.part().model(), {}, name, filterOf(kwargs, p.get().units()));
        }, "name"_a, kBoardFacesHelp)
        .def("face_at", [](const PyPart& p, const py::object& at) { return nearest(partFaces(p, {}), pointOf(at)); }, "point"_a,
             "The face nearest to a point.")
        .def("edge_at", [](const PyPart& p, const py::object& at) { return nearest(partEdges(p, {}), pointOf(at)); }, "point"_a,
             "The edge nearest to a point.")
        .def_property_readonly("bodies",
                               [](const PyPart& p) {
                                   std::vector<PyBody> all;
                                   for (const doc::Body& b : p.part().model().bodies) {
                                       all.push_back({p, b.id});
                                   }
                                   return all;
                               })
        .def_property_readonly("features",
                               [](const PyPart& p) {
                                   std::vector<PyFeature> all;
                                   for (const doc::Feature& f : p.part().model().features) {
                                       all.push_back({p, f.id});
                                   }
                                   return all;
                               },
                               "The history, in order.")
        .def_property_readonly("sketches",
                               [](const PyPart& p) {
                                   std::vector<PySketch> all;
                                   for (const doc::SketchFeature& s : p.part().model().sketches) {
                                       all.push_back({p, s.id});
                                   }
                                   return all;
                               })
        .def(
            "feature",
            [](const PyPart& p, const std::string& name) {
                const doc::Feature* f = featureNamed(p.part().model(), q(name));
                if (!f) {
                    throw py::key_error("there is no feature '" + name + "'");
                }
                return PyFeature{p, f->id};
            },
            "name"_a)
        .def_property_readonly("errors",
                               [](const PyPart& p) {
                                   std::vector<std::string> all;
                                   for (const QString& e : doc::partProblems(p.part().model())) {
                                       all.push_back(u8(e));
                                   }
                                   return all;
                               },
                               "What did not build, and the equations and the configuration that do not work out, as texts.")
        .def_property(
            "material", [](const PyPart& p) { return u8(p.part().model().material.name); },
            [](const PyPart& p, const py::object& value) {
                doc::Material material;
                if (py::isinstance<py::tuple>(value)) {
                    const auto [name, density] = value.cast<std::pair<std::string, double>>();
                    if (!(density > 0.0) || !std::isfinite(density)) {
                        throw Error("A density is more than 0 g/cm³.");
                    }
                    material = {q(name), density};
                } else if (!value.is_none() && !value.cast<std::string>().empty()) {
                    QString error;
                    const std::optional<doc::Material> found = doc::materialNamed(q(value.cast<std::string>()), &error);
                    if (!found) {
                        fail(error + QStringLiteral(" materials() lists them; (name, density in g/cm³) is any other."));
                    }
                    material = *found;
                }
                change(p, QStringLiteral("Material"), [&](doc::PartModel& model) { model.material = material; });
            },
            "A name from materials(), or (name, density in g/cm³).")
        .def_property(
            "color", [](const PyPart& p) { return colorTo(p.part().model().color); },
            [](const PyPart& p, const py::object& value) {
                const std::optional<QColor> c = colorFrom(value);
                change(p, QStringLiteral("Part Colour"), [&](doc::PartModel& model) { model.color = c; });
            })
        .def_property(
            "properties", [](const PyPart& p) { return propertiesOf(p.part().model().properties); },
            [](const PyPart& p, const py::dict& values) {
                const std::vector<doc::CustomProperty> all = propertiesFrom(values);
                if (const QString why = assembly::lengthPropertyError(all, p.part().units()); !why.isEmpty()) {
                    fail(why);
                }
                change(p, QStringLiteral("Properties"), [&](doc::PartModel& model) { model.properties = all; });
            },
            "The part's properties as a dictionary. Set a whole new one to change them. "
            "Set 'BOM Length' to a length with units or 'cut list' to count stock by length.")
        .def_property_readonly("values",
                               [](const PyPart& p) {
                                   py::dict d;
                                   for (const doc::ModelValue& v : doc::modelValues(p.part().model())) {
                                       // Without the noise of radians turned into degrees.
                                       const double shown = v.kind == doc::ModelValue::Kind::Angle
                                                                ? std::round(v.value * 180.0 / M_PI * 1e9) / 1e9
                                                                : v.value;
                                       d[py::str(u8(v.name))] = v.kind == doc::ModelValue::Kind::Count
                                                                    ? py::object(py::int_(static_cast<int>(std::lround(v.value))))
                                                                    : py::object(py::float_(shown));
                                   }
                                   return d;
                               },
                               "Every value that can be set: {\"Extrude1.Depth\": 20.0, \"Sketch1.D1\": 40.0 ...}")
        .def(
            "set_value",
            [](const PyPart& p, const std::string& name, const py::object& value) {
                std::string text;
                if (py::isinstance<py::str>(value)) {
                    text = value.cast<std::string>();
                } else {
                    text = py::repr(value).cast<std::string>();
                    for (const doc::ModelValue& v : doc::modelValues(p.part().model())) {
                        if (u8(v.name) == name && v.kind == doc::ModelValue::Kind::Length) {
                            text += "mm"; // numbers are mm here, whatever the part shows
                        }
                    }
                }
                QString error;
                changeDimensions(p, QStringLiteral("Set %1").arg(q(name)), [&](doc::PartModel& model) {
                    if (!doc::setModelValue(model, q(name), q(text), &error)) {
                        fail(error);
                    }
                });
            },
            "name"_a, "value"_a, "Changes one of `values`: set_value(\"Extrude1.Depth\", 25); or a variable of `equations`: "
            "set_value(\"Width\", 80).")
        .def(
            "rename_variable",
            [](const PyPart& p, const std::string& name, const std::string& to) {
                change(p, QStringLiteral("Rename Variable"), [&](doc::PartModel& model) {
                    if (const QString why = doc::renameVariable(model, q(name), q(to)); !why.isEmpty()) {
                        fail(why);
                    }
                });
            },
            "name"_a, "to"_a, "Gives a variable of `equations` another name, in the equations and configurations that use it too.")
        .def_property(
            "equations",
            [](const PyPart& p) {
                py::dict d;
                for (const doc::Equation& e : p.part().model().equations) {
                    d[py::str(u8(e.target))] = u8(e.expression);
                }
                return d;
            },
            [](const PyPart& p, const py::dict& values) {
                std::vector<doc::Equation> all;
                for (const auto& [target, expression] : values) {
                    all.push_back({q(py::str(target).cast<std::string>()), q(py::str(expression).cast<std::string>()), {}, {}});
                }
                doc::PartModel trial = p.part().model();
                trial.equations = all;
                doc::applyEquations(trial);
                const std::vector<doc::Equation>& before = p.part().model().equations;
                for (const doc::Equation& e : trial.equations) {
                    // One that was wrong already (in a file from elsewhere, say) does not stop the others.
                    const bool known = std::any_of(before.begin(), before.end(), [&e](const doc::Equation& b) {
                        return !b.error.isEmpty() && b.target == e.target && b.expression == e.expression;
                    });
                    if (!e.error.isEmpty() && !known) {
                        fail(QStringLiteral("%1: %2").arg(e.target, e.error));
                    }
                }
                doc::followRenamedVariables(trial, p.part().model());
                if (const QString why = doc::configurationBroken(trial, p.part().model()); !why.isEmpty()) {
                    fail(QStringLiteral("The configuration %1 Change the configuration first.").arg(why));
                }
                changeDimensions(p, QStringLiteral("Equations"), [&](doc::PartModel& model) { model.equations = all; });
            },
            "Variables and equations: {\"Width\": \"40mm\", \"Sketch1.D1\": \"Width / 2\"}. Set a whole new one to change them.")
        .def_property_readonly("volume", [](const PyPart& p) {
            double v = 0.0;
            for (const TopoDS_Shape& s : shapesOf(p)) {
                v += kernel::shapeVolume(s);
            }
            return v;
        }, "Of every body, mm³.")
        .def_property_readonly("bounds", [](const PyPart& p) { return boundsOf(shapesOf(p)); },
                               "((xmin, ymin, zmin), (xmax, ymax, zmax)) of every body.")
        .def("mass_properties", [](const PyPart& p) { return massProperties(p.part().model(), visibleShapesOf(p)); },
             "{\"volume\": mm³, \"area\": mm², \"mass\": g (None without a material), \"center\": (x, y, z), "
             "\"inertia\": three rows of the tensor about the center along the axes, g·mm² (None without a material)} of the "
             "visible bodies, as in assemblies and parts lists.")
        .def("share", [](const PyPart& self, const py::object& path) {
            exchange::Shared shared;
            const auto error = exchange::share(self.part().model(), outputPath(path), &shared);
            if (!error.isEmpty()) {
                fail(error);
            }
            return sharedDict(outputPath(path), shared);
        }, "path"_a, "Save visible bodies and appearances in a local .blview file for the browser. Returns what is in it: "
           "{\"path\", \"bodies\", \"shapes\": different ones among them}.")
        .def("export", &exportPart, "path"_a, "quality"_a = "", "tolerance"_a = py::none(), py::kw_only(), "at_origin"_a = false,
             "Writes the visible bodies as .step, .iges, .brep, .stl, .obj, .glb or .3mf. `quality` of a mesh: \"coarse\", \"normal\", "
             "\"fine\", which go with the part's size; or `tolerance`: how many mm it may be from the shape at the most. "
             "at_origin=True moves it to the origin, for a mesh of a part far from it. Returns what was written: {\"path\", "
             "\"bodies\", \"shapes\": different ones among them, \"triangles\" of a mesh, \"moved\": (x, y, z) with at_origin}.");

    m.def(
        "materials",
        [] {
            py::dict d;
            for (const doc::MaterialInfo& info : doc::materialLibrary()) {
                d[py::str(u8(info.name))] = info.density;
            }
            return d;
        },
        "The material library: {name: density in g/cm³}.");
}

} // namespace bl::python
