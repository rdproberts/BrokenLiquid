#pragma once

// An open drawing (PLAN.md 6.9): its model, undoable named changes, dragging views and annotations,
// and picking up models that changed.

#include "assembly/AssemblyRebuild.h"
#include "core/UndoHistory.h"
#include "doc/DocumentBase.h"
#include "drawing/DrawingModel.h"

#include <functional>
#include <optional>

namespace bl::drawing {

class DrawingDocument : public doc::DocumentBase {
    Q_OBJECT
public:
    // `cache` holds the built models; it outlives the document (the window's, shared). `filePath`: the
    // drawing's file, if it has one (moved models are searched for in its folder).
    DrawingDocument(QString title, DrawingModel initial, assembly::PartCache& cache, const QString& filePath = {},
                    QObject* parent = nullptr);

    const DrawingModel& model() const { return m_model; }
    assembly::PartCache& cache() { return m_cache; }
    Units units() const override { return m_model.units; }
    QUuid fileId() const override { return m_model.fileId; }
    void setFileId(const QUuid& id) override {
        m_model.fileId = id;
        if (m_before) {
            m_before->fileId = id;
        }
    }

    // The sheet shown. Not part of the model: changing it is no undo step.
    int sheetIndex() const;
    const Sheet& sheet() const { return m_model.sheets[sheetIndex()]; }
    void setSheetIndex(int index);

    // Runs `change` on a copy of the model. If it returns true and changed what the drawing is made
    // of, the copy is rebuilt and becomes current, with an undo entry named `label`. Returns whether
    // it applied.
    // `accept` looks at the rebuilt copy first: when it returns false nothing is changed or recorded.
    bool transact(const QString& label, const std::function<bool(DrawingModel&)>& change,
                  const std::function<bool(const DrawingModel&)>& accept = {});

    // Dragging and previews: the model as it was with `change` made, without an undo step. Each call
    // starts again from that model; endPreview() records the last one as one step, cancelPreview()
    // puts everything back.
    void preview(const std::function<void(DrawingModel&)>& change);
    void endPreview(const QString& label);
    void cancelPreview();
    bool previewing() const { return m_before.has_value(); }
    // The model without the preview going on.
    const DrawingModel& committed() const { return m_before ? *m_before : m_model; }

    // Opens models that changed on disk (or in an open document) again; no undo step.
    void reloadModels();
    bool usesFile(const QString& path) const;

    bool canUndo() const override { return m_history.canUndo(); }
    bool canRedo() const override { return m_history.canRedo(); }
    QString undoLabel() const override { return QString::fromStdString(m_history.undoLabel()); }
    QString redoLabel() const override { return QString::fromStdString(m_history.redoLabel()); }
    void undo() override;
    void redo() override;
    size_t undoMark() override { return m_history.mark(); }
    void joinUndo(size_t mark, const QString& label) override {
        m_history.join(mark, label.toStdString());
        emit historyChanged();
    }

    bool isModified() const override { return !m_history.isClean(); }
    void regenerate() override; // every model read and built again, every view projected again
    void markSaved() override;
    void markRecovered() override;
    bool isPristine() const override;

signals:
    void sheetChanged();

private:
    QString folder() const;
    void setModel(DrawingModel model);

    DrawingModel m_model;
    assembly::PartCache& m_cache;
    UndoHistory<DrawingModel> m_history;
    std::optional<DrawingModel> m_before;
    QUuid m_sheet;
};

} // namespace bl::drawing
