#include "ui/board/NetCommands.h"

#include "board/PageLook.h"
#include "core/Settings.h"
#include "electrical/BusName.h"
#include "ui/DocumentView.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"
#include "ui/board/NetDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCompleter>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QTableWidget>

#include <algorithm>
#include <cmath>

namespace bl::ui {

using electrical::kGrid;
using planar::Point;

namespace {

constexpr double kReach = 0.65 * kGrid;

Point pointOf(const SheetHit& hit) {
    const drawing::P2 at = hit.at;
    return {planar::fromMm(at.x), planar::fromMm(at.y)};
}
Point toGrid(Point p) {
    const auto snap = [](std::int64_t v) { return std::llround(static_cast<double>(v) / kGrid) * kGrid; };
    return {snap(p.x), snap(p.y)};
}
drawing::P2 mm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

const board::Page& pageOf(const SchematicView& view) {
    const board::Circuit& circuit = view.document()->circuit();
    return circuit.pages.at(std::max(0, board::pageAt(circuit, view.page())));
}

// All that is one bus with this line or name.
QSet<QUuid> linesOfBus(const board::Page& page, const QUuid& lineOrName) {
    const auto noPins = [](const electrical::PlacedSymbol&) { return std::span<const electrical::Pin>(); };
    const electrical::Joints joints = electrical::jointsOf(page, noPins);
    int piece = -1;
    for (int i = 0; i < page.lines.size(); ++i) {
        piece = page.lines[i].id == lineOrName ? joints.lines[i] : piece;
    }
    for (int i = 0; i < page.labels.size(); ++i) {
        piece = page.labels[i].id == lineOrName ? joints.labels[i] : piece;
    }
    QSet<QUuid> out;
    for (int i = 0; i < page.lines.size(); ++i) {
        if (page.lines[i].bus && joints.lines[i] == piece) {
            out.insert(page.lines[i].id);
        }
    }
    return out;
}

QString lastSupply, lastGround; // of this session: the key gives the same again

} // namespace

// --- names, supplies and marks ----------------------------------------------------------------------------

QString NameCommand::id() const {
    return m_kind == Kind::Label ? QStringLiteral("board.label") : m_kind == Kind::Mark ? QStringLiteral("board.noConnect")
           : m_ground            ? QStringLiteral("board.ground")
                                 : QStringLiteral("board.supply");
}
QString NameCommand::title() const {
    return m_kind == Kind::Label ? tr("Net Label") : m_kind == Kind::Mark ? tr("Not Connected") : m_ground ? tr("Ground") : tr("Supply");
}
QString NameCommand::iconName() const {
    return m_kind == Kind::Label ? QStringLiteral("net-label") : m_kind == Kind::Mark ? QStringLiteral("not-connected")
           : m_ground            ? QStringLiteral("supply-ground")
                                 : QStringLiteral("supply");
}

void NameCommand::start() {
    m_view = m_host.activeView()->board()->schematic();
    if (m_kind == Kind::Label) {
        auto* group = m_host.panel().addGroup(tr("Name"));
        m_name = new QLineEdit;
        m_name->setPlaceholderText(tr("SDA or D[0..7]"));
        QStringList known;
        for (const board::Net& net : m_view->document()->circuit().nets) {
            if (net.given) { // of a block's net the name without the block
                known << net.name.mid(net.name.lastIndexOf(QLatin1Char('/')) + 1);
            }
        }
        known.removeDuplicates();
        known.sort(Qt::CaseInsensitive);
        auto* completer = new QCompleter(known, m_name);
        completer->setCaseSensitivity(Qt::CaseInsensitive);
        m_name->setCompleter(completer);
        group->addRow(tr("Name"), m_name);
        m_reach = group->addChoice(tr("Holds on"), {tr("All pages"), tr("This page only")});
        m_count = group->addCheck(tr("Count up after each"), false);
        m_count->setToolTip(tr("D0 is followed by D1"));
        const auto again = [this] {
            m_known.clear();
            if (m_at) {
                follow(*m_at);
            }
        };
        connect(m_name, &QLineEdit::textChanged, this, again);
        connect(m_reach, &QComboBox::currentIndexChanged, this, again);
        m_host.panel().setMessage(tr("Type the name and click a wire, a pin or a bus. Wires with one name are one net. Several signals "
                                     "belong on a bus: D[0..7], D[7..0] or I2C{SDA SCL}. Esc ends."));
    } else if (m_kind == Kind::Supply) {
        auto* group = m_host.panel().addGroup(tr("Supplies"));
        m_list = new QListWidget;
        m_list->setFocusPolicy(Qt::NoFocus);
        m_list->setMinimumHeight(220);
        group->addRow({}, m_list);
        listSupplies();
        connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
            if (row < 0 || row >= m_supplies.size()) {
                return;
            }
            const board::SupplyKind& kind = m_supplies[row];
            (board::isGround(kind.name, kind.symbol) ? lastGround : lastSupply) = kind.name;
            m_symbol = board::supplySymbol(m_view->document()->design(), board::symbolFolders(board::Libraries::global()), kind.symbol);
            if (!m_symbol) {
                m_symbol = board::supplySymbol({}, {}, QStringLiteral("supply"));
                m_host.showStatus(tr("The symbol %1 is in no library now. The usual one is drawn.").arg(kind.symbol), 6000);
            }
            m_known.clear();
            if (m_at) {
                follow(*m_at);
            }
        });
        const auto row = [&](const QString& wanted) {
            for (int i = 0; i < m_supplies.size(); ++i) {
                if (m_supplies[i].name == wanted && board::isGround(wanted, m_supplies[i].symbol) == m_ground) {
                    return i;
                }
            }
            for (int i = 0; i < m_supplies.size(); ++i) {
                if (board::isGround(m_supplies[i].name, m_supplies[i].symbol) == m_ground) {
                    return i;
                }
            }
            return 0;
        };
        m_list->setCurrentRow(row(m_ground ? lastGround : lastSupply));
        auto* edit = new QPushButton(tr("Your Supplies…"));
        group->addRow({}, edit);
        connect(edit, &QPushButton::clicked, this, [this] {
            SupplyDialog dialog(m_view->document()->design(), m_view);
            if (dialog.exec() == QDialog::Accepted) {
                const QString now = m_supplies.value(m_list->currentRow()).name;
                listSupplies();
                const auto it = std::ranges::find(m_supplies, now, &board::SupplyKind::name);
                m_list->setCurrentRow(it == m_supplies.end() ? 0 : static_cast<int>(it - m_supplies.begin()));
            }
        });
        m_host.panel().setMessage(tr("Click a pin, a wire or a free place. All of one name are one net, on every page. Esc ends."));
    } else {
        m_host.panel().setMessage(tr("Click a pin that stays open on purpose, or a mark to take it away. Pins without a wire are framed. Esc ends."));
    }
    if (m_kind != Kind::Mark) {
        auto* turn = new QPushButton(m_name ? tr("Turn") : tr("Turn (R)")); // R goes into a name
        turn->setFocusPolicy(Qt::NoFocus);
        m_host.panel().addGroup(tr("Direction"))->addRow({}, turn);
        connect(turn, &QPushButton::clicked, this, [this] { this->turn(); });
    }
    m_open = m_kind == Kind::Mark ? openPins() : std::vector<Point>();
    m_view->setTool(this);
    m_name ? m_name->setFocus() : m_view->setFocus();
}

void NameCommand::listSupplies() {
    const QSignalBlocker quiet(m_list);
    m_supplies = board::suppliesFor(m_view->document()->design(), Settings::global());
    m_list->clear();
    const board::Design& design = m_view->document()->design();
    const auto symbols = board::supplySymbols(design, board::symbolFolders(board::Libraries::global()));
    for (const board::SupplyKind& kind : m_supplies) {
        const auto symbol = std::ranges::find_if(symbols, [&](const auto& s) { return s->name == kind.symbol; });
        m_list->addItem(new QListWidgetItem(symbol == symbols.end() ? QIcon() : symbolIcon(**symbol, design.drafting.symbols), kind.name));
    }
}

void NameCommand::cancel() {
    if (m_view) {
        m_view->say({});
        m_view->setTool(nullptr);
    }
}

void NameCommand::unitsChanged() {
    m_known.clear();
    m_open = m_kind == Kind::Mark ? openPins() : std::vector<Point>();
    if (m_at) {
        follow(*m_at);
    }
}

std::vector<Point> NameCommand::openPins() const {
    std::vector<Point> out;
    const board::BoardDocument& document = *m_view->document();
    const board::Page& page = pageOf(*m_view);
    const auto pinsOf = board::pinsIn(document.design());
    QSet<std::pair<QUuid, QString>> open;
    for (const board::OpenPin& pin : document.drawn().open) {
        if (!pin.marked) {
            open.insert({pin.pin.component, pin.pin.number});
        }
    }
    for (const electrical::PlacedSymbol& s : page.symbols) {
        for (const electrical::Pin& pin : pinsOf(s)) {
            if (open.contains({s.part, pin.number})) {
                out.push_back(s.pose.apply(pin.at));
            }
        }
    }
    return out;
}

QString NameCommand::name() const {
    return m_kind == Kind::Label ? m_name->text().trimmed() : m_kind == Kind::Supply ? m_supplies.value(m_list->currentRow()).name : QString();
}

void NameCommand::setName(const QString& name, bool onPage) {
    m_name->setText(name);
    m_reach->setCurrentIndex(onPage);
}

void NameCommand::turn() {
    if (m_kind == Kind::Label && !m_turns && m_at) {
        const electrical::Label label{.at = *m_at, .text = name(), .onPage = m_reach->currentIndex() == 1};
        m_turns = board::turnsFor(pageOf(*m_view), label);
    }
    m_turns = (m_turns.value_or(0) + 1) & 3;
    if (m_at) {
        follow(*m_at);
    }
}

bool NameCommand::apply(board::Design& design, Point at) const {
    const QUuid page = m_view->page();
    if (m_kind == Kind::Label) {
        return !board::addLabel(design, page, at, name(), m_reach->currentIndex() == 1, m_turns).isNull();
    }
    return m_symbol && !board::addSupply(design, page, {at, m_turns.value_or(0)}, name(), *m_symbol).isNull();
}

void NameCommand::follow(Point at) {
    m_at = at;
    m_items.clear();
    const board::BoardDocument& document = *m_view->document();
    const board::Page& page = pageOf(*m_view);
    const board::Meeting there = board::meetingAt(document.design(), document.drawn(), page.id, at);
    const QString text = name();
    if (m_kind == Kind::Mark) {
        const bool marked = std::ranges::any_of(page.openMarks, [&](const electrical::OpenMark& m) { return m.at == at; });
        m_warns = !marked && !there.net.isNull();
        m_said = marked              ? tr("Takes this mark away")
                 : there.pin.isEmpty() ? QString()
                 : there.net.isNull()  ? tr("Marks pin %1").arg(there.pin)
                 : there.named         ? tr("Pin %1 is connected to %2").arg(there.pin, there.name)
                                       : tr("Pin %1 is connected").arg(there.pin);
        const auto line = [&](drawing::P2 a, drawing::P2 b) { m_items.push_back({drawing::Layer::Symbol, {}, -1, drawing::Curve2::line(a, b)}); };
        line(mm(at) + drawing::P2{-0.9, -0.9}, mm(at) + drawing::P2{0.9, 0.9});
        line(mm(at) + drawing::P2{-0.9, 0.9}, mm(at) + drawing::P2{0.9, -0.9});
        m_view->say(m_said, m_warns);
        m_view->update();
        return;
    }
    // Only another net under the pointer, or another name, needs a new answer.
    const QString reach = QString::number(m_reach ? m_reach->currentIndex() : 0);
    const QString key = QStringList{there.line.toString(), there.pin, text, reach}.join(QLatin1Char('|'));
    if (key != m_known) {
        m_known = key;
        m_warns = true;
        const bool bus = electrical::isBus(text);
        if (text.isEmpty()) {
            m_said = m_name ? tr("Type a name first") : tr("Choose a supply first");
        } else if (const QString fault = electrical::faultOf(text); !fault.isEmpty()) {
            m_said = fault;
        } else if (bus && !there.bus && !there.empty()) {
            m_said = tr("%1 stands for several signals, so it belongs on a bus").arg(text);
        } else if (!bus && there.bus) {
            m_said = tr("This is a bus: it needs the names of its signals, such as D[0..7]");
        } else if (there.empty()) {
            m_warns = false;
            m_said = bus ? tr("No bus is here yet") : tr("Nothing is here yet. A wire that is drawn to it gets the name");
        } else {
            const board::Trial trial = board::tried(document.design(), [&](board::Design& d) { return apply(d, at); });
            const board::Meeting after = board::meetingAt(trial.design, trial.drawn, page.id, at);
            const QString other = bus ? there.busNames.value(0) : there.named ? there.name : QString();
            const bool same = bus ? other == text : board::isCalled(other, text);
            m_warns = trial.effect.joinsNames || (!other.isEmpty() && !same);
            m_said = !trial.effect.empty()                ? trial.effect.text()
                     : bus && !other.isEmpty() && !same
                         ? tr("A second name beside %1: their signals are joined one by one").arg(other)
                     : !other.isEmpty() && !same          ? tr("A second name for %1. It is called %2 then").arg(other, after.name)
                     : !bus && !other.isEmpty() && after.name != other ? tr("%1 is called %2 then").arg(other, after.name)
                     : !other.isEmpty()                   ? tr("Is called %1 already").arg(other)
                     : there.pin.isEmpty() || there.wire  ? tr("Names this %1 %2").arg(bus ? tr("bus") : tr("wire"), text)
                                                          : tr("Names pin %1 %2").arg(there.pin, text);
        }
    }
    if (m_kind == Kind::Label && !text.isEmpty()) {
        electrical::Label label{.at = at, .text = text, .onPage = m_reach->currentIndex() == 1};
        label.turns = m_turns.value_or(board::turnsFor(page, label, there.pin.isEmpty() ? std::nullopt : std::optional(there.side)));
        m_items = board::labelsOf(electrical::Page{.lines = page.lines, .labels = {label}});
    } else if (m_kind == Kind::Supply && m_symbol) {
        m_items = electrical::itemsOf(*m_symbol, 1, document.design().drafting.symbols, {at, m_turns.value_or(0)}, {{QStringLiteral("value"), text}});
    }
    m_view->say(m_said, m_warns);
    m_view->update();
}

void NameCommand::sheetMoved(const SheetHit& hit) {
    const board::Page& page = pageOf(*m_view);
    const Point at = pointOf(hit);
    if (m_kind == Kind::Mark) {
        double reach = 2.0 * kReach;
        std::optional<Point> best;
        const auto test = [&](Point p) {
            if (const double d = std::hypot(double(p.x - at.x), double(p.y - at.y)); d <= reach) {
                reach = d;
                best = p;
            }
        };
        const auto pinsOf = board::pinsIn(m_view->document()->design());
        for (const electrical::PlacedSymbol& s : page.symbols) {
            for (const electrical::Pin& pin : pinsOf(s)) {
                test(s.pose.apply(pin.at));
            }
        }
        std::ranges::for_each(page.openMarks, [&](const electrical::OpenMark& m) { test(m.at); });
        if (best) {
            follow(*best);
        } else {
            sheetLeft();
        }
        return;
    }
    const bool bus = electrical::isBus(name());
    const auto snap = board::nameSnap(m_view->document()->design(), page, at, kReach, bus);
    follow(snap.value_or(toGrid(at)));
}

void NameCommand::sheetClicked(const SheetHit& hit) {
    sheetMoved(hit);
    if (m_at) {
        put(*m_at);
    }
    if (m_name) { // the next name is typed at once
        m_name->setFocus();
        m_name->selectAll();
    }
}

bool NameCommand::put(Point at) {
    follow(at);
    board::BoardDocument& document = *m_view->document();
    const QUuid page = m_view->page();
    if (m_kind == Kind::Mark) {
        const board::Meeting there = board::meetingAt(document.design(), document.drawn(), page, at);
        const bool marked = std::ranges::any_of(pageOf(*m_view).openMarks, [&](const electrical::OpenMark& m) { return m.at == at; });
        if (!marked && (there.pin.isEmpty() || !there.net.isNull())) {
            m_host.showStatus(m_said.isEmpty() ? tr("There is no pin here.") : m_said);
            return false;
        }
        return document.transact(marked ? tr("Take Mark Away") : tr("Not Connected"), [&](board::Design& design) {
            auto& marks = design.circuit.pages[board::pageAt(design.circuit, page)].openMarks;
            if (marked) {
                marks.removeIf([&](const electrical::OpenMark& m) { return m.at == at; });
            } else {
                marks.append({QUuid::createUuid(), at});
            }
            return true;
        });
    }
    const QString text = name();
    const board::Meeting there = board::meetingAt(document.design(), document.drawn(), page, at);
    const bool bus = electrical::isBus(text);
    if (text.isEmpty() || !electrical::faultOf(text).isEmpty() || (bus && !there.bus && !there.empty()) || (!bus && there.bus)) {
        m_host.showStatus(m_said, 6000);
        return false;
    }
    const QString said = m_said;
    const bool warns = m_warns;
    const bool done = document.transact(m_kind == Kind::Label ? tr("Label %1").arg(text) : tr("Supply %1").arg(text),
                                        [&](board::Design& design) { return apply(design, at); });
    if (done && warns) {
        m_host.showStatus(said, 6000);
    }
    m_turns = m_kind == Kind::Label ? std::nullopt : m_turns;
    if (done && m_count && m_count->isChecked()) {
        static const QRegularExpression number(QStringLiteral("(\\d+)(\\D*)$"));
        if (const auto match = number.match(text); match.hasMatch() && !bus) {
            m_name->setText(text.left(match.capturedStart()) + QString::number(match.captured(1).toInt() + 1) + match.captured(2));
        }
    }
    return done;
}

void NameCommand::sheetLeft() {
    m_at.reset();
    m_items.clear();
    m_view->say({});
    m_view->update();
}

std::vector<drawing::Item> NameCommand::overlay() const {
    std::vector<drawing::Item> out = m_items;
    for (const Point p : m_open) {
        const drawing::P2 at = mm(p);
        const double r = 0.7;
        out.push_back({drawing::Layer::Dimension, {}, -1,
                       drawing::Curve2::polyline({{at.x - r, at.y - r}, {at.x + r, at.y - r}, {at.x + r, at.y + r}, {at.x - r, at.y + r},
                                                  {at.x - r, at.y - r}})});
    }
    return out;
}

// --- a bus and the pins of a chip ------------------------------------------------------------------------------

void BusJoinCommand::start() {
    m_view = m_host.activeView()->board()->schematic();
    auto* group = m_host.panel().addGroup(tr("Bus"));
    m_which = group->addText();
    m_signals = new QLineEdit;
    m_signals->setToolTip(tr("All of the bus, or some: D[0..3], D7"));
    group->addRow(tr("Signals"), m_signals);
    m_reversed = group->addCheck(tr("The other way round"), false);
    auto* pins = m_host.panel().addGroup(tr("Pins"));
    m_table = new QTableWidget(0, 3);
    m_table->setHorizontalHeaderLabels({tr("Signal"), tr("Pin"), tr("Name")});
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_table->verticalHeader()->hide();
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setSelectionMode(QAbstractItemView::NoSelection);
    m_table->setFocusPolicy(Qt::NoFocus);
    m_table->setMinimumHeight(260);
    pins->addRow({}, m_table);
    m_notes = pins->addText();
    connect(m_signals, &QLineEdit::textEdited, this, [this] { plan(); });
    connect(m_reversed, &QCheckBox::toggled, this, [this] { plan(); });
    m_view->setTool(this);
    m_view->setFocus();

    // The one that is selected, or the only one.
    const board::Page& page = pageOf(*m_view);
    QSet<QStringList> all;
    QUuid only, chosen;
    for (const electrical::Label& l : page.labels) {
        if (electrical::isBus(l.text)) {
            only = l.id;
            all.insert(electrical::busNamesAt(page, l.id));
        }
    }
    for (const QUuid& id : m_view->selection()) {
        chosen = electrical::busNamesAt(page, id).isEmpty() ? chosen : id;
    }
    m_view->clearSelection();
    takeBus(!chosen.isNull() ? chosen : all.size() == 1 ? only : QUuid());
}

void BusJoinCommand::cancel() {
    if (m_view) {
        m_view->say({});
        m_view->setTool(nullptr);
    }
}

bool BusJoinCommand::escapePressed() {
    if (m_bus.isNull()) {
        return false;
    }
    takeBus({});
    return true;
}

void BusJoinCommand::unitsChanged() {
    const board::Page& page = pageOf(*m_view);
    if (!m_bus.isNull() && electrical::busNamesAt(page, m_bus).isEmpty()) {
        takeBus({}); // it is gone
        return;
    }
    plan();
}

void BusJoinCommand::takeBus(const QUuid& bus) {
    m_bus = bus;
    m_pin.clear();
    m_symbol = {};
    const QStringList names = bus.isNull() ? QStringList() : electrical::busNamesAt(pageOf(*m_view), bus);
    m_which->setText(names.isEmpty() ? tr("None yet") : names.join(QStringLiteral(", ")));
    m_signals->setText(names.value(0));
    m_signals->setEnabled(!names.isEmpty());
    m_host.panel().setMessage(names.isEmpty() ? tr("Click a bus that has a name. Esc ends.")
                                              : tr("Point at a pin of the chip: the others that go with it are found by their names, their "
                                                   "numbers or their places. Click to join them. Esc chooses another bus."));
    plan();
}

void BusJoinCommand::reverse(bool on) { m_reversed->setChecked(on); }

std::optional<board::BusJoin> BusJoinCommand::how() const {
    if (m_bus.isNull() || m_pin.isEmpty()) {
        return {};
    }
    return board::BusJoin{.page = m_view->page(), .bus = m_bus, .symbol = m_symbol, .start = m_pin, .pins = {},
                          .signalNames = electrical::signalsOf(m_signals->text()), .reversed = m_reversed->isChecked()};
}

void BusJoinCommand::plan() {
    m_items.clear();
    m_table->setRowCount(0);
    m_notes->clear();
    const auto wanted = how();
    if (wanted && !wanted->signalNames.isEmpty()) {
        board::Design next = m_view->document()->design();
        const board::BusJoined done = board::joinBus(next, *wanted);
        m_table->setRowCount(static_cast<int>(done.rows.size()));
        for (int i = 0; i < done.rows.size(); ++i) {
            const board::BusRow& row = done.rows[i];
            const QStringList cells{row.signal, row.pin, row.pinName};
            for (int k = 0; k < 3; ++k) {
                auto* cell = new QTableWidgetItem(cells[k]);
                if (!row.kept.isEmpty()) {
                    cell->setForeground(QColor(156, 59, 25));
                    cell->setToolTip(tr("Pin %1 %2").arg(row.pin, row.kept));
                }
                m_table->setItem(i, k, cell);
            }
        }
        m_notes->setText(done.problem.isEmpty() ? done.notes.join(QLatin1Char(' ')) : done.problem);
        if (done.problem.isEmpty()) {
            electrical::Page added;
            const QSet<QUuid> bus = linesOfBus(next.circuit.pages[board::pageAt(next.circuit, wanted->page)], m_bus);
            const board::Page& on = next.circuit.pages[board::pageAt(next.circuit, wanted->page)];
            for (const electrical::Line& l : on.lines) {
                if (!bus.contains(l.id) && !done.added.contains(l.id)) {
                    continue;
                }
                added.lines.append(l);
                m_items.push_back({l.bus ? drawing::Layer::Bus : drawing::Layer::Wire, {}, -1, drawing::Curve2::line(mm(l.from), mm(l.to))});
            }
            for (const electrical::Label& l : on.labels) {
                if (done.added.contains(l.id)) {
                    added.labels.append(l);
                }
            }
            const auto names = board::labelsOf(added);
            m_items.insert(m_items.end(), names.begin(), names.end());
        }
        const QString joins = done.joined() == 1 ? tr("Joins %1 to one pin").arg(m_signals->text())
                                                 : tr("Joins %1 to %2 pins").arg(m_signals->text()).arg(done.joined());
        m_view->say(done.problem.isEmpty() ? joins : done.problem,
                    !done.problem.isEmpty() || !done.notes.isEmpty());
    } else {
        m_view->say({});
    }
    m_view->update();
}

void BusJoinCommand::sheetMoved(const SheetHit& hit) {
    const Point at = pointOf(hit);
    const board::Page& page = pageOf(*m_view);
    const auto pinsOf = board::pinsIn(m_view->document()->design());
    // The nearest pin, of the symbol under the pointer from anywhere on it.
    double reach = 1.5 * kGrid;
    QUuid symbol;
    QString pin;
    for (const electrical::PlacedSymbol& s : page.symbols) {
        for (const electrical::Pin& p : pinsOf(s)) {
            const Point there = s.pose.apply(p.at);
            const double away = std::hypot(double(there.x - at.x), double(there.y - at.y)) * (s.id == hit.annotation ? 0.1 : 1.0);
            if (away <= reach) {
                reach = away;
                symbol = s.id;
                pin = p.number;
            }
        }
    }
    if (symbol != m_symbol || pin != m_pin) {
        m_symbol = symbol;
        m_pin = pin;
        plan();
    }
}

void BusJoinCommand::sheetClicked(const SheetHit& hit) {
    sheetMoved(hit);
    const board::Page& page = pageOf(*m_view);
    const auto wanted = how();
    if (!wanted) {
        const Point at = pointOf(hit);
        QUuid bus;
        if (const auto snap = board::nameSnap(m_view->document()->design(), page, at, kReach, true)) {
            bus = board::meetingAt(m_view->document()->design(), m_view->document()->drawn(), page.id, *snap).line;
        }
        for (const electrical::Label& l : page.labels) { // or by its name
            if (bus.isNull() && l.id == hit.annotation && electrical::isBus(l.text)) {
                bus = l.id;
            }
        }
        if (bus.isNull()) {
            m_host.showStatus(m_bus.isNull() ? tr("Click a bus first: a thick line with a name.") : tr("Click a pin of the chip."));
        } else if (electrical::busNamesAt(page, bus).isEmpty()) {
            m_host.showStatus(tr("This bus has no name yet. Place a label such as D[0..7] on it (L)."), 6000);
        } else {
            takeBus(bus);
        }
        return;
    }
    if (const QString fault = electrical::faultOf(m_signals->text()); !fault.isEmpty()) {
        m_host.showStatus(fault, 6000);
        return;
    }
    board::BusJoined done;
    m_view->document()->transact(tr("Join Bus to Pins"), [&](board::Design& design) {
        done = board::joinBus(design, *wanted);
        return done.problem.isEmpty();
    });
    const QString joined = done.joined() == 1 ? tr("One pin is joined.") : tr("%1 pins are joined.").arg(done.joined());
    m_host.showStatus(done.problem.isEmpty() ? (QStringList{joined} + done.notes).join(QLatin1Char(' ')) : done.problem, 8000);
}

void BusJoinCommand::sheetLeft() {
    if (!m_pin.isEmpty()) {
        m_pin.clear();
        m_symbol = {};
        plan();
    }
}

std::vector<drawing::Item> BusJoinCommand::overlay() const {
    std::vector<drawing::Item> out = m_items;
    if (out.empty() && !m_bus.isNull()) { // the bus that was chosen
        const board::Page& page = pageOf(*m_view);
        const QSet<QUuid> bus = linesOfBus(page, m_bus);
        for (const electrical::Line& l : page.lines) {
            if (bus.contains(l.id)) {
                out.push_back({drawing::Layer::Bus, {}, -1, drawing::Curve2::line(mm(l.from), mm(l.to))});
            }
        }
    }
    return out;
}

} // namespace bl::ui
