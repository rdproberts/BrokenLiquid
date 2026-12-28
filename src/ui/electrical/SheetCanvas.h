#pragma once

#include "core/SixAxis.h"
#include "ui/electrical/CanvasPage.h"

#include <QPixmap>
#include <QWidget>

class QTabBar;
class QTimer;

namespace bl::ui {

// The owner outlives the canvas. Call rebuild after loading the first page and on structural edits.
class SheetCanvas : public QWidget, protected CanvasPage {
    Q_OBJECT
public:
    explicit SheetCanvas(SheetOwner& owner, QWidget* parent = nullptr);

    void rebuild();
    void pageChanged();
    void setGrid(double pitch);
    void updateItems(std::span<const SheetChange> changes);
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

protected:
    bool switchingPage() const { return m_switching; }
    void paintEvent(QPaintEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void leaveEvent(QEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private:
    struct Placement { // how the sheet lies in the widget
        double scale = 0.0;
        QPointF origin; // the sheet's lower left corner, in pixels
    };
    QRectF area() const; // above the tabs
    void updateTabs();
    void setPlacement(double scale, QPointF origin);
    void rememberPlacement();
    void renderSheet();
    void move(QPointF pixel);
    void drag(QPointF pixel);
    void endDrag(bool keep);
    QUuid ownerAt(const SheetHit& hit) const;
    std::vector<drawing::Item> itemsFor(const QUuid& owner) const;

    QTabBar* m_tabs;
    QTimer* m_sharpen; // draws the sheet again at the new scale once zooming pauses
    QPixmap m_pixmap;                   // the sheet, as the widget shows it at m_drawn
    Placement m_drawn;
    bool m_stale = true;
    double m_lastPaintMs = 0.0;

    double m_scale = 0.0; // pixels per mm; 0: to be fitted
    QPointF m_origin;
    std::vector<Placement> m_previous;
    bool m_reverseWheel = false;
    QColor m_background{0xd5, 0xda, 0xe0};

    bool m_switching = false;
    SheetHit m_hover;
    SheetTool* m_tool = nullptr;

    enum class Drag { None, Pan, Pending, Items, Rectangle, ZoomArea };
    Drag m_drag = Drag::None;
    bool m_zoomArea = false;
    bool m_painted = false;
    QPointF m_pressed, m_last;
    SheetHit m_pressedHit;
    QPointF m_wantedDrag; // where the mouse got to since the last step
    bool m_dragWaiting = false;
};

} // namespace bl::ui
