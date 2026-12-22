#include "drawing/DrawingDocument.h"

#include "drawing/DrawingRebuild.h"

#include <QFileInfo>

#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::drawing {

DrawingDocument::DrawingDocument(QString title, DrawingModel initial, assembly::PartCache& cache, const QString& filePath,
                                 QObject* parent)
    : DocumentBase(doc::DocumentType::Drawing, std::move(title), parent), m_model(std::move(initial)), m_cache(cache) {
    setFilePath(filePath);
    // Old steps let go of their projections; undoing to one makes them again.
    m_history.setCompaction(20, [](DrawingModel& m) {
        for (Sheet& s : m.sheets) {
            for (View& v : s.views) {
                if (v.part) {
                    v.projection.reset();
                    v.part.reset();
                    v.assembly.reset();
                    v.made = {};
                }
            }
            for (Annotation& a : s.annotations) {
                a.foundIn.reset();
            }
        }
    });
    rebuild(m_model, m_cache, folder());
}

QString DrawingDocument::folder() const {
    return filePath().isEmpty() ? QString() : QFileInfo(filePath()).absolutePath();
}

void DrawingDocument::setModel(DrawingModel model) {
    m_model = std::move(model);
    modelReplaced();
}

int DrawingDocument::sheetIndex() const {
    for (size_t i = 0; i < m_model.sheets.size(); ++i) {
        if (m_model.sheets[i].id == m_sheet) {
            return static_cast<int>(i);
        }
    }
    return 0;
}

void DrawingDocument::setSheetIndex(int index) {
    const QUuid id = m_model.sheets[std::clamp(index, 0, static_cast<int>(m_model.sheets.size()) - 1)].id;
    if (id != m_sheet) {
        m_sheet = id;
        emit sheetChanged();
    }
}

bool DrawingDocument::transact(const QString& label, const std::function<bool(DrawingModel&)>& change,
                                const std::function<bool(const DrawingModel&)>& accept) {
    cancelPreview();
    DrawingModel next = m_model;
    if (!change(next) || next.sheets.empty() || sameInput(next, m_model)) {
        return false;
    }
    rebuild(next, m_cache, folder());
    if (accept && !accept(next)) {
        return false;
    }
    spdlog::debug("transaction '{}' on {}", label.toStdString(), title().toStdString());
    m_history.push(label.toStdString(), m_model, next);
    setModel(std::move(next));
    emit historyChanged();
    return true;
}

void DrawingDocument::preview(const std::function<void(DrawingModel&)>& change) {
    if (!m_before) {
        m_before = m_model;
    }
    DrawingModel next = *m_before;
    change(next);
    refresh(next);
    setModel(std::move(next));
}

void DrawingDocument::endPreview(const QString& label) {
    if (!m_before) {
        return;
    }
    DrawingModel before = std::move(*m_before);
    m_before.reset();
    if (sameInput(before, m_model)) {
        return;
    }
    m_history.push(label.toStdString(), std::move(before), m_model);
    emit historyChanged();
}

void DrawingDocument::cancelPreview() {
    if (!m_before) {
        return;
    }
    DrawingModel before = std::move(*m_before);
    m_before.reset();
    setModel(std::move(before));
}

void DrawingDocument::reloadModels() {
    cancelPreview();
    DrawingModel next = m_model;
    rebuild(next, m_cache, folder());
    setModel(std::move(next));
}

bool DrawingDocument::usesFile(const QString& path) const { return drawing::usesFile(m_model, path); }

void DrawingDocument::undo() {
    cancelPreview();
    if (!canUndo()) {
        return;
    }
    DrawingModel step = m_history.undo();
    step.fileId = m_model.fileId;    // of the file it is saved to now
    rebuild(step, m_cache, folder()); // the models may have changed since
    setModel(std::move(step));
    emit historyChanged();
}

void DrawingDocument::redo() {
    cancelPreview();
    if (!canRedo()) {
        return;
    }
    DrawingModel step = m_history.redo();
    step.fileId = m_model.fileId;
    rebuild(step, m_cache, folder());
    setModel(std::move(step));
    emit historyChanged();
}

void DrawingDocument::regenerate() {
    const auto forget = [this](const auto& self, const assembly::AssemblyModel& a) -> void {
        for (const assembly::Component& c : a.components) {
            m_cache.forget(c.file);
            if (c.assembly) {
                self(self, *c.assembly);
            }
        }
    };
    for (Sheet& s : m_model.sheets) {
        for (View& v : s.views) {
            m_cache.forget(v.file);
            if (v.assembly) {
                forget(forget, *v.assembly);
            }
            v.made = {};
        }
    }
    reloadModels();
}

void DrawingDocument::markSaved() {
    m_history.setClean();
    emit historyChanged();
}

void DrawingDocument::markRecovered() {
    m_history.setDirty();
    emit historyChanged();
}

bool DrawingDocument::isPristine() const {
    return !canUndo() && !canRedo() && filePath().isEmpty() &&
           std::all_of(m_model.sheets.begin(), m_model.sheets.end(), [](const Sheet& s) { return s.views.empty(); });
}

} // namespace bl::drawing
