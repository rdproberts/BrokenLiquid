#include "doc/Document.h"

#include "doc/Configurations.h"
#include "doc/Equations.h"
#include "doc/PointFile.h"
#include "doc/Rebuild.h"

#include <spdlog/spdlog.h>

namespace bl::doc {
namespace {

// Cheap structural comparison: did the transaction change anything?
bool sameModel(const PartModel& a, const PartModel& b) {
    if (a.external != b.external || a.configurations != b.configurations || a.electrical != b.electrical ||
        a.activeConfiguration != b.activeConfiguration || a.scene != b.scene ||
        a.scan != b.scan || a.routeDefaults != b.routeDefaults) {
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
        if (!a.sketches[i].same(b.sketches[i])) {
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

// A separate save must never dismiss a pending change to the part itself.
bool onlySeparate(const PartModel& before, const PartModel& after, const QString& path) {
    if (path.isEmpty()) return false;
    auto separate = [&](const Feature& f) {
        return isSeparate(f, path);
    };
    const bool had = keptBeside(before.electrical, path), has = keptBeside(after.electrical, path);
    if (!had && !has && !std::ranges::any_of(before.features, separate) && !std::ranges::any_of(after.features, separate))
        return false;
    auto a = before, b = after;
    if (had) a.electrical = {};
    if (has) b.electrical = {};
    if (a.electrical != b.electrical) return false;
    std::erase_if(a.features, separate);
    std::erase_if(b.features, separate);
    return sameModel(a, b);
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
    m_editError.clear();
    PartModel next = m_model;
    if (!change(next)) {
        return false;
    }
    keepFeatureNamesApart(next, m_model);
    dropLostEquations(next, m_model);
    followRenamedVariables(next, m_model);
    recordConfigurationEdits(next, m_model);
    rebuild(next, &m_model);
    if (sameModel(next, m_model) || (accept && !accept(next))) {
        return false;
    }
    emit checkingEdit(next, m_editError);
    if (!m_editError.isEmpty() || !syncPoints(m_model, next, filePath(), m_editError)) {
        emit editRefused(m_editError);
        return false;
    }
    spdlog::debug("transaction '{}' on {}", label.toStdString(), title().toStdString());
    const bool saved = m_history.isClean() && onlySeparate(m_model, next, filePath());
    m_history.push(label.toStdString(), m_model, next);
    if (saved) m_history.setClean();
    setModel(std::move(next));
    emit historyChanged();
    return true;
}

void Document::undo() {
    if (!canUndo()) {
        return;
    }
    const bool clean = m_history.isClean();
    const auto& step = m_history.undo();
    if (syncPoints(m_model, step, filePath(), m_editError)) {
        const bool saved = clean && onlySeparate(m_model, step, filePath());
        restore(step);
        if (saved) m_history.setClean();
    } else {
        m_history.redo();
        emit editRefused(m_editError);
    }
    emit historyChanged();
}

void Document::redo() {
    if (!canRedo()) {
        return;
    }
    const bool clean = m_history.isClean();
    const auto& step = m_history.redo();
    if (syncPoints(m_model, step, filePath(), m_editError)) {
        const bool saved = clean && onlySeparate(m_model, step, filePath());
        restore(step);
        if (saved) m_history.setClean();
    } else {
        m_history.undo();
        emit editRefused(m_editError);
    }
    emit historyChanged();
}

void Document::restore(const PartModel& step) {
    PartModel model = step;
    model.fileId = m_model.fileId; // of the file it is saved to now
    for (const SketchFeature& s : m_model.sketches) {
        sketch::Id& next = m_nextIds[s.id];
        next = std::max(next, s.sketch.nextId());
    }
    for (SketchFeature& s : model.sketches) {
        s.sketch.goOnFrom(m_nextIds.value(s.id));
    }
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
