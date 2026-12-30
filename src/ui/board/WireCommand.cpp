#include "ui/board/WireCommand.h"

#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"

#include <QCheckBox>
#include <QLabel>
#include <QShortcut>

namespace bl::ui {
using planar::Point;

void WireCommand::start() {
    m_view = m_host.activeView()->board()->schematic();
    auto* group = m_host.panel().addGroup(tr("Path"));
    group->addText()->setText(tr("Click a pin or a start point. Click to set corners. Tab swaps the bend. "
                                 "Finish on a pin or wire, or double-click. Esc discards this wire."));
    connect(group->addCheck(tr("Free angles"), false), &QCheckBox::toggled, this, [this](bool free) {
        m_free = free;
        if (m_hit)
            sheetMoved(*m_hit);
    });
    auto* tab = new QShortcut(QKeySequence(Qt::Key_Tab), m_view);
    tab->setContext(Qt::WidgetShortcut);
    connect(tab, &QShortcut::activated, this, [this] {
        m_up = !m_up;
        if (m_hit)
            sheetMoved(*m_hit);
    });
    connect(this, &QObject::destroyed, tab, &QObject::deleteLater);
    m_view->setTool(this);
    m_view->setFocus();
}

void WireCommand::cancel() {
    if (m_view)
        m_view->setTool(nullptr);
}

bool WireCommand::escapePressed() {
    if (m_fixed.empty())
        return false;
    m_fixed.clear();
    sheetLeft();
    return true;
}

void WireCommand::sheetLeft() {
    m_hit.reset();
    m_tail.clear();
    m_view->update();
}

void WireCommand::sheetMoved(const SheetHit& hit) {
    if (m_page != m_view->page()) {
        m_fixed.clear();
        m_page = m_view->page();
    }
    m_hit = hit;
    const auto& design = m_view->document()->design();
    const auto& page = design.circuit.pages.at(board::pageAt(design.circuit, m_page));
    auto space = board::wireSpace(design, page);
    const auto point = [](drawing::P2 p) { return Point{planar::fromMm(p.x), planar::fromMm(p.y)}; };
    const auto snap = electrical::wireSnap(page, space, point(hit.at), electrical::kGrid * 0.65);
    const auto end = snap.value_or(point(hit.snap.value_or(hit.at)));
    m_join = snap || space.pins.contains(end) || std::ranges::any_of(page.lines, [&](const auto& line) {
        return electrical::onWire(line, end);
    });
    if (m_fixed.empty())
        m_tail = {end};
    else if (m_free)
        m_tail = {m_fixed.back(), end};
    else {
        electrical::avoidOthers(space, page, board::pinsIn(design), m_fixed.back(), end);
        m_tail = electrical::wirePath(m_fixed.back(), end, space, m_up);
    }
    m_view->update();
}

void WireCommand::sheetClicked(const SheetHit& hit) {
    sheetMoved(hit);
    if (m_tail.empty()) {
        m_host.showStatus(tr("No clear wire path. Choose another corner."));
        return;
    }
    const bool started = !m_fixed.empty();
    for (auto p : m_tail)
        if (m_fixed.empty() || m_fixed.back() != p)
            m_fixed.push_back(p);
    m_tail.clear();
    if (started && m_join)
        finish();
}

void WireCommand::sheetDoubleClicked(const SheetHit& hit) {
    if (!m_fixed.empty()) {
        sheetMoved(hit);
        if (!m_tail.empty()) {
            sheetClicked(hit);
            finish();
        }
    }
}

void WireCommand::finish() {
    if (m_fixed.size() < 2)
        return;
    const auto path = std::exchange(m_fixed, {});
    m_view->document()->transact(tr("Wire"), [&](board::Design& design) {
        const int i = board::pageAt(design.circuit, m_page);
        if (i < 0)
            return false;
        electrical::addWire(design.circuit.pages[i], path);
        return true;
    });
    m_view->update();
}

std::vector<drawing::Item> WireCommand::overlay() const {
    std::vector<drawing::Item> items;
    if (m_page != m_view->page())
        return items;
    const auto mm = [](Point p) { return drawing::P2{planar::toMm(p.x), planar::toMm(p.y)}; };
    const auto line = [&](drawing::P2 a, drawing::P2 b) {
        items.push_back({drawing::Layer::Wire, {}, -1, drawing::Curve2::line(a, b)});
    };
    for (auto* path : {&m_fixed, &m_tail})
        for (size_t i = 1; i < path->size(); ++i)
            line(mm((*path)[i - 1]), mm((*path)[i]));
    if (!m_tail.empty()) {
        const auto p = mm(m_tail.back());
        for (drawing::P2 d : {drawing::P2{1, 0}, drawing::P2{0, 1}})
            line(p - d, p + d);
    }
    return items;
}
} // namespace bl::ui
