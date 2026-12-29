#include "ui/board/LayoutTools.h"

#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"

#include <QLabel>

#include <cmath>
#include <numbers>

namespace bl::ui {

void LayoutTool::start() {
    DocumentView* view = m_host.activeView();
    if (!view || !view->board()) {
        return;
    }
    m_view = view->board()->layout();
    m_view->setTool(this);
    m_host.panel().setMessage(m_task == Task::Measure ? tr("Click the two ends. The next click after that starts again.")
                                                      : tr("Click where the coordinates are to begin. The grid goes through that point."));
    m_text = m_host.panel().addGroup(m_task == Task::Measure ? tr("Distance") : tr("Now"))->addText();
    show();
}

void LayoutTool::stop() {
    if (m_view) {
        m_view->setMeasure(std::nullopt);
    }
}

bool LayoutTool::accept() {
    stop();
    return true;
}

void LayoutTool::show() {
    if (!m_view || !m_text) {
        return;
    }
    const LayoutPage& page = m_view->layout();
    if (m_task == Task::Origin) {
        const planar::Point origin = m_view->document()->design().layout.origin;
        m_text->setText(tr("%1 and %2 from the middle of the board's space").arg(board::shown(origin.x, page.unit()), board::shown(origin.y, page.unit())));
    } else if (m_measure) {
        const planar::Point way = m_measure->to - m_measure->from;
        const double angle = way == planar::Point{} ? 0.0 : std::atan2(static_cast<double>(way.y), static_cast<double>(way.x)) * 180.0 / std::numbers::pi;
        m_text->setText(tr("%1\nX %2\nY %3\nAngle %4\u00B0")
                            .arg(board::shown(std::llround(std::hypot(static_cast<double>(way.x), static_cast<double>(way.y))), page.unit()), board::shown(way.x, page.unit()),
                                 board::shown(way.y, page.unit()), QString::number(angle, 'f', 2)));
        m_view->setMeasure(m_measure);
    } else {
        m_text->setText(tr("Nothing yet"));
    }
}

void LayoutTool::sheetMoved(const SheetHit& hit) {
    if (m_measure && !m_done) {
        m_measure->to = placeOf(hit);
        show();
    }
}

void LayoutTool::sheetClicked(const SheetHit& hit) {
    const planar::Point at = placeOf(hit);
    if (m_task == Task::Origin) {
        m_view->document()->transact(title(), [&](board::Design& design) {
            const bool other = design.layout.origin != at;
            design.layout.origin = at;
            return other;
        });
        emit finishRequested();
        return;
    }
    if (!m_measure || m_done) {
        m_measure = LayoutPage::Measure{at, at};
        m_done = false;
    } else {
        m_measure->to = at;
        m_done = true;
    }
    show();
}

} // namespace bl::ui
