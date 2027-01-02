#include "ui/electrical/SheetCanvas.h"

#include "board/ScenePicture.h"
#include "ui/Theme.h"
#include "ui/board/BoardSurface.h"

#include <QElapsedTimer>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QScopedValueRollback>
#include <QTabBar>
#include <QTimer>
#include <QWheelEvent>

namespace bl::ui {

using drawing::Box2;
using drawing::Item;
using drawing::P2;

SheetCanvas::SheetCanvas(SheetOwner& owner, QWidget* parent)
    : QWidget(parent), CanvasPage(owner), m_tabs(new QTabBar(this)), m_sharpen(new QTimer(this)) {
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setMinimumSize(200, 150);
    m_tabs->setObjectName(QStringLiteral("SheetTabs"));
    m_tabs->setShape(QTabBar::RoundedSouth);
    m_tabs->setExpanding(false);
    m_tabs->setDocumentMode(true);
    m_tabs->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tabs->setFocusPolicy(Qt::NoFocus);
    connect(m_tabs, &QTabBar::currentChanged, this, [this](int index) {
        if (m_owner.available() && index >= 0 && index != m_owner.pageIndex()) {
            if (m_owner.goElsewhere(index)) {
                updateTabs(); // here the page stays the same
                return;
            }
            const QScopedValueRollback guard(m_switching, true);
            switchPage(index);
            pageChanged();
        }
    });
    connect(m_tabs, &QWidget::customContextMenuRequested, this,
            [this](const QPoint& at) { emit sheetMenuRequested(m_tabs->mapToGlobal(at), m_tabs->tabAt(at)); });
    m_sharpen->setSingleShot(true);
    connect(m_sharpen, &QTimer::timeout, this, [this] {
        m_stale = true;
        redraw();
    });
}

QRectF SheetCanvas::area() const { return QRectF(0, 0, width(), height() - m_tabs->height()); }

void SheetCanvas::redraw() {
    if (m_surface) {
        m_surface->update();
    } else {
        update();
    }
}

void SheetCanvas::pageChanged() {
    endDrag(false);
    m_previous.clear();
    select({});
    m_scale = 0.0;
    setHover({});
    m_stale = true;
    if (!m_switching && m_owner.available()) {
        reload();
    }
    placeSurface();
    updateTabs();
    redraw();
    emit selectionChanged();
}

void SheetCanvas::rebuild() {
    if (!m_owner.available() || m_switching) {
        return;
    }
    const qsizetype before = m_selection.size();
    const bool otherSize = reload();
    setHover({});
    if (otherSize) {
        m_scale = 0.0;
    }
    m_stale = true;
    placeSurface();
    updateTabs();
    redraw();
    if (m_selection.size() != before) {
        emit selectionChanged();
    }
}

// Makes or removes the surface for the graphics card, and turns the view round when the board is now seen from the other
// side.
void SheetCanvas::placeSurface() {
    if (m_placing) { // the first surface in a window shows the whole window again, which leads here once more
        return;
    }
    const QScopedValueRollback placing(m_placing, true);
    const bool wanted = board().scene && m_useCard && BoardSurface::possible();
    if (wanted && !m_surface) {
        m_surface = new BoardSurface([this] {
                                         if (m_scale <= 0.0) {
                                             fit();
                                         }
                                         return BoardSurface::Frame{board().scene, board().look, camera(), gridShown(m_scale)};
                                     },
                                     [this](QPainter& p) {
                                         paintPage(p, area(), m_background, m_origin, m_scale, {}, false);
                                         paintOver(p);
                                     }, this);
        connect(m_surface, &BoardSurface::failed, this, [this] { useCard(false); });
        m_surface->setGeometry(area().toRect());
        m_surface->show();
        m_pixmap = {};
    } else if (!wanted && m_surface) {
        delete std::exchange(m_surface, nullptr);
        m_stale = true;
    }
    if (board().scene && !wanted && !m_saidSlow) {
        m_saidSlow = true;
        emit paintsSlowly(tr("The board is drawn without the graphics card, which is slower. It needs OpenGL 3.3: check its driver."));
    }
    if (const double side = mirrored() ? -1.0 : 1.0; side != m_side) {
        const QPointF middle = area().center();
        const P2 there = toSheet(middle);
        m_side = side;
        m_previous.clear();
        m_origin = originFor(middle, there, m_scale);
    }
}

void SheetCanvas::boardChanged() {
    m_stale = true;
    placeSurface();
    redraw();
}

void SheetCanvas::useCard(bool use) {
    m_useCard = use;
    boardChanged();
}

board::Camera SheetCanvas::camera() const {
    const P2 middle = toSheet(area().center());
    return {{middle.x, middle.y}, m_scale * devicePixelRatioF(), m_side < 0.0};
}

void SheetCanvas::setHover(const SheetHit& hit) {
    m_hover = hit;
    if (m_surface) { // without it the board would be painted again at every step
        const int wanted = m_tool ? m_tool->wanted() : SheetTool::Annotations;
        point(wanted & SheetTool::Annotations ? hit.annotation : QUuid());
    }
}

void SheetCanvas::updateTabs() {
    const QSignalBlocker quiet(m_tabs);
    const auto sheets = m_owner.pageNames();
    while (m_tabs->count() > static_cast<int>(sheets.size())) {
        m_tabs->removeTab(m_tabs->count() - 1);
    }
    for (int i = 0; i < static_cast<int>(sheets.size()); ++i) {
        if (i >= m_tabs->count()) {
            m_tabs->addTab(sheets[i]);
        } else if (m_tabs->tabText(i) != sheets[i]) {
            m_tabs->setTabText(i, sheets[i]);
        }
    }
    m_tabs->setCurrentIndex(m_owner.pageIndex());
    if (m_tabs->height() != m_tabs->sizeHint().height()) { // without any it had none
        placeTabs();
    }
}

void SheetCanvas::placeTabs() {
    const int tall = m_tabs->sizeHint().height();
    m_tabs->setGeometry(0, height() - tall, width(), tall);
    if (m_surface) {
        m_surface->setGeometry(area().toRect());
    }
}

void SheetCanvas::setGrid(double pitch) {
    grid(pitch);
    m_stale = true;
    redraw();
}

void SheetCanvas::updateItems(std::span<const SheetChange> changes) {
    if (board().scene) {
        if (replace(changes)) {
            boardChanged();
        } else {
            rebuild();
        }
        return;
    }
    const auto dirty = replace(changes);
    if (!dirty) {
        rebuild();
        return;
    }
    if (dirty->isEmpty()) {
        return;
    }
    if (m_stale || m_drawn.scale != m_scale || m_drawn.origin != m_origin || m_scale <= 0) {
        m_stale = true;
        redraw();
        return;
    }
    const auto patch = patchRect(*dirty, m_origin, m_scale).intersected(area().toAlignedRect());
    if (!patch.isEmpty()) {
        QPainter painter(&m_pixmap);
        paintPage(painter, area(), m_background, m_origin, m_scale, patch);
        update(patch);
    }
}

// --- Zoom and pan -------------------------------------------------------------------------------------------

P2 SheetCanvas::toSheet(QPointF pixel) const {
    return m_scale > 0.0 ? P2{m_side * (pixel.x() - m_origin.x()) / m_scale, (m_origin.y() - pixel.y()) / m_scale} : P2{};
}

QPointF SheetCanvas::toPixel(P2 p) const { return {m_origin.x() + m_side * p.x * m_scale, m_origin.y() - p.y * m_scale}; }

QPointF SheetCanvas::originFor(QPointF pixel, P2 p, double scale) const { return {pixel.x() - m_side * p.x * scale, pixel.y() + p.y * scale}; }

double SheetCanvas::inRange(double scale) const { return std::clamp(scale, 0.05, board().scene ? 20'000.0 : 400.0); }

void SheetCanvas::setPlacement(double scale, QPointF origin) {
    m_scale = inRange(scale);
    m_origin = origin;
    redraw();
}

void SheetCanvas::rememberPlacement() {
    if (m_scale > 0.0) {
        m_previous.push_back({m_scale, m_origin});
        if (m_previous.size() > 50) {
            m_previous.erase(m_previous.begin());
        }
    }
}

bool SheetCanvas::previousView() {
    if (m_previous.empty()) {
        return false;
    }
    const Placement p = m_previous.back();
    m_previous.pop_back();
    setPlacement(p.scale, p.origin);
    return true;
}

void SheetCanvas::fit() {
    const QRectF room = area().adjusted(16, 16, -16, -16);
    const Box2 all = extent();
    if (room.width() < 10.0 || room.height() < 10.0 || all.width() <= 0.0) {
        return;
    }
    if (m_scale > 0.0) {
        rememberPlacement();
    }
    const double scale = inRange(std::min(room.width() / all.width(), room.height() / all.height()));
    setPlacement(scale, originFor(room.center(), all.middle(), scale));
}

void SheetCanvas::lookAt(P2 at, double zoom) {
    fit();
    if (m_scale > 0.0 && zoom > 1.01 * m_scale) {
        setPlacement(zoom, originFor(area().center(), at, inRange(zoom)));
    }
}

void SheetCanvas::zoomBy(double factor) {
    rememberPlacement();
    const QPointF middle = area().center();
    const P2 fixed = toSheet(middle);
    const double scale = inRange(m_scale * factor);
    setPlacement(scale, originFor(middle, fixed, scale));
}

void SheetCanvas::navigate(const sixaxis::Motion& step, bool first) {
    if (m_scale <= 0) return;
    if (first) rememberPlacement();
    const QPointF middle = area().center();
    const double scale = inRange(m_scale * std::exp(step.zoom));
    const QPointF pan = QPointF(step.x, -step.y) * area().height();
    setPlacement(scale, middle + (m_origin - middle) * (scale / m_scale) + pan);
}

void SheetCanvas::armZoomArea() {
    m_zoomArea = true;
    setCursor(Qt::CrossCursor);
}

void SheetCanvas::setBackground(const QColor& color) {
    m_background = color;
    m_stale = true;
    redraw();
}

void SheetCanvas::wheelEvent(QWheelEvent* event) {
    const double steps = (m_reverseWheel ? -1.0 : 1.0) * event->angleDelta().y() / 120.0;
    if (steps == 0.0 || m_scale <= 0.0) {
        return;
    }
    if (!m_sharpen->isActive()) { // one entry per burst of steps
        rememberPlacement();
    }
    const QPointF at = event->position();
    const P2 fixed = toSheet(at);
    const double scale = inRange(m_scale * std::pow(1.2, steps));
    setPlacement(scale, originFor(at, fixed, scale));
    m_sharpen->start(120);
    event->accept();
}

void SheetCanvas::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    placeTabs();
    const QSize old = event->oldSize();
    if (m_scale > 0.0 && old.isValid()) { // the same part of the sheet stays in the middle
        m_origin += QPointF(0.5 * (width() - old.width()), 0.5 * (height() - old.height()));
    }
    m_stale = true;
}

// --- Painting -----------------------------------------------------------------------------------------------

void SheetCanvas::renderSheet() {
    const qreal ratio = devicePixelRatioF();
    const QSize size = (area().size() * ratio).toSize();
    if (m_pixmap.size() != size) {
        m_pixmap = QPixmap(size);
    }
    m_pixmap.setDevicePixelRatio(ratio);
    QPainter p(&m_pixmap);
    if (board().scene) {
        QImage picture = board::pictureOf(*board().scene, *board().look, camera(), size);
        picture.setDevicePixelRatio(ratio);
        p.drawImage(0, 0, picture);
    }
    paintPage(p, area(), m_background, m_origin, m_scale);
    m_drawn = {m_scale, m_origin};
    m_stale = false;
}

std::vector<Item> SheetCanvas::itemsFor(const QUuid& owner) const {
    std::vector<Item> out;
    const auto indices = m_indices.constFind(owner);
    if (indices != m_indices.cend()) {
        for (const auto i : *indices) {
            out.push_back(m_display.items[i]);
        }
    }
    return out;
}

void SheetCanvas::paintEvent(QPaintEvent*) {
    if (!m_owner.available()) {
        return;
    }
    if (m_scale <= 0.0) {
        fit();
        m_stale = true;
    }
    if (m_surface) { // it covers everything but the row of the tabs
        QPainter(this).fillRect(rect(), m_background);
        return;
    }
    const bool moved = m_drawn.scale != m_scale || m_drawn.origin != m_origin;
    // During zoom, reuse the picture of a slow sheet until the mouse rests.
    if (m_stale || (moved && (m_lastPaintMs < 15.0 || !m_sharpen->isActive()))) {
        QElapsedTimer timer;
        timer.start();
        renderSheet();
        m_lastPaintMs = static_cast<double>(timer.nsecsElapsed()) / 1e6;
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
    paintOver(p);
}

void SheetCanvas::paintOver(QPainter& p) {
    p.setRenderHint(QPainter::Antialiasing);
    const ThemeColors colors = themeColors(board().scene ? ThemeKind::Dark : ThemeKind::Light); // Light: on white paper
    const auto onSheet = [&](const QColor& color, const std::vector<Item>& items) {
        p.save();
        p.translate(m_origin);
        p.scale(m_side * m_scale, -m_scale);
        drawing::PaintOptions options;
        options.minWidth = 1.0 / m_scale;
        options.extraWidth = 1.0 / m_scale;
        options.color = [&color](const Item&) { return color; };
        drawing::paint(p, items, options);
        p.restore();
    };
    const auto show = [&](const QUuid& id, const QColor& color, Qt::PenStyle style) {
        if (const auto* box = frame(id)) {
            if (!box->isEmpty()) {
                p.setPen(QPen(color, 1.4, style));
                p.setBrush(Qt::NoBrush);
                p.drawRect(QRectF(toPixel({box->x0, box->y1}), toPixel({box->x1, box->y0})));
            }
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
    if (!m_indices.isEmpty()) { // what is selected on a board shows there
        for (const QUuid& id : m_selection) {
            show(id, colors.selection, Qt::SolidLine);
        }
    }
    if (m_tool) {
        onSheet(board().scene ? colors.accent : colors.accent.darker(120), m_tool->overlay());
    }
    drawing::Box2 seen;
    seen.add(toSheet(area().topLeft()));
    seen.add(toSheet(area().bottomRight()));
    m_owner.paintOver(p, {seen, m_scale, [this](P2 at) { return toPixel(at); }});
    if (m_drag == Drag::ZoomArea || m_drag == Drag::Rectangle) {
        p.setPen(QPen(colors.selection, 1.0, Qt::DashLine));
        p.setBrush(QColor(colors.selection.red(), colors.selection.green(), colors.selection.blue(), 24));
        p.drawRect(QRectF(m_pressed, m_last).normalized());
    }
    if (!m_painted) {
        m_painted = true;
        QTimer::singleShot(0, this, &SheetCanvas::firstPaint);
    }
}

// --- What is under the mouse ----------------------------------------------------------------------------------

SheetHit SheetCanvas::hitAt(QPointF pixel) const {
    return m_owner.available() && m_scale > 0 ? hit(toSheet(pixel), 6.0 / m_scale, m_tool) : SheetHit{};
}

QUuid SheetCanvas::ownerAt(const SheetHit& hit) const { return hit.annotation.isNull() ? hit.view : hit.annotation; }

// --- Mouse and keys -------------------------------------------------------------------------------------------

void SheetCanvas::setSelection(const QList<QUuid>& ids) {
    if (ids == m_selection) {
        return;
    }
    select(ids);
    m_stale = m_stale || board().scene;
    redraw();
    emit selectionChanged();
}

void SheetCanvas::setTool(SheetTool* tool) {
    endDrag(false);
    m_tool = tool;
    setHover({});
    if (tool) {
        setSelection({});
    }
    setCursor(tool ? Qt::CrossCursor : Qt::ArrowCursor);
    redraw();
}

void SheetCanvas::mousePressEvent(QMouseEvent* event) {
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
        redraw();
        return;
    }
    m_pressedHit = hitAt(event->position());
    const QUuid owner = ownerAt(m_pressedHit);
    m_again = false;
    if (event->modifiers() & (Qt::ControlModifier | Qt::ShiftModifier)) {
        if (!owner.isNull()) {
            QList<QUuid> ids = m_selection;
            if (!ids.removeOne(owner)) {
                ids.append(owner);
            }
            setSelection(ids);
        }
        m_owner.clicked(m_pressedHit, 6.0 / m_scale);
        return;
    }
    const QList<QUuid> there = under(m_pressedHit.at, 6.0 / m_scale);
    if (std::ranges::any_of(there, [this](const QUuid& id) { return m_selection.contains(id); })) {
        m_again = true; // it may be moved, even from below others; let go at once, another is taken
    } else if (owner.isNull()) {
        clearSelection();
    } else if (!m_selection.contains(owner)) {
        setSelection({owner});
    }
    m_drag = Drag::Pending;
}

void SheetCanvas::mouseMoveEvent(QMouseEvent* event) {
    const QPointF at = event->position();
    switch (m_drag) {
    case Drag::Pan:
        setPlacement(m_scale, m_origin + (at - m_last));
        m_sharpen->start(60);
        m_last = at;
        return;
    case Drag::Rectangle:
    case Drag::ZoomArea:
        m_last = at;
        redraw();
        return;
    case Drag::Pending:
        if ((at - m_pressed).manhattanLength() > 5.0) {
            m_drag = ownerAt(m_pressedHit).isNull() || !m_owner.movable() ? Drag::Rectangle : Drag::Items;
            m_lastClick.reset();
            if (m_drag == Drag::Rectangle) {
                m_last = at;
                redraw();
            }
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

void SheetCanvas::move(QPointF pixel) {
    const SheetHit before = m_hover;
    const SheetHit hit = hitAt(pixel);
    setHover(hit);
    if (m_tool) {
        m_tool->sheetMoved(hit); // may change the model, which forgets what was under the mouse
        setHover(hit);
        redraw();
    } else if (before.view != m_hover.view || before.annotation != m_hover.annotation || before.cutting != m_hover.cutting) {
        redraw();
    }
    if (!m_tool) {
        const bool over = !m_hover.empty();
        setCursor(m_zoomArea ? Qt::CrossCursor : over && m_owner.movable() ? Qt::SizeAllCursor : Qt::ArrowCursor);
    }
}

void SheetCanvas::drag(QPointF pixel) {
    if (m_owner.available()) {
        preview(m_pressedHit, toSheet(pixel));
    }
}

void SheetCanvas::endDrag(bool keep) {
    if (m_drag == Drag::Items && m_owner.available()) {
        finish(keep);
    }
    m_drag = Drag::None;
}

void SheetCanvas::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton && m_drag == Drag::Pan) {
        m_drag = Drag::None;
        setCursor(m_tool ? Qt::CrossCursor : Qt::ArrowCursor);
        m_stale = true;
        redraw();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        return;
    }
    if (m_drag == Drag::Rectangle) {
        m_drag = Drag::None;
        Box2 box;
        box.add(toSheet(m_pressed));
        box.add(toSheet(event->position()));
        setSelection(m_owner.chosen(inRectangle(box)));
        move(event->position());
        redraw();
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
            const double scale = inRange(m_scale * std::min(room.width() / chosen.width(), room.height() / chosen.height()));
            setPlacement(scale, originFor(room.center(), middle, scale));
        }
        redraw();
        return;
    }
    if (m_tool) {
        m_tool->sheetReleased(hitAt(event->position()));
    }
    if (m_drag == Drag::Items) {
        drag(event->position());
    } else if (m_drag == Drag::Pending) {
        if (m_again) {
            const bool same = m_lastClick && (*m_lastClick - m_pressed).manhattanLength() <= 4.0;
            setSelection({same ? below(m_pressedHit.at, 6.0 / m_scale) : ownerAt(m_pressedHit)});
        }
        m_lastClick = m_pressed;
        m_owner.clicked(m_pressedHit, 6.0 / m_scale);
    }
    endDrag(true);
    move(event->position());
}

void SheetCanvas::mouseDoubleClickEvent(QMouseEvent* event) {
    if (event->button() == Qt::MiddleButton) {
        m_drag = Drag::None;
        fit();
        return;
    }
    if (event->button() != Qt::LeftButton) {
        return;
    }
    if (m_tool) {
        m_tool->sheetDoubleClicked(hitAt(event->position()));
        redraw();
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

void SheetCanvas::leaveEvent(QEvent* event) {
    QWidget::leaveEvent(event);
    setHover({});
    if (m_tool) {
        m_tool->sheetLeft();
    }
    redraw();
}

void SheetCanvas::keyPressEvent(QKeyEvent* event) {
    if (m_tool || !m_owner.available()) {
        QWidget::keyPressEvent(event);
        return;
    }
    const double step = event->modifiers() & Qt::ShiftModifier ? 10.0 : 1.0;
    P2 by;
    switch (event->key()) {
    case Qt::Key_Escape:
        if (m_drag != Drag::None) {
            endDrag(false);
            m_zoomArea = false;
            unsetCursor();
            redraw();
        } else {
            m_zoomArea = false;
            clearSelection();
        }
        return;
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
    m_owner.nudge(m_selection, by);
}

} // namespace bl::ui
