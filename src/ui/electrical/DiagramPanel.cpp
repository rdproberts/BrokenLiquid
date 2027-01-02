#include "ui/electrical/DiagramPanel.h"

#include "electrical/WiringDiagram.h"
#include "electrical/WiringDocument.h"

#include <QComboBox>
#include <QContextMenuEvent>
#include <QFileDialog>
#include <QGraphicsView>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPainter>
#include <QSignalBlocker>
#include <QToolBar>
#include <QVBoxLayout>
#include <algorithm>

namespace bl::ui {
namespace {
using namespace electrical;
using drawing::P2;

class DiagramView final : public QGraphicsView {
public:
    DiagramView(WiringDocument& document, QWidget* parent, QToolBar* bar, QLabel* status)
        : QGraphicsView(parent), doc(document), message(status) {
        setObjectName("wiringDiagram");
        setScene(new QGraphicsScene(this));
        setSceneRect(0, 0, 594, 420);
        setDragMode(ScrollHandDrag);
        setTransformationAnchor(AnchorUnderMouse);
        setRenderHint(QPainter::Antialiasing);
        setBackgroundBrush(QColor(93, 102, 113));
        pages = new QComboBox(bar);
        bar->addWidget(pages);
        bar->addAction(tr("Fit"), this, [this] { fit(); });
        draw = bar->addAction(tr("Draw Wire"));
        draw->setCheckable(true);
        connect(draw, &QAction::toggled, this, [this](bool on) {
            start = {};
            message->setText(on ? tr("Choose a pin or splice at each end of the wire.") : hint());
        });
        remove = bar->addAction(tr("Delete Wire"), this, [this] { erase(); });
        remove->setEnabled(false);
        review = bar->addAction(tr("Mark Reviewed"), this, [this] {
            doc.transact(tr("Review diagram"), [&](Project& p) {
                p.diagram = diagram.layout;
                for (auto& at : *p.diagram)
                    at.fresh = false;
                return true;
            });
        });
        bar->addAction(tr("Arrange"), this, [this] {
            if (QMessageBox::question(this, tr("Arrange Diagram"),
                                      tr("Replace the current positions on all pages?")) == QMessageBox::Yes)
                arrange();
        });
        bar->addAction(tr("Export…"), this, [this] {
            const auto file = QFileDialog::getSaveFileName(this, tr("Export Wiring Diagram"), {},
                                                           tr("PDF (*.pdf);;SVG (*.svg);;DXF (*.dxf)"));
            if (file.isEmpty())
                return;
            QString why;
            const auto files = exportDiagram(diagram, file, &why);
            if (files.empty())
                QMessageBox::warning(this, tr("Export Wiring Diagram"), why);
            else
                message->setText(tr("Saved %1 file(s).").arg(files.size()));
        });
        connect(pages, &QComboBox::currentIndexChanged, this, [this](int index) {
            if (index >= 0) {
                showPage(index);
                fit();
            }
        });
        connect(&doc, &doc::DocumentBase::modelChanged, this, [this] {
            if (isVisible())
                refresh();
        });
    }

    void reveal(const QList<QUuid>& ids) {
        for (const auto& id : ids) {
            const auto part = std::ranges::find_if(diagram.parts, [&](const DiagramPart& item) {
                return item.id == id || (item.kind == DiagramKind::Device && item.device == id);
            });
            if (id.isNull() || part == diagram.parts.end())
                continue;
            pages->setCurrentIndex(part->place.page);
            take(*part);
            ensureVisible(QRectF(area.x0, 420 - area.y1, area.width(), area.height()));
            viewport()->update();
            return;
        }
    }

private:
    void take(const DiagramPart& part) {
        selected = part.id;
        area = part.area;
        kind = part.kind;
        origin = part.place;
        remove->setEnabled(kind == DiagramKind::Wire);
        message->setText(part.name + "    " + hint());
    }
    QString hint() const {
        return tr("Drag a heading to move a box, a pin to change side or a wire number to change row. "
                  "Right-click to move it to another page. Scroll to zoom.");
    }
    void arrange() {
        doc.transact(tr("Arrange wiring diagram"), [](Project& p) {
            auto before = p.diagram;
            p.diagram.reset();
            p.diagram = arrangeDiagram(p);
            return p.diagram != before;
        });
    }
    void showEvent(QShowEvent* event) override {
        QGraphicsView::showEvent(event);
        doc.keepDiagram();
        refresh();
        fit();
    }
    void fit() {
        drawing::Box2 content;
        for (const auto& item : diagram.parts)
            if (item.place.page == page)
                content.add(item.area);
        if (content.isEmpty())
            fitInView(sceneRect(), Qt::KeepAspectRatio);
        else
            fitInView(QRectF(18, 420 - content.y1 - 10, 558, content.height() + 20), Qt::KeepAspectRatio);
    }
    void refresh() {
        diagram = wiringDiagram(doc.project());
        const QSignalBlocker block(pages);
        pages->clear();
        pages->addItems(diagram.sheets.names);
        const int count =
            int(std::ranges::count_if(diagram.parts, [](const auto& part) { return part.place.fresh; }));
        review->setEnabled(count > 0);
        message->setText(
            count == 1 ? tr("1 new item, marked NEW. Check its place, then choose Mark Reviewed.")
            : count ? tr("%1 new items, marked NEW. Check their places, then choose Mark Reviewed.").arg(count)
                    : hint());
        showPage(std::min(page, int(diagram.pages.size()) - 1));
    }
    void showPage(int index) {
        page = index;
        selected = {};
        dragging = false;
        remove->setEnabled(false);
        pages->setCurrentIndex(index);
        paper = diagram.sheets.sheet(index);
        viewport()->update();
    }
    void drawBackground(QPainter* painter, const QRectF& rect) override {
        QGraphicsView::drawBackground(painter, rect);
        painter->fillRect(sceneRect(), Qt::white);
        painter->save();
        painter->translate(0, 420);
        painter->scale(1, -1);
        drawing::paint(*painter, paper, {.color = diagram.sheets.color});
        if (!selected.isNull()) {
            painter->setPen(QPen(QColor(4, 120, 165), 0.5));
            painter->setBrush(QColor(34, 195, 230, 42));
            auto box = area.moved(dragging ? now - press : P2{});
            painter->drawRect(QRectF(box.x0, box.y0, box.width(), box.height()));
        }
        painter->restore();
    }
    void wheelEvent(QWheelEvent* event) override {
        const double factor = event->angleDelta().y() > 0 ? 1.2 : 1 / 1.2;
        if (transform().m11() * factor > 0.25 && transform().m11() * factor < 80)
            scale(factor, factor);
        event->accept();
    }
    P2 at(const QMouseEvent* event) const {
        const auto p = mapToScene(event->position().toPoint());
        return {p.x(), 420 - p.y()};
    }
    void mousePressEvent(QMouseEvent* event) override {
        if (event->button() != Qt::LeftButton)
            return QGraphicsView::mousePressEvent(event);
        selected = {};
        remove->setEnabled(false);
        press = now = at(event);
        viewport()->update();
        if (!draw->isChecked() && diagram.sheets.extras) {
            for (const auto& link : diagram.sheets.extras().links)
                if (link.sheet == page && link.area.contains(press)) {
                    pages->setCurrentIndex(link.to);
                    if (link.at)
                        centerOn(link.at->x, 420 - link.at->y);
                    return;
                }
        }
        for (auto it = diagram.parts.crbegin(); it != diagram.parts.crend(); ++it) {
            if (it->place.page != page || !it->area.contains(press))
                continue;
            if (draw->isChecked()) {
                if (it->kind == DiagramKind::Pin || it->kind == DiagramKind::Splice)
                    connectEnd(*it);
                return;
            }
            take(*it);
            dragging = true;
            return;
        }
        QGraphicsView::mousePressEvent(event);
    }
    void contextMenuEvent(QContextMenuEvent* event) override {
        const auto p = mapToScene(event->pos());
        const P2 here{p.x(), 420 - p.y()};
        const auto part = std::ranges::find_if(diagram.parts, [&](const DiagramPart& item) {
            return item.place.page == page && item.kind != DiagramKind::Pin && item.area.contains(here);
        });
        if (part == diagram.parts.end() || draw->isChecked())
            return;
        // A pin lies on its box, and it is the box that moves.
        const auto id = part->id;
        QMenu menu(this);
        auto* to = menu.addMenu(tr("Move %1 to").arg(part->name));
        const int count = int(diagram.pages.size());
        for (int i = 0; i <= count; ++i) {
            if (i == page)
                continue;
            to->addAction(i < count ? diagram.pages[i].name : tr("New Page"), this, [this, id, i] {
                QString why;
                const bool moved = doc.transact(tr("Move in diagram"), [&](Project& p) {
                    why = moveToPage(p, diagram, id, i);
                    return why.isEmpty();
                });
                if (moved)
                    pages->setCurrentIndex(std::min(i, int(diagram.pages.size()) - 1));
                else
                    message->setText(why);
            });
        }
        if (part->kind == DiagramKind::Wire) {
            menu.addSeparator();
            menu.addAction(tr("Delete Wire"), this, [this, id] {
                selected = id;
                kind = DiagramKind::Wire;
                erase();
            });
        }
        menu.exec(event->globalPos());
    }
    void keyPressEvent(QKeyEvent* event) override {
        if (event->key() == Qt::Key_Delete)
            erase();
        else if (event->key() == Qt::Key_Escape)
            draw->setChecked(false);
        else
            QGraphicsView::keyPressEvent(event);
    }
    void mouseMoveEvent(QMouseEvent* event) override {
        if (!dragging)
            return QGraphicsView::mouseMoveEvent(event);
        now = at(event);
        viewport()->update();
    }
    void mouseReleaseEvent(QMouseEvent* event) override {
        if (!dragging)
            return QGraphicsView::mouseReleaseEvent(event);
        dragging = false;
        now = at(event);
        viewport()->update();
        if (sketch::length(now - press) < 1)
            return;
        int side = now.x > 297;
        if (kind == DiagramKind::Pin)
            side = now.x > area.middle().x;
        const int row =
            kind == DiagramKind::Pin ? origin.row : origin.row + diagramRow(now.y) - diagramRow(press.y);
        doc.transact(tr("Move in diagram"), [&](Project& p) {
            const auto why = moveInDiagram(p, diagram, selected, page, side, row);
            if (!why.isEmpty())
                message->setText(why);
            return why.isEmpty() && p.diagram != doc.project().diagram;
        });
    }
    void connectEnd(const DiagramPart& part) {
        if (start.isNull()) {
            start = part.id;
            message->setText(tr("From %1. Choose the other pin or splice.").arg(part.name));
            return;
        }
        if (start == part.id)
            return;
        const auto from = start, to = part.id;
        draw->setChecked(false);
        try {
            doc.transact(tr("Draw Wire"), [&](Project& p) {
                p = addWire(p, Wire{.from = from, .to = to});
                return true;
            });
        } catch (const std::exception& e) {
            message->setText(QString::fromUtf8(e.what()));
        }
    }
    void erase() {
        if (selected.isNull() || kind != DiagramKind::Wire)
            return;
        const auto id = selected;
        const auto& project = doc.project();
        const bool linked =
            !project.assembly.id.isNull() || std::ranges::any_of(project.harnesses, [&](const auto& h) {
                return !h.part.id.isNull() && h.wires.contains(id);
            });
        if (linked &&
            QMessageBox::question(
                this, tr("Delete Wire"),
                tr("Delete this wire from the project? Check its route in the linked harness afterwards."),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No) != QMessageBox::Yes)
            return;
        try {
            doc.transact(tr("Delete Wire"), [&](Project& p) {
                p = deleteWires(p, {id});
                return true;
            });
        } catch (const std::exception& e) {
            message->setText(QString::fromUtf8(e.what()));
        }
    }
    WiringDocument& doc;
    QLabel* message;
    QComboBox* pages;
    QAction *draw, *remove, *review;
    WiringDiagram diagram;
    drawing::Display paper;
    int page = 0;
    QUuid selected, start;
    DiagramKind kind{};
    DiagramPlace origin;
    drawing::Box2 area;
    P2 press{}, now{};
    bool dragging = false;
};
} // namespace

QWidget* diagramPanel(electrical::WiringDocument& project, QWidget* parent) {
    auto* panel = new QWidget(parent);
    auto* layout = new QVBoxLayout(panel);
    layout->setContentsMargins(0, 0, 0, 0);
    auto* bar = new QToolBar(panel);
    auto* message = new QLabel(panel);
    message->setWordWrap(true);
    layout->addWidget(bar);
    layout->addWidget(new DiagramView(project, panel, bar, message), 1);
    layout->addWidget(message);
    return panel;
}

void revealInDiagram(const QWidget* in, const QList<QUuid>& ids) {
    if (auto* view = in->findChild<QGraphicsView*>("wiringDiagram"))
        static_cast<DiagramView*>(view)->reveal(ids);
}
} // namespace bl::ui
