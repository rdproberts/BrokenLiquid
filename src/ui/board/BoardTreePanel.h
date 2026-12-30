#pragma once

#include "board/BoardDocument.h"

#include <QPointer>
#include <QWidget>

class QLabel;
class QTreeWidget;
class QTreeWidgetItem;

namespace bl::ui {

// A circuit board's tree: its pages, components and nets, with what is known of the selected one below it. Like the other
// trees the panel only asks; the main window turns requests into undoable transactions.
class BoardTreePanel : public QWidget {
    Q_OBJECT
public:
    explicit BoardTreePanel(QWidget* parent = nullptr);

    void setDocument(board::BoardDocument* document); // null: empty panel
    void showProblems(); // the first of them, with all of them open
    void select(const QUuid& id); // a page, a component or a net; picked() is not sent. Null: nothing
    QUuid net() const;            // that is selected; null: none

signals:
    void pagePicked(const QUuid& page);
    void componentPicked(const QUuid& component);
    void netPicked(const QUuid& net);
    void netEditRequested(const QUuid& net);
    void problemPicked(const QUuid& page, const QUuid& item);
    void componentEditRequested(const QUuid& component);
    void pieceRequested(const QUuid& component, int unit); // to be placed
    void formPicked(const QUuid& sketch); // the outline or a keep-out, or what a problem is with
    void formEditRequested(const QUuid& sketch);
    void formDeleteRequested(const QUuid& sketch);
    void pageAddRequested();
    void pageEditRequested(const QUuid& page);
    void pageMoveRequested(const QUuid& page, int by); // so many places down
    void renameRequested(const QUuid& page, const QString& name);
    void deleteRequested(const QUuid& page);

private:
    void rebuild();
    void showSelected();
    void showContextMenu(const QPoint& pos);

    QPointer<board::BoardDocument> m_document;
    QTreeWidget* m_tree;
    QLabel* m_properties;
    QLabel* m_empty;
};

} // namespace bl::ui
