#pragma once

#include "drawing/DrawingDocument.h"

#include <QList>
#include <QPointer>
#include <QUuid>
#include <QWidget>

class QLabel;
class QTreeWidget;
class QTreeWidgetItem;

namespace bl::ui {

// "Dimension", "Hole callout", ... for lists.
QString annotationName(const drawing::Annotation& n);

// The drawing's tree (PLAN.md 7.4): its sheets, the views on each (the ones made from a view below it)
// and the tables; annotations that lost what they were on are listed with their view. Like the other
// trees the panel only asks; the main window turns requests into undoable transactions.
class DrawingTreePanel : public QWidget {
    Q_OBJECT
public:
    explicit DrawingTreePanel(QWidget* parent = nullptr);

    void setDocument(drawing::DrawingDocument* document); // null: empty panel

    void setSelectedItems(const QList<QUuid>& ids); // from the sheet; emits nothing

signals:
    void itemSelectionChanged(const QList<QUuid>& ids); // views and annotations of the sheet shown
    void editRequested(const QUuid& item);
    void openModelRequested(const QUuid& view);
    void renameRequested(const QUuid& item, const QString& name); // a view or a sheet
    void deleteRequested(const QList<QUuid>& items);
    void sheetPropertiesRequested(int sheet);
    void sheetDeleteRequested(int sheet);
    void sheetAddRequested();

private:
    void rebuild();
    void showContextMenu(const QPoint& pos);
    QTreeWidgetItem* addNode(QTreeWidgetItem* parent, int kind, const QUuid& id, const QString& text,
                             const QString& iconName);
    QList<QUuid> selectedIds() const;

    QPointer<drawing::DrawingDocument> m_document;
    QTreeWidget* m_tree;
    QLabel* m_empty;
    bool m_syncing = false;
};

} // namespace bl::ui
