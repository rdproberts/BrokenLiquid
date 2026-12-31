#pragma once

#include <QUuid>
#include <QWidget>

class QTabBar;

namespace bl::board {
class BoardDocument;
}

namespace bl::render {
class OcctViewer;
}

namespace bl::ui {

class CommandRegistry;
class DocumentView;

// Looks at a board as at one that lies on a table, and shows all of it. `below`: turned over, left to right.
void lookAtBoard(render::OcctViewer& viewer, bool below = false);

// The board of a circuit board's tab in three dimensions, with the row of tabs its pages and its layout have below. It
// follows the design as long as it is shown.
class SolidPage : public QWidget {
    Q_OBJECT
public:
    SolidPage(board::BoardDocument* document, CommandRegistry& registry, QWidget* parent);

    DocumentView* view() const { return m_view; }
    void updateTabs(const QStringList& names); // the last is its own

    QUuid picked() const;               // the component whose body is picked; null: none
    bool pick(const QUuid& component);  // false: it has no body here

signals:
    void pageRequested(int index); // another one
    void tabMenuRequested(const QPoint& global, int index);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    board::BoardDocument* m_document;
    DocumentView* m_view;
    QTabBar* m_tabs;
};

} // namespace bl::ui
