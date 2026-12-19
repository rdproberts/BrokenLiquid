#include "doc/Document.h"

#include "doc/Configurations.h"
#include "doc/Rebuild.h"

#include <spdlog/spdlog.h>

namespace bl::doc {
namespace {

// Cheap structural comparison: did the transaction change anything?
bool sameModel(const PartModel& a, const PartModel& b) {
    if (a.external != b.external || a.configurations != b.configurations ||
        a.activeConfiguration != b.activeConfiguration || a.scene != b.scene ||
        a.scan != b.scan) {
        return false;
    }
    if (a.units != b.units || a.material != b.material || a.color != b.color || a.properties != b.properties || a.importCount != b.importCount || a.bodies.size() != b.bodies.size() ||
        a.sections != b.sections ||
        a.sketchCount != b.sketchCount || a.sketches.size() != b.sketches.size() || a.rollback != b.rollback ||
        a.extrudeCount != b.extrudeCount || a.cutCount != b.cutCount || a.features.size() != b.features.size()) {
        return false;
    }
    for (size_t i = 0; i < a.features.size(); ++i) {
        if (!a.features[i].sameInput(b.features[i])) {
            return false;
        }
    }
    if (a.equations.size() != b.equations.size()) {
        return false;
    }
    for (size_t i = 0; i < a.equations.size(); ++i) {
        if (!a.equations[i].sameInput(b.equations[i])) {
            return false;
        }
    }
    for (size_t i = 0; i < a.sketches.size(); ++i) {
        const SketchFeature& x = a.sketches[i];
        const SketchFeature& y = b.sketches[i];
        if (x.id != y.id || x.name != y.name || x.visible != y.visible || x.planeName != y.planeName ||
            x.status != y.status || !(x.sketch == y.sketch) || x.face != y.face || x.onPlane != y.onPlane ||
            !x.plane.Location().IsEqual(y.plane.Location(), 0.0) || !x.plane.Direction().IsEqual(y.plane.Direction(), 0.0) ||
            !x.plane.XDirection().IsEqual(y.plane.XDirection(), 0.0)) {
            return false;
        }
    }
    for (size_t i = 0; i < a.bodies.size(); ++i) {
        const Body& x = a.bodies[i];
        const Body& y = b.bodies[i];
        if (x.id != y.id || x.name != y.name || x.visible != y.visible || x.color != y.color ||
            x.faceColors != y.faceColors || !x.shape.IsSame(y.shape) || x.sourceFile != y.sourceFile) {
            return false;
        }
    }
    return true;
}

} // namespace

// Undo steps further back than this keep only what the part is made from; going back to one
// rebuilds it (reusing what it has in common with the current part).
constexpr size_t kStepsWithShapes = 25;

Document::Document(DocumentType type, QString title, PartModel initial, QObject* parent)
    : DocumentBase(type, std::move(title), parent), m_model(std::move(initial)) {
    m_history.setCompaction(kStepsWithShapes, dropBuildResults);
    rebuild(m_model);
}

bool Document::transact(const QString& label, const std::function<bool(PartModel&)>& change,
                        const std::function<bool(const PartModel&)>& accept) {
    PartModel next = m_model;
    if (!change(next)) {
        return false;
    }
    recordConfigurationEdits(next, m_model);
    rebuild(next, &m_model);
    if (sameModel(next, m_model) || (accept && !accept(next))) {
        return false;
    }
    spdlog::debug("transaction '{}' on {}", label.toStdString(), title().toStdString());
    m_history.push(label.toStdString(), m_model, next);
    setModel(std::move(next));
    emit historyChanged();
    return true;
}

void Document::undo() {
    if (!canUndo()) {
        return;
    }
    restore(m_history.undo());
    emit historyChanged();
}

void Document::redo() {
    if (!canRedo()) {
        return;
    }
    restore(m_history.redo());
    emit historyChanged();
}

void Document::restore(const PartModel& step) {
    PartModel model = step;
    if (!hasBuildResults(model)) {
        rebuild(model, &m_model);
    }
    setModel(std::move(model));
}

void Document::refreshFromAssembly(const PartModel& part) {
    if (m_model.fileId == part.fileId && !sameModel(part, m_model)) {
        const bool geometry = part.sketches.size() == m_model.sketches.size() &&
                              std::any_of(part.features.begin(), part.features.end(), [&](const Feature& f) {
                                  const auto* current = m_model.feature(f.id);
                                  return current && f.after != current->after;
                              });
        setModel(part);
        if (geometry) {
            markRecovered();
        }
    }
}

void Document::regenerate() {
    rebuild(m_model);
    modelReplaced();
}

void Document::markSaved() {
    m_history.setClean();
    emit historyChanged();
}

void Document::markRecovered() {
    m_history.setDirty();
    emit historyChanged();
}

void Document::setModel(PartModel model) {
    m_model = std::move(model);
    modelReplaced();
}

} // namespace bl::doc
