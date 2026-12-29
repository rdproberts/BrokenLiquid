#pragma once

#include "core/SixAxis.h"
#include "drawing/Display.h"
#include "drawing/DrawingDocument.h"

#include <QList>
#include <QPixmap>
#include <QPointF>
#include <QPointer>
#include <QUuid>
#include <QWidget>

#include <optional>
#include <vector>

class QTabBar;
class QTimer;

namespace bl::ui {

// What is under the mouse on a sheet.
struct SheetHit {
    QUuid view;       // the view the place is in (or the line belongs to); null: the sheet
    QUuid annotation; // the annotation there, if any
    int line = -1;    // the view's projected line there
    bool cutting = false; // on the cutting line or detail circle of `view`
    drawing::P2 at;   // sheet coordinates
    // On or near a picked point of `line`: one of its ends, or the middle of a circle.
    std::optional<drawing::P2> snap;

    bool empty() const { return view.isNull() && annotation.isNull(); }
};

// A running command that takes picks on the sheet.
class SheetTool {
public:
    virtual ~SheetTool() = default;

    enum Wanted { Nothing = 0, Lines = 1, Views = 2, Annotations = 4 };
    virtual int wanted() const { return Nothing; } // what lights up under the mouse
    virtual void sheetMoved(const SheetHit&) {}
    virtual void sheetClicked(const SheetHit&) {}
    virtual void sheetLeft() {}
    // Not found under the mouse: what the command is placing follows it.
    virtual bool ignores(const QUuid& /*viewOrAnnotation*/) const { return false; }
    // Drawn on top of the sheet, in the accent colour.
    virtual std::vector<drawing::Item> overlay() const { return {}; }
};

// The graphics area of a drawing: the sheet on grey, with zoom and pan as in the 3D view, views and
// annotations that light up, can be selected and dragged, and a tab for each sheet below.
class SheetView : public QWidget {
    Q_OBJECT
public:
    explicit SheetView(drawing::DrawingDocument* document, QWidget* parent = nullptr);

    drawing::DrawingDocument* document() const { return m_document; }

    // What the View Palette drags: the number of a drawing::Orientation as text.
    static constexpr const char* kViewMime = "application/x-brokenliquid-view";

    void fit();
    void zoomBy(double factor); // about the middle
    void navigate(const sixaxis::Motion& step, bool first);
    void armZoomArea();         // the next drag zooms into a rectangle
    bool previousView();
    void setReverseWheelZoom(bool reverse) { m_reverseWheel = reverse; }
    void setBackground(const QColor& color);

    QList<QUuid> selection() const { return m_selection; } // views and annotations of the sheet shown
    void setSelection(const QList<QUuid>& ids);
    void clearSelection() { setSelection({}); }

    // While set, clicks go to the tool and nothing is dragged.
    void setTool(SheetTool* tool);
    SheetTool* tool() const { return m_tool; }

    drawing::P2 toSheet(QPointF pixel) const;
    QPointF toPixel(drawing::P2 p) const;
    SheetHit hitAt(QPointF pixel) const;

signals:
    void selectionChanged();
    void editRequested(const QUuid& item); // double-clicked
    void sheetEditRequested();             // double-clicked beside everything
    void deleteRequested(const QList<QUuid>& items);
    void contextMenuRequested(const QPoint& global, const SheetHit& hit);
    void sheetMenuRequested(const QPoint& global, int sheet);
    void firstPaint();
    void viewDragged(int orientation); // a standard view comes in: start the command that places it
    void viewDragEnded();              // it left again

protected:
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dragMoveEvent(QDragMoveEvent* event) override;
    void dragLeaveEvent(QDragLeaveEvent* event) override;
    void dropEvent(QDropEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    bool event(QEvent* event) override;

private:
    struct Placement { // how the sheet lies in the widget
        double scale = 0.0;
        QPointF origin; // the sheet's lower left corner, in pixels
    };
    QRectF area() const; // above the tabs
    void rebuild();
    void updateTabs();
    void setPlacement(double scale, QPointF origin);
    void rememberPlacement();
    void zoomAt(const QPointF& at, double factor); // what is there stays there
    void renderSheet();
    void move(QPointF pixel);
    void drag(QPointF pixel);
    void endDrag(bool keep);
    QUuid ownerAt(const SheetHit& hit) const;
    std::vector<drawing::Item> itemsFor(const QUuid& owner) const;

    QPointer<drawing::DrawingDocument> m_document;
    QTabBar* m_tabs;
    QTimer* m_sharpen; // draws the sheet again at the new scale once zooming pauses
    drawing::Display m_display;
    std::vector<drawing::Box2> m_boxes; // of its items
    QPixmap m_pixmap;                   // the sheet, as the widget shows it at m_drawn
    Placement m_drawn;
    bool m_stale = true;

    double m_scale = 0.0; // pixels per mm; 0: to be fitted
    QPointF m_origin;
    std::vector<Placement> m_previous;
    bool m_reverseWheel = false;
    QColor m_background{0xd5, 0xda, 0xe0};

    QList<QUuid> m_selection;
    SheetHit m_hover;
    SheetTool* m_tool = nullptr;

    enum class Drag { None, Pan, Pending, Items, ZoomArea };
    Drag m_drag = Drag::None;
    bool m_zoomArea = false;
    bool m_painted = false;
    QPointF m_pressed, m_last;
    SheetHit m_pressedHit;
    QPointF m_wantedDrag; // where the mouse got to since the last step
    bool m_dragWaiting = false;
};

} // namespace bl::ui
