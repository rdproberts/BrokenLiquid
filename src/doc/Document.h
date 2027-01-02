#pragma once

#include "doc/PartSnapshot.h"
#include "doc/DocumentBase.h"
#include "doc/PartModel.h"

#include <QHash>
#include <QString>

#include <functional>

namespace bl::doc {

// An open part document. All edits go through named transactions so they can be undone
// (PLAN.md 6.3). Its file is a .blpart, or the STEP file it was imported from.
class Document : public DocumentBase {
    Q_OBJECT
public:
    Document(DocumentType type, QString title, PartModel initial = {}, QObject* parent = nullptr);

    const PartModel& model() const { return m_model; }
    Units units() const override { return m_model.units; }
    QUuid fileId() const override { return m_model.fileId; }
    void setFileId(const QUuid& id) override { m_model.fileId = id; }

    // Runs `change` on a copy of the model. If it returns true and the model differs, the copy
    // becomes current and an undo entry named `label` is recorded. Returns whether it applied.
    // `accept` may refuse the model once it is built (or throw).
    bool transact(const QString& label, const std::function<bool(PartModel&)>& change,
                  const std::function<bool(const PartModel&)>& accept = {});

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
    // Rebuilds every feature from scratch (Edit > Rebuild); no undo step.
    void regenerate() override;
    // Refresh linked geometry without adding a second undo step to the user's edit.
    virtual void refreshFromAssembly(const PartModel& part);
    virtual std::shared_ptr<const PartModel> forAssembly() const { return std::make_shared<PartModel>(model()); }
    void markSaved() override;
    void markRecovered() override;

    // A fresh, unchanged document (no bodies, no history): opening a file may reuse it.
    bool isPristine() const override {
        return m_model.features.empty() && m_model.sketches.empty() && !canUndo() && !canRedo();
    }

    const QString& editError() const { return m_editError; }

signals:
    // Open assemblies can refuse a change of history before it enters the undo list.
    void checkingEdit(const PartModel& next, QString& reason);
    void editRefused(const QString& reason);

protected:
    // Makes an undo or redo step current, rebuilding it if it is an old one without its shapes.
    void restore(const PartModel& step);
    void forgetSteps() { m_history = UndoHistory<PartModel>(); } // for a document whose history somebody else has

private:
    QString m_editError;
    void setModel(PartModel model);

    PartModel m_model;
    UndoHistory<PartModel> m_history;
    QHash<QUuid, sketch::Id> m_nextIds; // the highest each sketch had before an undo or redo
};

} // namespace bl::doc
