#pragma once

// The layout of a board on a canvas. It follows the design once it has been shown, and sends again only what has changed. How
// it is looked at (layers, colours, what clicks take, the grid) is the user's, kept in the settings for all boards.

#include "ui/board/LayoutPage.h"
#include "ui/electrical/SheetCanvas.h"

class QTimer;

namespace bl::ui {

class ChoiceLink;

class LayoutView : public SheetCanvas {
    Q_OBJECT
public:
    explicit LayoutView(board::BoardDocument* document, QWidget* parent = nullptr);

    board::BoardDocument* document() const { return m_owner.document(); }
    const LayoutPage& layout() const { return m_owner; }
    const board::LayoutScene& upToDate(); // what is on the board now, also while nobody looks at this view
    QStringList pageNames() const { return m_owner.pageNames(); }

    void changeLook(const std::function<void(board::Look&)>& change);
    void setFilter(const board::LayoutFilter& filter);
    void setSnapping(const board::SnapTo& to);
    void setMeasure(std::optional<LayoutPage::Measure> measure);
    void setDraft(std::optional<board::AreaDraft> draft); // the boundary a tool is at
    void setRoute(std::optional<board::RouteDraft> route); // the tracks and vias a tool is at
    // Whether copper areas are filled again after each change, on all boards.
    void setFillsByItself(bool on);
    bool isSlowFill() const { return m_owner.copper.filling; } // it takes so long that it is told
    void setRings(std::vector<planar::Point> at); // round pads that a dialog speaks of
    void setFound(std::vector<planar::Point> at); // differences between the files for a factory and the board
    void centreOn(planar::Point at);
    void showAll(const planar::Bounds& box); // moves the board, or shows all of it, if some of this cannot be seen

    void selectAll(); // that is visible and that a click would take
    void light(const QUuid& net);
    bool reveal(const QUuid& component); // its parts selected; false: none is on the board
    bool bringUp(const board::Chosen& chosen); // selected or lit up, and where it can be seen. False: nothing of it is on the board
    // Sets a property of what is selected.
    void setProperty(const board::Property& property, const QVariant& value);

signals:
    void lookChanged();     // or the filter, or the snapping
    void contentsChanged(); // the design has been followed
    void pointedAt(const QString& where); // empty: the pointer has left
    void pageRequested(const QUuid& page);
    void solidRequested(); // the board in 3D
    void said(const QString& text); // for the status bar

protected:
    void showEvent(QShowEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    struct Owner : LayoutPage {
        Owner(LayoutView& view, board::BoardDocument* document) : LayoutPage(document), view(view) {}
        QStringList pageNames() const override; // with those of the circuit, and the one in 3D
        int pageIndex() const override;
        bool goElsewhere(int index) override;
        void clicked(const SheetHit& hit, double reach) override;
        LayoutView& view;
    };
    void follow();
    void keep(); // in the settings
    void light(const board::Chosen& chosen, bool bring); // what was picked elsewhere
    void choose(const board::Chosen& pad = {});          // what is picked here

    void copperChanged();

    Owner m_owner;
    ChoiceLink* m_link;
    bool m_behind = true;
    QTimer* m_slowFill;
};

} // namespace bl::ui
