#include "ui/SheetView.h"

#include "drawing/Arrange.h"

#include <QDragEnterEvent>
#include <QMimeData>
#include <QToolTip>

namespace bl::ui {

using drawing::Box2;
using drawing::Curve2;
using drawing::P2;

SheetView::SheetView(drawing::DrawingDocument* document, QWidget* parent)
    : SheetCanvas(*this, parent), m_document(document) {
    setObjectName(QStringLiteral("SheetView"));
    setAcceptDrops(true);
    connect(document, &doc::DocumentBase::modelChanged, this, &SheetCanvas::rebuild);
    connect(document, &drawing::DrawingDocument::sheetChanged, this, [this] { if (!switchingPage()) pageChanged(); });
    connect(document, &doc::DocumentBase::titleChanged, this, &SheetCanvas::rebuild);
    rebuild();
}

QStringList SheetView::pageNames() const {
    QStringList names;
    for (const auto& sheet : m_document->model().sheets) {
        names << sheet.name;
    }
    return names;
}

SheetPage SheetView::page() const {
    SheetPage page;
    const auto& sheet = m_document->sheet();
    page.display = drawing::displayOf(m_document->model(), sheet, m_document->title());
    for (const drawing::Annotation& n : sheet.annotations) {
        page.ids << n.id;
        if (n.state == drawing::AnnotationState::Dangling) {
            page.marked.insert(n.id, QColor(0xd0, 0x30, 0x30));
        } else if (n.state == drawing::AnnotationState::Warning) {
            page.marked.insert(n.id, QColor(0xb0, 0x74, 0x08));
        }
    }
    for (const drawing::View& v : sheet.views) {
        page.frames.emplace_back(v.id, v.box().grown(3.0)); // margin in mm around projected lines
        if (v.state == drawing::ViewState::Missing || v.state == drawing::ViewState::Failed) {
            page.marked.insert(v.id, QColor(0x80, 0x80, 0x80));
        }
    }
    // The empty space inside a table or a balloon can be picked too.
    for (const auto& n : sheet.annotations) {
        if (n.type != drawing::AnnotationType::Table && n.type != drawing::AnnotationType::Balloon) {
            continue;
        }
        Box2 box;
        for (const auto& item : page.display.items) {
            if (item.owner == n.id) {
                const auto* curve = std::get_if<Curve2>(&item.shape);
                if (n.type == drawing::AnnotationType::Table || (curve && curve->isCircle())) {
                    box.add(item.box());
                }
            }
        }
        page.interiors.emplace_back(n.id, box);
    }
    return page;
}

void SheetView::refineHit(SheetHit& hit, const QUuid& lineView, double reach, const SheetTool& tool) const {
    const auto& sheet = m_document->sheet();
    if (hit.line < 0) { // the middle of a circle
        for (const drawing::View& v : sheet.views) {
            if (!v.projection || !v.box().grown(reach).contains(hit.at) || tool.ignores(v.id)) {
                continue;
            }
            double best = reach;
            for (int i = 0; i < static_cast<int>(v.projection->lines.size()); ++i) {
                const Curve2& c = v.projection->lines[i].curve;
                const P2 centre = v.toSheet(c.center);
                if (c.type == Curve2::Type::Arc && sketch::length(centre - hit.at) < best) {
                    best = sketch::length(centre - hit.at);
                    hit.line = i;
                    hit.view = v.id;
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
}

void SheetView::previewMove(const QList<QUuid>& ids, const SheetHit& pressed, P2 by) {
    const QUuid sheetId = m_document->sheet().id;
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

void SheetView::finishMove(const QList<QUuid>& ids, const SheetHit& pressed, bool keep) {
    if (keep) {
        const bool one = ids.size() == 1;
        const bool view = one && m_document->sheet().view(ids.front());
        m_document->endPreview(pressed.cutting ? tr("Move Cutting Line")
                               : view               ? tr("Move View")
                               : one                ? tr("Move Annotation")
                                                    : tr("Move"));
    } else {
        m_document->cancelPreview();
    }
}

void SheetView::nudge(const QList<QUuid>& ids, P2 by) {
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
    if (tool()) {
        tool()->sheetMoved(hitAt(event->position()));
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
    if (tool()) {
        tool()->sheetClicked(hitAt(event->position()));
        event->acceptProposedAction();
    }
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
    return QWidget::event(event);
}

} // namespace bl::ui
