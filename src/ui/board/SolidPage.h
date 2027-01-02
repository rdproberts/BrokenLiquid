#pragma once

#include "board/Chosen.h"

#include <AIS_InteractiveObject.hxx>

#include <QWidget>

class QTabBar;

namespace bl::board {
class BoardDocument;
}

namespace bl::render {
class OcctViewer;
}

namespace bl::ui {

class ChoiceLink;
class CommandRegistry;
class DocumentView;
class LayoutView;

// Looks at a board as at one that lies on a table, and shows all of it. `below`: turned over, left to right.
void lookAtBoard(render::OcctViewer& viewer, bool below = false);

// The board of a circuit board's tab in three dimensions, with the row of tabs its pages and its layout have below. It
// follows the design as long as it is shown. Chosen parts are selected, and chosen nets and pins shine through the board.
class SolidPage : public QWidget {
    Q_OBJECT
public:
    SolidPage(LayoutView* layout, CommandRegistry& registry, QWidget* parent);

    DocumentView* view() const { return m_view; }
    void updateTabs(const QStringList& names); // the last is its own

    QUuid picked() const;               // the component whose body is picked; null: none
    bool pick(const QUuid& component);  // false: it has no body here
    bool bringUp(const board::Chosen& chosen); // where it can be seen. False: nothing of it is on the board
    bool isLit() const { return !m_copper.IsNull(); } // copper of a net, or a pad

signals:
    void pageRequested(int index); // another one
    void tabMenuRequested(const QPoint& global, int index);

protected:
    void showEvent(QShowEvent* event) override;
    void hideEvent(QHideEvent* event) override;

private:
    board::SolidShows light(const board::Chosen& chosen, bool bring);
    void lay(const std::vector<doc::PrintLayer>& copper); // over the board; none: takes it away
    void look(const board::Chosen& chosen, bool below);   // so that it can be seen
    void choose();                                        // what is picked here

    board::BoardDocument* m_document;
    LayoutView* m_layout; // knows where the copper is
    DocumentView* m_view;
    QTabBar* m_tabs;
    ChoiceLink* m_link;
    board::Chosen m_own; // nets and pins picked here
    Handle(AIS_InteractiveObject) m_copper;
};

} // namespace bl::ui
