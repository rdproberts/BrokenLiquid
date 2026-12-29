#include "ui/SheetView.h"

#include "drawing/Arrange.h"
#include "drawing/Curves.h"
#include "drawing/Output.h"
#include "sketch/Geometry.h"
#include "ui/Theme.h"

#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMimeData>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QPainter>
#include <QTabBar>
#include <QTimer>
#include <QToolTip>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>

namespace bl::ui {

using drawing::Box2;
using drawing::Curve2;
using drawing::Item;
using drawing::Label;
using drawing::P2;

namespace {

constexpr double kReach = 6.0;      // pixels
constexpr double kViewMargin = 3.0; // mm round a view's lines that still count as the view

} // namespace

SheetView::SheetView(drawing::DrawingDocument* document, QWidget* parent)
    : QWidget(parent), m_document(document), m_tabs(new QTabBar(this)), m_sharpen(new QTimer(this)) {
    setObjectName(QStringLiteral("SheetView"));
    setMouseTracking(true);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(200, 150);
    m_tabs->setObjectName(QStringLiteral("SheetTabs"));
    m_tabs->setShape(QTabBar::RoundedSouth);
    m_tabs->setExpanding(false);
    m_tabs->setDocumentMode(true);
    m_tabs->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tabs->setFocusPolicy(Qt::NoFocus);
    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
        if (m_document && index >= 0) {
            m_document->setSheetIndex(index);
        }
    });
    connect(m_tabs, &QWidget::customContextMenuRequested, this,
            [this](const QPoint& at) { emit sheetMenuRequested(m_tabs->mapToGlobal(at), m_tabs->tabAt(at)); });
    m_sharpen->setSingleShot(true);
    connect(m_sharpen, &QTimer::timeout, this, [this] {
        m_stale = true;
        update();
    });
    connect(document, &doc::DocumentBase::modelChanged, this, &SheetView::rebuild);
    connect(document, &drawing::DrawingDocument::sheetChanged, this, [this] {
        m_selection.clear();
        m_previous.clear();
        m_scale = 0.0;
        rebuild();
        emit selectionChanged();
    });
    connect(document, &doc::DocumentBase::titleChanged, this, &SheetView::rebuild); // the title block shows it
    rebuild();
}

QRectF SheetView::area() const { return QRectF(0, 0, width(), height() - m_tabs->height()); }

void SheetView::rebuild() {
    if (!m_document) {
        return;
    }
    const drawing::Sheet& sheet = m_document->sheet();
    const bool otherSize = std::abs(m_display.width - sheet.width()) > 1e-6 || std::abs(m_display.height - sheet.height()) > 1e-6;
    m_display = drawing::displayOf(m_document->model(), sheet, m_document->title());
    m_boxes.clear();
    m_boxes.reserve(m_display.items.size());
    for (const Item& item : m_display.items) {
        m_boxes.push_back(item.box());
    }
    const qsizetype before = m_selection.size();
    m_selection.removeIf([&sheet](const QUuid& id) { return !sheet.view(id) && !sheet.annotation(id); });
    m_hover = {};
    if (otherSize) {
        m_scale = 0.0;
    }
    m_stale = true;
    updateTabs();
    update();
    if (m_selection.size() != before) {
        emit selectionChanged();
    }
}

void SheetView::updateTabs() {
    const QSignalBlocker quiet(m_tabs);
    const std::vector<drawing::Sheet>& sheets = m_document->model().sheets;
    while (m_tabs->count() > static_cast<int>(sheets.size())) {
        m_tabs->removeTab(m_tabs->count() - 1);
    }
    for (int i = 0; i < static_cast<int>(sheets.size()); ++i) {
        if (i >= m_tabs->count()) {
            m_tabs->addTab(sheets[i].name);
        } else if (m_tabs->tabText(i) != sheets[i].name) {
            m_tabs->setTabText(i, sheets[i].name);
        }
    }
    m_tabs->setCurrentIndex(m_document->sheetIndex());
}

// --- Zoom and pan -------------------------------------------------------------------------------------------

P2 SheetView::toSheet(QPointF pixel) const {
    return m_scale > 0.0 ? P2{(pixel.x() - m_origin.x()) / m_scale, (m_origin.y() - pixel.y()) / m_scale} : P2{};
}

QPointF SheetView::toPixel(P2 p) const { return {m_origin.x() + p.x * m_scale, m_origin.y() - p.y * m_scale}; }

void SheetView::setPlacement(double scale, QPointF origin) {
    m_scale = std::clamp(scale, 0.05, 400.0);
    m_origin = origin;
    update();
}

void SheetView::rememberPlacement() {
    if (m_scale > 0.0) {
        m_previous.push_back({m_scale, m_origin});
        if (m_previous.size() > 50) {
            m_previous.erase(m_previous.begin());
        }
    }
}

bool SheetView::previousView() {
    if (m_previous.empty()) {
        return false;
    }
    const Placement p = m_previous.back();
    m_previous.pop_back();
    setPlacement(p.scale, p.origin);
    return true;
}

void SheetView::fit() {
    const QRectF room = area().adjusted(16, 16, -16, -16);
    if (room.width() < 10.0 || room.height() < 10.0 || m_display.width <= 0.0) {
        return;
    }
    if (m_scale > 0.0) {
        rememberPlacement();
    }
    const double scale = std::min(room.width() / m_display.width, room.height() / m_display.height);
    setPlacement(scale, {room.center().x() - 0.5 * m_display.width * scale, room.center().y() + 0.5 * m_display.height * scale});
}

void SheetView::zoomBy(double factor) {
    rememberPlacement();
    const QPointF middle = area().center();
    const P2 fixed = toSheet(middle);
    const double scale = std::clamp(m_scale * factor, 0.05, 400.0);
    setPlacement(scale, {middle.x() - fixed.x * scale, middle.y() + fixed.y * scale});
}

void SheetView::navigate(const sixaxis::Motion& step, bool first) {
    if (m_scale <= 0) return;
    if (first) rememberPlacement();
    const QPointF middle = area().center();
    const double scale = std::clamp(m_scale * std::exp(step.zoom), 0.05, 400.);
    const QPointF pan = QPointF(step.x, -step.y) * area().height();
    setPlacement(scale, middle + (m_origin - middle) * (scale / m_scale) + pan);
}

void SheetView::armZoomArea() {
    m_zoomArea = true;
    setCursor(Qt::CrossCursor);
}

void SheetView::setBackground(const QColor& color) {
    m_background = color;
    m_stale = true;
    update();
}

void SheetView::zoomAt(const QPointF& at, double factor) {
    if (m_scale <= 0.0) {
        return;
    }
    if (!m_sharpen->isActive()) { // one entry per burst of steps
        rememberPlacement();
    }
    const P2 fixed = toSheet(at);
    const double scale = std::clamp(m_scale * factor, 0.05, 400.0);
    setPlacement(scale, {at.x() - fixed.x * scale, at.y() + fixed.y * scale});
    m_sharpen->start(120);
}

void SheetView::wheelEvent(QWheelEvent* event) {
#ifdef Q_OS_MACOS
    if (event->phase() != Qt::NoScrollPhase) { // two fingers on a trackpad move the sheet, with Cmd they zoom
        const QPointF by = (event->inverted() ? 1.0 : -1.0) * QPointF(event->pixelDelta());
        if (event->phase() != Qt::ScrollMomentum && m_scale > 0.0 && !by.isNull()) {
            if (event->modifiers() & Qt::ControlModifier) {
                zoomAt(event->position(), std::exp(-0.005 * by.y()));
            } else {
                if (!m_sharpen->isActive()) {
                    rememberPlacement();
                }
                setPlacement(m_scale, m_origin + by);
                m_sharpen->start(120);
            }
        }
        event->accept();
        return;
    }
#endif
    const double steps = (m_reverseWheel ? -1.0 : 1.0) * event->angleDelta().y() / 120.0;
    if (steps == 0.0 || m_scale <= 0.0) {
        return;
    }
    zoomAt(event->position(), std::pow(1.2, steps));
    event->accept();
}

void SheetView::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    const int tall = m_tabs->sizeHint().height();
    m_tabs->setGeometry(0, height() - tall, width(), tall);
    const QSize old = event->oldSize();
    if (m_scale > 0.0 && old.isValid()) { // the same part of the sheet stays in the middle
        m_origin += QPointF(0.5 * (width() - old.width()), 0.5 * (height() - old.height()));
    }
    m_stale = true;
}

// --- Painting -----------------------------------------------------------------------------------------------

void SheetView::renderSheet() {
    const qreal ratio = devicePixelRatioF();
    const QSize size = (area().size() * ratio).toSize();
    if (m_pixmap.size() != size) {
        m_pixmap = QPixmap(size);
    }
    m_pixmap.setDevicePixelRatio(ratio);
    QPainter p(&m_pixmap);
    p.setRenderHint(QPainter::Antialiasing);
    p.fillRect(area(), m_background);
    const QRectF paper(toPixel({0.0, m_display.height}), toPixel({m_display.width, 0.0}));
    p.fillRect(paper.translated(3, 3), QColor(0, 0, 0, 60));
    p.fillRect(paper, Qt::white);
    p.translate(m_origin);
    p.scale(m_scale, -m_scale);
    drawing::PaintOptions options;
    options.minWidth = 1.0 / m_scale;
    const drawing::Sheet& sheet = m_document->sheet();
    QHash<QUuid, QColor> marked;
    for (const drawing::Annotation& n : sheet.annotations) {
        if (n.state == drawing::AnnotationState::Dangling) {
            marked.insert(n.id, QColor(0xd0, 0x30, 0x30));
        } else if (n.state == drawing::AnnotationState::Warning) {
            marked.insert(n.id, QColor(0xb0, 0x74, 0x08));
        }
    }
    for (const drawing::View& v : sheet.views) {
        if (v.state == drawing::ViewState::Missing || v.state == drawing::ViewState::Failed) {
            marked.insert(v.id, QColor(0x80, 0x80, 0x80));
        }
    }
    if (!marked.isEmpty()) {
        options.color = [&marked](const Item& item) { return marked.value(item.owner); };
    }
    drawing::paint(p, m_display, options);
    m_drawn = {m_scale, m_origin};
    m_stale = false;
}

std::vector<Item> SheetView::itemsFor(const QUuid& owner) const {
    std::vector<Item> out;
    for (const Item& item : m_display.items) {
        if (item.owner == owner) {
            out.push_back(item);
        }
    }
    return out;
}

void SheetView::paintEvent(QPaintEvent*) {
    if (!m_document) {
        return;
    }
    if (m_scale <= 0.0) {
        fit();
        m_stale = true;
    }
    const bool moved = m_drawn.scale != m_scale || m_drawn.origin != m_origin;
    static double slowest = 0.0; // ms the last drawing took: slow sheets are drawn again when the mouse rests
    if (m_stale || (moved && (slowest < 15.0 || !m_sharpen->isActive()))) {
        QElapsedTimer timer;
        timer.start();
        renderSheet();
        slowest = static_cast<double>(timer.nsecsElapsed()) / 1e6;
    }
    QPainter p(this);
    p.fillRect(rect(), m_background);
    p.setClipRect(area());
    if (m_drawn.scale == m_scale && m_drawn.origin == m_origin) {
        p.drawPixmap(QPointF(0, 0), m_pixmap);
    } else {
        const double k = m_scale / m_drawn.scale;
        p.save();
        p.translate(m_origin - m_drawn.origin * k);
        p.scale(k, k);
        p.drawPixmap(QPointF(0, 0), m_pixmap);
        p.restore();
    }

    p.setRenderHint(QPainter::Antialiasing);
    const ThemeColors colors = themeColors(ThemeKind::Light); // on white paper
    const auto onSheet = [&](const QColor& color, const std::vector<Item>& items) {
        p.save();
        p.translate(m_origin);
        p.scale(m_scale, -m_scale);
        drawing::PaintOptions options;
        options.minWidth = 1.0 / m_scale;
        options.extraWidth = 1.0 / m_scale;
        options.color = [&color](const Item&) { return color; };
        drawing::paint(p, items, options);
        p.restore();
    };
    const drawing::Sheet& sheet = m_document->sheet();
    const auto frame = [&](const drawing::View& v, const QColor& color, Qt::PenStyle style) {
        const Box2 box = v.box().grown(kViewMargin);
        if (!box.isEmpty()) {
            p.setPen(QPen(color, 1.4, style));
            p.setBrush(Qt::NoBrush);
            p.drawRect(QRectF(toPixel({box.x0, box.y1}), toPixel({box.x1, box.y0})));
        }
    };
    const auto show = [&](const QUuid& id, const QColor& color, Qt::PenStyle style) {
        if (const drawing::View* v = sheet.view(id)) {
            frame(*v, color, style);
        } else {
            onSheet(color, itemsFor(id));
        }
    };
    // Under the mouse.
    const int wanted = m_tool ? m_tool->wanted() : SheetTool::Views | SheetTool::Annotations;
    if (m_drag == Drag::None) {
        if ((wanted & SheetTool::Lines) && m_hover.line >= 0) {
            std::vector<Item> line;
            for (const Item& item : m_display.items) {
                if (item.owner == m_hover.view && item.line == m_hover.line) {
                    line.push_back(item);
                }
            }
            onSheet(colors.warning, line);
            if (m_hover.snap) {
                const QPointF at = toPixel(*m_hover.snap);
                p.setPen(QPen(colors.warning, 1.6));
                p.setBrush(Qt::white);
                p.drawRect(QRectF(at - QPointF(4, 4), QSizeF(8, 8)));
            }
        } else if ((wanted & SheetTool::Annotations) && !m_hover.annotation.isNull()) {
            show(m_hover.annotation, colors.warning, Qt::DashLine);
        } else if ((wanted & SheetTool::Views) && m_hover.cutting) {
            std::vector<Item> items;
            for (const Item& item : m_display.items) {
                if (item.owner == m_hover.view && item.layer == drawing::Layer::Cutting) {
                    items.push_back(item);
                }
            }
            onSheet(colors.warning, items);
        } else if ((wanted & SheetTool::Views) && !m_hover.view.isNull()) {
            show(m_hover.view, colors.warning, Qt::DashLine);
        }
    }
    for (const QUuid& id : m_selection) {
        show(id, colors.selection, Qt::SolidLine);
    }
    if (m_tool) {
        onSheet(colors.accent.darker(120), m_tool->overlay());
    }
    if (m_drag == Drag::ZoomArea) {
        p.setPen(QPen(colors.selection, 1.0, Qt::DashLine));
        p.setBrush(QColor(colors.selection.red(), colors.selection.green(), colors.selection.blue(), 24));
        p.drawRect(QRectF(m_pressed, m_last).normalized());
    }
    if (!m_painted) {
        m_painted = true;
        QTimer::singleShot(0, this, &SheetView::firstPaint);
    }
}

// --- What is under the mouse ----------------------------------------------------------------------------------

SheetHit SheetView::hitAt(QPointF pixel) const {
    SheetHit hit;
    if (!m_document || m_scale <= 0.0) {
        return hit;
    }
    hit.at = toSheet(pixel);
    const double reach = kReach / m_scale;
    const drawing::Sheet& sheet = m_document->sheet();
    const int wanted = m_tool ? m_tool->wanted() : SheetTool::Views | SheetTool::Annotations;

    double nearestNote = 1e300, nearestLine = 1e300;
    QUuid lineView, cuttingView;
    for (size_t i = 0; i < m_display.items.size(); ++i) {
        const Item& item = m_display.items[i];
        if (item.owner.isNull() || !m_boxes[i].grown(reach).contains(hit.at) || (m_tool && m_tool->ignores(item.owner))) {
            continue;
        }
        double d = 1e300;
        if (const Curve2* c = std::get_if<Curve2>(&item.shape)) {
            d = drawing::distanceTo(*c, hit.at);
        } else {
            d = m_boxes[i].contains(hit.at) ? 0.0 : 0.9 * reach; // a text, an arrow head
        }
        if (d > reach) {
            continue;
        }
        if (sheet.view(item.owner)) {
            if (item.layer == drawing::Layer::Cutting) {
                cuttingView = item.owner;
            }
            // Hidden and smooth lines only where there is nothing better.
            const double handicap = item.layer == drawing::Layer::Visible ? 0.0 : 0.5 * reach;
            if (item.line >= 0 && d + handicap < nearestLine) {
                nearestLine = d + handicap;
                hit.line = item.line;
                lineView = item.owner;
            }
        } else if (d <= nearestNote) {
            nearestNote = d;
            hit.annotation = item.owner;
        }
    }
    // Anywhere in a table or a balloon.
    if (hit.annotation.isNull()) {
        for (const drawing::Annotation& n : sheet.annotations) {
            if ((n.type != drawing::AnnotationType::Table && n.type != drawing::AnnotationType::Balloon) ||
                (m_tool && m_tool->ignores(n.id))) {
                continue;
            }
            Box2 box;
            for (size_t i = 0; i < m_display.items.size(); ++i) {
                const bool counts = n.type == drawing::AnnotationType::Table ||
                                    (std::holds_alternative<Curve2>(m_display.items[i].shape) &&
                                     std::get<Curve2>(m_display.items[i].shape).isCircle());
                if (m_display.items[i].owner == n.id && counts) {
                    box.add(m_boxes[i]);
                }
            }
            if (box.contains(hit.at)) {
                hit.annotation = n.id;
            }
        }
    }
    double smallest = 1e300;
    for (const drawing::View& v : sheet.views) {
        const Box2 box = v.box().grown(kViewMargin);
        const double size = box.width() * box.height();
        if (box.contains(hit.at) && size < smallest && !(m_tool && m_tool->ignores(v.id))) {
            smallest = size;
            hit.view = v.id;
        }
    }
    if (wanted & SheetTool::Lines) {
        if (hit.line < 0) { // the middle of a circle
            for (const drawing::View& v : sheet.views) {
                if (!v.projection || !v.box().grown(reach).contains(hit.at) || (m_tool && m_tool->ignores(v.id))) {
                    continue;
                }
                double best = reach;
                for (int i = 0; i < static_cast<int>(v.projection->lines.size()); ++i) {
                    const Curve2& c = v.projection->lines[i].curve;
                    const P2 centre = v.toSheet(c.center);
                    if (c.type == Curve2::Type::Arc && sketch::length(centre - hit.at) < best) {
                        best = sketch::length(centre - hit.at);
                        hit.line = i;
                        lineView = v.id;
                        hit.snap = centre;
                    }
                }
            }
        } else if (const drawing::View* v = sheet.view(lineView); v && v->projection) {
            const Curve2& c = v->projection->lines[hit.line].curve;
            if (!c.isCircle()) {
                for (const P2 end : {v->toSheet(c.a), v->toSheet(c.b)}) {
                    if (sketch::length(end - hit.at) < 1.3 * reach) {
                        hit.snap = end;
                    }
                }
            }
        }
        if (hit.line >= 0) {
            hit.view = lineView;
        }
    } else if (!cuttingView.isNull() && hit.annotation.isNull()) {
        hit.view = cuttingView;
        hit.cutting = true;
    }
    return hit;
}

QUuid SheetView::ownerAt(const SheetHit& hit) const { return hit.annotation.isNull() ? hit.view : hit.annotation; }

// --- Mouse and keys -------------------------------------------------------------------------------------------

void SheetView::setSelection(const QList<QUuid>& ids) {
    if (ids == m_selection) {
        return;
    }
    m_selection = ids;
    update();
    emit selectionChanged();
}

void SheetView::setTool(SheetTool* tool) {
    endDrag(false);
    m_tool = tool;
    m_hover = {};
    if (tool) {
        setSelection({});
    }
    setCursor(tool ? Qt::CrossCursor : Qt::ArrowCursor);
    update();
}

void SheetView::mousePressEvent(QMouseEvent* event) {
    setFocus(Qt::MouseFocusReason);
    m_pressed = m_last = event->position();
    if (event->button() == Qt::MiddleButton) {
        endDrag(true);
        rememberPlacement();
        m_drag = Drag::Pan;
        setCursor(Qt::ClosedHandCursor);
        return;
    }
    if (event->button() == Qt::RightButton) {
        if (m_tool) {
            return;
        }
        const SheetHit hit = hitAt(event->position());
        const QUuid owner = ownerAt(hit);
        if (!owner.isNull() && !m_selection.contains(owner)) {
            setSelection({owner});
        } else if (owner.isNull()) {
            clearSelection();
        }
        emit contextMenuRequested(event->globalPosition().toPoint(), hit);
        return;
    }
    if (event->button() != Qt::LeftButton) {
        return;
    }
    if (m_zoomArea) {
        m_drag = Drag::ZoomArea;
        return;
    }
    if (m_tool) {
        m_tool->sheetClicked(hitAt(event->position()));
        update();
        return;
    }
    m_pressedHit = hitAt(event->position());
    const QUuid owner = ownerAt(m_pressedHit);
    if (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) {
        if (!owner.isNull()) {
            QList<QUuid> ids = m_selection;
            if (!ids.removeOne(owner)) {
                ids.append(owner);
            }
            setSelection(ids);
        }
        return;
    }
    if (owner.isNull()) {
        clearSelection();
    } else if (!m_selection.contains(owner)) {
        setSelection({owner});
    }
    m_drag = Drag::Pending;
}

void SheetView::mouseMoveEvent(QMouseEvent* event) {
    const QPointF at = event->position();
    switch (m_drag) {
    case Drag::Pan:
        setPlacement(m_scale, m_origin + (at - m_last));
        m_sharpen->start(60);
        m_last = at;
        return;
    case Drag::ZoomArea:
        m_last = at;
        update();
        return;
    case Drag::Pending:
        if ((at - m_pressed).manhattanLength() > 5.0) {
            m_drag = ownerAt(m_pressedHit).isNull() ? Drag::None : Drag::Items;
        }
        if (m_drag != Drag::Items) {
            return;
        }
        [[fallthrough]];
    case Drag::Items:
        // Steps are taken when the last one is done, so that slow ones do not queue up.
        m_wantedDrag = at;
        if (!m_dragWaiting) {
            m_dragWaiting = true;
            QTimer::singleShot(0, this, [this] {
                m_dragWaiting = false;
                if (m_drag == Drag::Items) {
                    drag(m_wantedDrag);
                }
            });
        }
        return;
    case Drag::None: break;
    }
    move(at);
}

void SheetView::move(QPointF pixel) {
    const SheetHit before = m_hover;
    const SheetHit hit = hitAt(pixel);
    m_hover = hit;
    if (m_tool) {
        m_tool->sheetMoved(hit); // may change the model, which forgets what was under the mouse
        m_hover = hit;
        update();
    } else if (before.view != m_hover.view || before.annotation != m_hover.annotation || before.cutting != m_hover.cutting) {
        update();
    }
    if (!m_tool) {
        const bool over = !m_hover.empty();
        setCursor(m_zoomArea ? Qt::CrossCursor : over ? Qt::SizeAllCursor : Qt::ArrowCursor);
    }
}

void SheetView::drag(QPointF pixel) {
    if (!m_document) {
        return;
    }
    const P2 by = toSheet(pixel) - toSheet(m_pressed);
    const QList<QUuid> ids = m_selection;
    const QUuid sheetId = m_document->sheet().id;
    const SheetHit pressed = m_pressedHit;
    m_document->preview([&](drawing::DrawingModel& m) {
        for (drawing::Sheet& s : m.sheets) {
            if (s.id != sheetId) {
                continue;
            }
            if (pressed.cutting) {
                drawing::View* v = s.view(pressed.view);
                const drawing::View* parent = v ? s.view(v->parent) : nullptr;
                if (parent && parent->drawnScale > 0.0) {
                    const P2 d = by * (1.0 / parent->drawnScale);
                    v->from = v->from + d;
                    v->to = v->to + d;
                    v->center = v->center + d;
                }
                continue;
            }
            for (const QUuid& id : ids) {
                if (drawing::View* v = s.view(id)) {
                    v->at = v->at + by;
                } else if (drawing::Annotation* n = s.annotation(id)) {
                    if (!ids.contains(n->view)) { // it moves with its view
                        n->place = n->place + by;
                    }
                }
            }
        }
    });
}

void SheetView::endDrag(bool keep) {
    if (m_drag == Drag::Items && m_document) {
        if (keep) {
            const bool one = m_selection.size() == 1;
            const bool view = one && m_document->sheet().view(m_selection.front());
            m_document->endPreview(m_pressedHit.cutting ? tr("Move Cutting Line")
                                   : view               ? tr("Move View")
                                   : one                ? tr("Move Annotation")
                                                        : tr("Move"));
        } else {
            m_document->cancelPreview();
        }
    }
    m_drag = Drag::None;
}

void SheetView::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton && m_drag == Drag::Pan) {
        m_drag = Drag::None;
        setCursor(m_tool ? Qt::CrossCursor : Qt::ArrowCursor);
        m_stale = true;
        update();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        return;
    }
    if (m_drag == Drag::ZoomArea) {
        m_drag = Drag::None;
        m_zoomArea = false;
        setCursor(m_tool ? Qt::CrossCursor : Qt::ArrowCursor);
        const QRectF chosen = QRectF(m_pressed, event->position()).normalized();
        if (chosen.width() > 8.0 && chosen.height() > 8.0) {
            rememberPlacement();
            const P2 middle = toSheet(chosen.center());
            const QRectF room = area();
            const double scale = std::clamp(m_scale * std::min(room.width() / chosen.width(), room.height() / chosen.height()), 0.05, 400.0);
            setPlacement(scale, {room.center().x() - middle.x * scale, room.center().y() + middle.y * scale});
        }
        update();
        return;
    }
    if (m_drag == Drag::Items) {
        drag(event->position());
    }
    endDrag(true);
    move(event->position());
}

void SheetView::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        m_drag = Drag::None;
        fit();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        return;
    }
    if (m_tool) { // a second quick click is a click
        m_tool->sheetClicked(hitAt(event->position()));
        update();
        return;
    }
    endDrag(false);
    const QUuid owner = ownerAt(hitAt(event->position()));
    if (owner.isNull()) {
        emit sheetEditRequested();
    } else {
        emit editRequested(owner);
    }
}

void SheetView::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    m_hover = {};
    if (m_tool) {
        m_tool->sheetLeft();
    }
    update();
}

void SheetView::dragEnterEvent(QDragEnterEvent* event) {
    bool ok = false;
    const int orientation = event->mimeData()->data(QString::fromLatin1(kViewMime)).toInt(&ok);
    if (!ok) {
        event->ignore(); // files go to the main window
        return;
    }
    event->acceptProposedAction();
    emit viewDragged(orientation);
}

void SheetView::dragMoveEvent(QDragMoveEvent* event) {
    if (m_tool) {
        m_tool->sheetMoved(hitAt(event->position()));
        event->acceptProposedAction();
    } else {
        event->ignore();
    }
}

void SheetView::dragLeaveEvent(QDragLeaveEvent* event) {
    QWidget::dragLeaveEvent(event);
    emit viewDragEnded();
}

void SheetView::dropEvent(QDropEvent* event) {
    if (m_tool) {
        m_tool->sheetClicked(hitAt(event->position()));
        event->acceptProposedAction();
    }
}

void SheetView::keyPressEvent(QKeyEvent* event) {
    if (m_tool || !m_document) {
        QWidget::keyPressEvent(event);
        return;
    }
    const double step = event->modifiers() & Qt::ShiftModifier ? 10.0 : 1.0;
    P2 by;
    switch (event->key()) {
    case Qt::Key_Escape:
        if (m_drag == Drag::Items) {
            endDrag(false);
        } else {
            m_zoomArea = false;
            clearSelection();
        }
        return;
#ifdef Q_OS_MACOS
    case Qt::Key_Backspace: // the Delete key there
#endif
    case Qt::Key_Delete:
        if (!m_selection.isEmpty()) {
            emit deleteRequested(m_selection);
        }
        return;
    case Qt::Key_Left: by = {-step, 0.0}; break;
    case Qt::Key_Right: by = {step, 0.0}; break;
    case Qt::Key_Up: by = {0.0, step}; break;
    case Qt::Key_Down: by = {0.0, -step}; break;
    default: QWidget::keyPressEvent(event); return;
    }
    if (m_selection.isEmpty() || m_drag != Drag::None) {
        return;
    }
    const QList<QUuid> ids = m_selection;
    const int index = m_document->sheetIndex();
    m_document->transact(tr("Move"), [&](drawing::DrawingModel& m) {
        drawing::Sheet& s = m.sheets[index];
        for (const QUuid& id : ids) {
            if (drawing::View* v = s.view(id)) {
                v->at = v->at + by;
            } else if (drawing::Annotation* n = s.annotation(id); n && !ids.contains(n->view)) {
                n->place = n->place + by;
            }
        }
        return true;
    });
}

bool SheetView::event(QEvent* event) {
    if (event->type() == QEvent::ToolTip && m_document) { // why something is marked
        const auto* help = static_cast<QHelpEvent*>(event);
        const SheetHit hit = hitAt(QPointF(help->pos()));
        QString text;
        if (const drawing::Annotation* n = m_document->sheet().annotation(hit.annotation)) {
            text = n->message;
        } else if (const drawing::View* v = m_document->sheet().view(hit.view)) {
            text = v->message;
        }
        if (text.isEmpty()) {
            QToolTip::hideText();
        } else {
            QToolTip::showText(help->globalPos(), text, this);
        }
        return true;
    }
    if (event->type() == QEvent::NativeGesture) { // a trackpad's: a pinch, a double tap with two fingers
        const auto* gesture = static_cast<QNativeGestureEvent*>(event);
        if (gesture->gestureType() == Qt::ZoomNativeGesture) {
            zoomAt(gesture->position(), std::clamp(1.0 + gesture->value(), 0.2, 5.0));
            return true;
        }
        if (gesture->gestureType() == Qt::SmartZoomNativeGesture) {
            fit();
            return true;
        }
    }
    return QWidget::event(event);
}

} // namespace bl::ui
