#include "ui/board/WireCommand.h"

#include "board/BusJoin.h"
#include "board/PageLook.h"
#include "electrical/BusName.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"

#include <QCheckBox>
#include <QKeyEvent>
#include <QLineEdit>
#include <QLabel>
#include <QShortcut>

namespace bl::ui {
using planar::Point;

namespace {

constexpr double kReach = 0.65 * electrical::kGrid;

const board::Page& pageOf(const SchematicView& view, const QUuid& page) {
    const auto& circuit = view.document()->circuit();
    return circuit.pages.at(std::max(0, board::pageAt(circuit, page)));
}

} // namespace

void WireCommand::start() {
    m_view = m_host.activeView()->board()->schematic();
    m_page = m_view->page();
    auto* group = m_host.panel().addGroup(tr("Path"));
    group->addText()->setText(m_bus ? tr("Click a start point. Click to set corners. Tab swaps the bend. Double-click or Enter ends it. "
                                         "Esc discards this bus.")
                                    : tr("Click a pin or a start point. Click to set corners. Tab swaps the bend. "
                                         "Finish on a pin, wire or bus, or double-click. Esc discards this wire."));
    connect(group->addCheck(tr("Free angles"), false), &QCheckBox::toggled, this, [this](bool free) {
        m_free = free;
        if (m_hit)
            sheetMoved(*m_hit);
    });
    auto* names = m_host.panel().addGroup(tr("Name"));
    m_name = new QLineEdit;
    m_name->setPlaceholderText(m_bus ? tr("D[0..7] or I2C{SDA SCL}") : tr("Type it while you draw"));
    names->addRow(tr("Name"), m_name);
    m_onPage = names->addCheck(tr("On this page only"), false);
    const auto again = [this] {
        if (m_hit)
            sheetMoved(*m_hit);
    };
    connect(m_name, &QLineEdit::textChanged, this, again);
    connect(m_onPage, &QCheckBox::toggled, this, again);
    auto* tab = new QShortcut(QKeySequence(Qt::Key_Tab), m_view);
    tab->setContext(Qt::WidgetShortcut);
    connect(tab, &QShortcut::activated, this, [this] {
        m_up = !m_up;
        if (m_hit)
            sheetMoved(*m_hit);
    });
    connect(this, &QObject::destroyed, tab, &QObject::deleteLater);
    m_view->installEventFilter(this);
    m_view->setTool(this);
    m_view->setFocus();
}

void WireCommand::cancel() {
    if (m_view) {
        m_view->removeEventFilter(this);
        m_view->say({});
        m_view->setTool(nullptr);
    }
}

// Once a wire is started, letters are its name and no shortcuts.
bool WireCommand::eventFilter(QObject* watched, QEvent* event) {
    if (watched == m_view && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress) && (!m_fixed.empty() || m_from)) {
        auto* key = static_cast<QKeyEvent*>(event);
        const QString text = key->text();
        const bool letter = text.size() == 1 && text.front().isPrint() && !(key->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)) &&
                            (text != QLatin1String(" ") || !m_name->text().isEmpty());
        const bool back = key->key() == Qt::Key_Backspace && !m_name->text().isEmpty();
        if (letter || back) {
            if (event->type() == QEvent::KeyPress)
                m_name->setText(back ? m_name->text().chopped(1) : m_name->text() + text);
            event->accept();
            return true;
        }
    }
    return InteractiveCommand::eventFilter(watched, event);
}

void WireCommand::clear() {
    m_fixed.clear();
    m_tail.clear();
    m_from.reset();
    m_entered = {};
    m_known.clear();
    const QSignalBlocker quiet(m_name);
    m_name->clear();
}

bool WireCommand::escapePressed() {
    if (m_fixed.empty() && !m_from)
        return false;
    clear();
    sheetLeft();
    return true;
}

bool WireCommand::enterPressed() {
    if ((m_fixed.empty() && !m_from) || !m_hit)
        return false;
    sheetDoubleClicked(*m_hit);
    return true;
}

void WireCommand::sheetLeft() {
    m_hit.reset();
    m_tail.clear();
    m_view->say({});
    m_view->update();
}

bool WireCommand::isBus() const { return m_bus || electrical::isBus(m_name->text().trimmed()); }

std::optional<electrical::BusEntry> WireCommand::entry(Point at, Point from) const {
    // Not where this wire goes in at its other end.
    auto page = pageOf(*m_view, m_page);
    for (size_t i = 1; i < m_fixed.size(); ++i)
        page.lines.append({{}, m_fixed[i - 1], m_fixed[i]});
    return electrical::busEntry(page, at, from, kReach);
}

void WireCommand::sheetMoved(const SheetHit& hit) {
    if (m_page != m_view->page()) {
        clear();
        m_page = m_view->page();
    }
    m_hit = hit;
    m_entered = {};
    const auto& design = m_view->document()->design();
    const auto& page = pageOf(*m_view, m_page);
    auto space = board::wireSpace(design, page);
    const auto point = [](drawing::P2 p) { return Point{planar::fromMm(p.x), planar::fromMm(p.y)}; };
    const bool bus = isBus();
    const auto snap = board::nameSnap(design, page, point(hit.at), kReach, bus);
    auto end = snap.value_or(point(hit.snap.value_or(hit.at)));
    m_join = snap || (!bus && space.pins.contains(end));
    std::optional<electrical::BusEntry> into;
    const auto start = m_fixed.empty() ? m_from : std::optional(m_fixed.back());
    if (const auto on = bus || snap ? std::nullopt : board::nameSnap(design, page, point(hit.at), kReach, true)) {
        m_entered = board::meetingAt(design, {}, m_page, *on).line;
        if (start) {
            into = entry(*on, *start);
            m_join = into.has_value();
        }
        end = into ? into->out : *on;
    }
    std::vector<Point> head; // out of the bus it starts on
    if (m_from && m_fixed.empty())
        if (const auto out = entry(*m_from, end))
            head = {out->in, out->out};
    const auto a = !head.empty() ? head.back() : start.value_or(end);
    if (m_fixed.empty() && !m_from)
        m_tail = {end};
    else if (m_from && m_fixed.empty() && head.empty())
        m_tail.clear(); // no room on the bus
    else if (m_free)
        m_tail = {a, end};
    else if (a == end)
        m_tail = {end};
    else {
        if (!bus)
            electrical::avoidOthers(space, page, board::pinsIn(design), a, end);
        m_tail = electrical::wirePath(a, end, space, m_up);
    }
    if (!m_tail.empty() && !head.empty())
        m_tail.insert(m_tail.begin(), head.front());
    if (!m_tail.empty() && into)
        m_tail.push_back(into->in);
    tell();
    m_view->update();
}

std::optional<WireCommand::Drawn> WireCommand::drawn() const {
    Drawn out;
    for (const auto* part : {&m_fixed, &m_tail})
        for (const auto p : *part)
            if (out.path.empty() || out.path.back() != p)
                out.path.push_back(p);
    if (out.path.size() < 2)
        return {};
    const auto& page = pageOf(*m_view, m_page);
    out.name = m_name->text().trimmed();
    const bool bus = isBus();
    // At a bus: under the next name of it, if nobody typed one and the wire has none yet.
    const auto end = [&](Point p) { return !bus && electrical::onBus(page, p); };
    const bool first = end(out.path.front()), last = end(out.path.back());
    if (out.name.isEmpty() && (first || last)) {
        const auto& document = *m_view->document();
        const auto line = board::meetingAt(document.design(), {}, m_page, first ? out.path.front() : out.path.back()).line;
        const auto other = board::meetingAt(document.design(), document.drawn(), m_page, first ? out.path.back() : out.path.front());
        const auto names = electrical::busNamesAt(page, line);
        const bool known = other.named && std::ranges::any_of(names, [&](const QString& n) {
            return std::ranges::any_of(electrical::signalsOf(n), [&](const QString& signal) { return board::isCalled(other.name, signal); });
        });
        out.name = known ? QString() : board::nextSignal(page, line);
    }
    if (!out.name.isEmpty()) {
        const bool loose = !m_join && !last;
        auto level = out.path; // the slanted ends are no place for a name
        if (first)
            level.erase(level.begin());
        if (last)
            level.pop_back();
        out.at = board::spotFor(page, level.empty() ? out.path : level, out.name, loose);
    }
    return out;
}

bool WireCommand::put(board::Design& design, const Drawn& what) const {
    const int i = board::pageAt(design.circuit, m_page);
    if (i < 0)
        return false;
    auto& page = design.circuit.pages[i];
    isBus() ? electrical::addBus(page, what.path) : electrical::addWire(page, what.path);
    if (!what.name.isEmpty()) {
        // A member taken out of a bus has a plain name: it joins the bus on this page.
        const bool member = m_name->text().trimmed().isEmpty();
        board::addLabel(design, m_page, what.at, what.name, member || m_onPage->isChecked());
    }
    return true;
}

// What the wire would do if it ended here.
void WireCommand::tell() {
    const QString typed = m_name->text().trimmed();
    if (m_tail.empty()) {
        m_view->say(m_from && m_fixed.empty() ? tr("There is no room for another wire on the bus here") : tr("No clear wire path here"), true);
        return;
    }
    const auto what = drawn();
    if (!what) {
        m_view->say({});
        m_known.clear();
        return;
    }
    if (const QString fault = electrical::faultOf(typed); !fault.isEmpty()) {
        m_view->say(fault, true);
        m_known.clear();
        return;
    }
    const auto& document = *m_view->document();
    const auto there = board::meetingAt(document.design(), document.drawn(), m_page, what->path.back());
    const auto key = QStringList{there.line.toString(), there.pin, what->name, QString::number(m_onPage->isChecked()),
                                 QString::number(m_join)}.join(QLatin1Char('|'));
    if (key == m_known)
        return;
    m_known = key;
    if (isBus()) {
        if (!there.pin.isEmpty()) {
            m_view->say(tr("A bus is joined to pins by its names: use Join Bus to Pins (J)"), true);
            return;
        }
    } else if (!m_join && what->name.isEmpty()) {
        m_view->say({});
        return;
    }
    const auto trial = board::tried(document.design(), [&](board::Design& d) { return put(d, *what); });
    const QString signal = !what->name.isEmpty() && typed.isEmpty() ? tr("Takes %1 out of the bus.").arg(what->name) : QString();
    m_view->say((signal + QLatin1Char(' ') + trial.effect.text()).trimmed(), trial.effect.joinsNames);
}

void WireCommand::sheetClicked(const SheetHit& hit) {
    sheetMoved(hit);
    if (m_tail.empty()) {
        m_host.showStatus(tr("No clear wire path. Choose another corner."));
        return;
    }
    if (m_fixed.empty() && !m_from && !m_entered.isNull()) {
        m_from = m_tail.back(); // which side it leaves the bus on is known with the next place
        return;
    }
    const bool started = !m_fixed.empty() || m_from;
    for (auto p : m_tail)
        if (m_fixed.empty() || m_fixed.back() != p)
            m_fixed.push_back(p);
    m_tail.clear();
    m_from.reset();
    if (started && m_join)
        finish();
}

void WireCommand::sheetDoubleClicked(const SheetHit& hit) {
    if (!m_fixed.empty() || m_from) {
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
    const QString typed = m_name->text().trimmed();
    if (const QString fault = electrical::faultOf(typed); !fault.isEmpty()) {
        m_host.showStatus(fault, 6000);
        return;
    }
    if (m_bus && !typed.isEmpty() && !electrical::isBus(typed)) {
        m_host.showStatus(tr("A bus needs the names of its signals, such as D[0..7] or I2C{SDA SCL}."), 6000);
        return;
    }
    const auto what = drawn();
    const auto before = m_view->document()->circuit();
    const bool bus = isBus();
    m_view->document()->transact(bus ? tr("Bus") : tr("Wire"), [&](board::Design& design) { return put(design, *what); });
    if (const auto effect = board::effectOf(before, m_view->document()->circuit()); effect.joinsNames)
        m_host.showStatus(effect.text(), 6000);
    else if (bus && what->name.isEmpty() && board::meetingAt(m_view->document()->design(), {}, m_page, what->path.front()).busNames.isEmpty())
        m_host.showStatus(tr("The bus has no name yet. Place a label such as D[0..7] on it (L)."), 6000);
    clear();
    m_view->say({});
    m_view->update();
}

std::vector<drawing::Item> WireCommand::overlay() const {
    std::vector<drawing::Item> items;
    if (m_page != m_view->page())
        return items;
    const auto mm = [](Point p) { return drawing::P2{planar::toMm(p.x), planar::toMm(p.y)}; };
    const bool bus = isBus();
    const auto line = [&](drawing::P2 a, drawing::P2 b, bool thick = false) {
        items.push_back({thick ? drawing::Layer::Bus : drawing::Layer::Wire, {}, -1, drawing::Curve2::line(a, b)});
    };
    if (const auto what = drawn()) {
        electrical::Page ghost;
        for (size_t i = 1; i < what->path.size(); ++i) {
            line(mm(what->path[i - 1]), mm(what->path[i]), bus);
            ghost.lines.append({{}, what->path[i - 1], what->path[i], bus});
        }
        if (!what->name.isEmpty()) {
            electrical::Label label{.at = what->at, .text = what->name, .onPage = m_onPage->isChecked() || m_name->text().trimmed().isEmpty()};
            label.turns = board::turnsFor(ghost, label);
            ghost.labels.append(label);
            for (auto& item : board::labelsOf(ghost))
                items.push_back(std::move(item));
        }
    }
    if (!m_tail.empty()) {
        const auto p = mm(m_tail.back());
        for (drawing::P2 d : {drawing::P2{1, 0}, drawing::P2{0, 1}})
            line(p - d, p + d);
    }
    return items;
}
} // namespace bl::ui
