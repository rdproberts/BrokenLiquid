#pragma once

// The layout of a board on a canvas. It follows the design once it has been shown, and sends again only what has changed. How
// it is looked at (layers, colours, what clicks take, the grid) is the user's, kept in the settings for all boards.

#include "ui/board/LayoutPage.h"
#include "ui/electrical/SheetCanvas.h"

namespace bl::ui {

class LayoutView : public SheetCanvas {
    Q_OBJECT
public:
    explicit LayoutView(board::BoardDocument* document, QWidget* parent = nullptr);

    board::BoardDocument* document() const { return m_owner.document(); }
    const LayoutPage& layout() const { return m_owner; }

    void changeLook(const std::function<void(board::Look&)>& change);
    void setFilter(const board::LayoutFilter& filter);
    void setSnapping(const board::SnapTo& to);
    void setMeasure(std::optional<LayoutPage::Measure> measure);

    void selectAll(); // that is visible and that a click would take
    void light(const QUuid& net);
    bool reveal(const QUuid& component); // its parts selected; false: none is on the board
    // Sets a property of what is selected.
    void setProperty(const board::Property& property, const QVariant& value);

signals:
    void lookChanged();     // or the filter, or the snapping
    void contentsChanged(); // the design has been followed
    void pointedAt(const QString& where); // empty: the pointer has left
    void pageRequested(const QUuid& page);
    void said(const QString& text); // for the status bar

protected:
    void showEvent(QShowEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;

private:
    struct Owner : LayoutPage {
        Owner(LayoutView& view, board::BoardDocument* document) : LayoutPage(document), view(view) {}
        QStringList pageNames() const override;
        int pageIndex() const override;
        bool goElsewhere(int index) override;
        void clicked(const SheetHit& hit, double reach) override;
        LayoutView& view;
    };
    void follow();
    void keep(); // in the settings

    Owner m_owner;
    bool m_behind = true;
};

} // namespace bl::ui
