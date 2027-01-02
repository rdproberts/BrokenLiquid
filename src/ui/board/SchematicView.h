#pragma once

// The pages of a circuit on a sheet canvas: it shows them, and moves what is dragged. Everything else is asked for with signals.

#include "ui/board/SchematicPage.h"
#include "ui/electrical/SheetCanvas.h"

class QMenu;

namespace bl::ui {

class ChoiceLink;

class SchematicView : public SheetCanvas {
    Q_OBJECT
public:
    explicit SchematicView(board::BoardDocument* document, QWidget* parent = nullptr);

    board::BoardDocument* document() const { return m_owner.document(); }
    QUuid page() const { return m_owner.shown(); }
    void showPage(const QUuid& page);
    void reveal(const QUuid& component); // the first page it is drawn on, with its symbols selected
    void revealItem(const QUuid& item);  // anything on a page
    bool bringUp(const board::Chosen& chosen); // on the page that shows it best, selected or lit up. False: it is on none
    const SchematicPage& shownPage() const { return m_owner; }
    void say(const QString& text, bool warns = false); // at the top of the page, while a tool is at work
    void go(const PageJumps::Jump& jump); // to where a signal goes on
    void addPlaces(QMenu& menu, const QUuid& name); // everywhere it goes on, to go there

signals:
    void pageShown(const QUuid& page);
    void layoutRequested(); // its tab stands behind those of the pages
    void solidRequested();  // and this one behind that

private:
    void bring(const board::Page& page, const QUuid& item);
    void bring(const planar::Bounds& box, double scale);
    void light(const board::Chosen& chosen, bool bring); // what was picked elsewhere
    void choose(const SheetHit* clicked = nullptr, double reach = 0.0); // what is picked here
    void showEvent(QShowEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    bool event(QEvent* event) override;
    struct Owner : SchematicPage {
        Owner(SchematicView& view, board::BoardDocument* document);
        QStringList pageNames() const override;
        void activatePage(int index) override;
        bool goElsewhere(int index) override;
        void clicked(const SheetHit& hit, double reach) override { view.choose(&hit, reach); }
        SchematicView& view;
    };
    Owner m_owner;
    ChoiceLink* m_link;
};

} // namespace bl::ui
