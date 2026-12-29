#pragma once

#include "assembly/AssemblyDocument.h"

#include <QList>
#include <QPointer>
#include <QUuid>
#include <QWidget>

#include <optional>

class QLabel;
class QMenu;
class QTreeWidget;
class QTreeWidgetItem;

namespace bl::ui {

// The assembly's tree (PLAN.md 6.8, 7.4): its planes and origin, the components with how free they
// still are, the component patterns with the copies they make, and the Mates folder with each mate's
// state. Under each component, the mates that hold
// it. Like the Feature Tree, the panel only asks; the main window turns requests into undoable
// transactions.
class AssemblyTreePanel : public QWidget {
    Q_OBJECT
public:
    explicit AssemblyTreePanel(QWidget* parent = nullptr);

    void setDocument(assembly::AssemblyDocument* document); // null: empty panel
    assembly::AssemblyDocument* document() const { return m_document; }
    void refresh() { rebuild(); }

    QList<QUuid> selectedComponents() const;
    void setSelectedComponents(const QList<QUuid>& ids); // from the graphics area; emits nothing
    QList<QUuid> selectedMates() const;
    // The plane or origin selected (the assembly's or a component's), as a mate refers to it.
    std::optional<assembly::MateRef> selectedReference() const;
    // What can be done with components, for a context menu; `main` is the one clicked.
    void addComponentActions(QMenu& menu, const QList<QUuid>& ids, const QUuid& main);

signals:
    void componentSelectionChanged(const QList<QUuid>& ids);
    void mateSelectionChanged(const QList<QUuid>& ids);
    void referenceSelected(const assembly::MateRef& ref); // a plane or an origin
    void openPartRequested(const QUuid& component);
    void editComponentRequested(QUuid id, bool create);
    void fixRequested(const QList<QUuid>& components, bool fixed);
    void visibilityRequested(const QList<QUuid>& components, bool visible);
    void isolateRequested(const QList<QUuid>& components); // hide the others; none: show everything
    void suppressRequested(const QList<QUuid>& components, bool suppressed);
    void flexibleRequested(const QList<QUuid>& components, bool flexible);
    void transparencyRequested(const QList<QUuid>& components, bool transparent);
    void configurationRequested(const QUuid& component, const QString& name);
    void componentRenameRequested(const QUuid& component, const QString& name);
    void componentDeleteRequested(const QList<QUuid>& components);
    void mateEditRequested(const QUuid& mate);
    void mateSuppressRequested(const QList<QUuid>& mates, bool suppressed);
    void mateFlipRequested(const QUuid& mate);
    void mateRenameRequested(const QUuid& mate, const QString& name);
    void mateDeleteRequested(const QList<QUuid>& mates);
    void patternEditRequested(const QUuid& pattern);
    void patternSuppressRequested(const QUuid& pattern, bool suppressed);
    void patternFillRequested(const QUuid& pattern); // the copies left out back in
    void patternRenameRequested(const QUuid& pattern, const QString& name);
    void patternDeleteRequested(const QUuid& pattern);
    void explodeRequested(const QUuid& view, bool explode); // show it exploded, or collapse it
    void explodedEditRequested(const QUuid& view);
    void explodedRenameRequested(const QUuid& view, const QString& name);
    void explodedDeleteRequested(const QUuid& view);

private:
    void rebuild();
    void showContextMenu(const QPoint& pos);
    QTreeWidgetItem* addNode(QTreeWidgetItem* parent, int kind, const QString& id, const QString& text,
                             const QString& iconName);

    QPointer<assembly::AssemblyDocument> m_document;
    QTreeWidget* m_tree;
    QLabel* m_empty;
    bool m_syncing = false; // selection set from outside: no signals
};

} // namespace bl::ui
