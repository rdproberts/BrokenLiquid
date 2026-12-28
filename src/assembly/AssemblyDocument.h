#pragma once

// An open assembly document (PLAN.md 6.8): its model, undoable named changes, dragging components
// and picking up part files that changed on disk.

#include "assembly/AssemblyModel.h"
#include "assembly/AssemblyRebuild.h"
#include "core/UndoHistory.h"
#include "doc/DocumentBase.h"
#include "doc/Document.h"

#include <QPointer>

#include <functional>
#include <optional>
#include <set>

namespace bl::assembly {

class AssemblyDocument : public doc::DocumentBase {
    Q_OBJECT
public:
    // `cache` holds the built parts; it outlives the document (the window's, shared by all its
    // assemblies). `filePath`: the assembly's file, if it has one (moved part files are searched for
    // in its folder).
    AssemblyDocument(QString title, AssemblyModel initial, PartCache& cache, const QString& filePath = {},
                     QObject* parent = nullptr);
    ~AssemblyDocument() override;

    const AssemblyModel& model() const { return m_model; }
    PartCache& cache() { return m_cache; }
    Units units() const override { return m_model.units; }
    QUuid fileId() const override { return m_model.fileId; }
    void setFileId(const QUuid& id) override;
    // Parts made in place refer to the assembly by it: they go on following a copy.
    bool keepsFileId() const override;

    // Runs `change` on a copy of the model. If it returns true and changed what the assembly is made
    // of, the copy is rebuilt (new parts opened, mates solved) and becomes current, with an undo
    // entry named `label`. Returns whether it applied.
    // `accept` looks at the rebuilt copy first: when it returns false nothing is changed or recorded.
    bool transact(const QString& label, const std::function<bool(AssemblyModel&)>& change,
                  const std::function<bool(const AssemblyModel&)>& accept = {});

    // Dragging: each call pulls the component's point towards the place as far as the mates allow
    // (a component with no mates holding it just follows), without an undo step; endDrag() records
    // the whole drag as one step, cancelDrag() puts everything back.
    void drag(const Drag& drag);
    // The same for turning: moves the component by `turn` (assembly coordinates), then back to where
    // its mates let it be. `inside`: of a flexible sub-assembly, that one of its components.
    void turn(const QUuid& component, const gp_Trsf& turn, const QUuid& inside = {});
    void endDrag(const QString& label);
    void cancelDrag();
    bool dragging() const { return m_dragStart.has_value(); }

    // A command's preview: the model as it was with `change` made and the mates solved, without an
    // undo step. Each call starts again from that model; cancelDrag() puts it back.
    void preview(const std::function<void(AssemblyModel&)>& change);
    // The model without the drag or preview going on.
    const AssemblyModel& committed() const { return m_dragStart ? *m_dragStart : m_model; }

    // Opens part files that changed on disk again (a part was saved) and solves; no undo step.
    void reloadParts();
    // Use the open part's unsaved changes when editing in context.
    void watchPart(doc::Document& part);
    // Whether a component uses the part or assembly file at `path`, itself or inside a sub-assembly.
    bool usesFile(const QString& path) const { return assembly::usesFile(m_model, path); }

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
    void regenerate() override; // every part file read and built again
    void markSaved() override;
    void markRecovered() override;
    bool isPristine() const override {
        return m_model.components.empty() && m_model.supplies.empty() && !canUndo() && !canRedo();
    }

private:
    QString folder() const;
    void setModel(AssemblyModel model);
    void rebuildParts(AssemblyModel& model); // with the open parts as they are now

    AssemblyModel m_model;
    PartCache& m_cache;
    std::vector<QPointer<doc::Document>> m_openParts;
    std::set<QString> m_unsaved; // the files of open parts with unsaved changes
    bool m_refreshing = false;
    UndoHistory<AssemblyModel> m_history;
    std::optional<AssemblyModel> m_dragStart;
};

} // namespace bl::assembly
