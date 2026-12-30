#include "ui/board/NetDialog.h"

#include "board/BusJoin.h"
#include "core/Settings.h"
#include "drawing/Output.h"
#include "electrical/BusName.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QTableWidget>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {

using board::Design;
using board::NetPlace;
using electrical::Label;

namespace {

template <class T> const T* withId(const QList<T>& list, const QUuid& id) {
    const auto it = std::ranges::find(list, id, &T::id);
    return it == list.end() ? nullptr : &*it;
}

QTableWidget* tableOf(const QStringList& heads) {
    auto* table = new QTableWidget(0, static_cast<int>(heads.size()));
    table->setHorizontalHeaderLabels(heads);
    table->verticalHeader()->hide();
    table->setSelectionBehavior(QAbstractItemView::SelectRows);
    table->setSelectionMode(QAbstractItemView::SingleSelection);
    table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    return table;
}

} // namespace

NetDialog::NetDialog(const Design& design, const QUuid& page, const QUuid& item, const QUuid& net,
                     std::function<void(const QUuid&, const QUuid&)> reveal, QWidget* parent)
    : QDialog(parent), m_design(design), m_result(design), m_page(page), m_item(item), m_net(net), m_reveal(std::move(reveal)),
      m_name(new QLineEdit), m_everywhere(new QRadioButton(tr("Everywhere it is written"))), m_here(new QRadioButton(tr("Here alone"))),
      m_reach(new QComboBox), m_table(tableOf({tr("Page"), tr("What"), tr("Now"), tr("Then")})), m_effect(new QLabel), m_notes(new QLabel),
      m_buttons(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel)), m_later(new QTimer(this)) {
    const int number = board::pageAt(design.circuit, page);
    if (number >= 0 && !item.isNull()) {
        const board::Page& on = design.circuit.pages[number];
        if (const Label* l = withId(on.labels, item)) {
            m_was = l->text;
            m_isLabel = !l->port;
            m_isBus = electrical::isBus(l->text);
            m_wasOnPage = l->onPage;
        } else if (const electrical::Supply* s = withId(on.supplies, item)) {
            m_was = s->name;
        }
    }
    if (const board::Net* it = withId(design.circuit.nets, net); it && m_was.isEmpty()) {
        m_was = it->given ? it->name.mid(it->name.lastIndexOf(QLatin1Char('/')) + 1) : QString();
    }
    setWindowTitle(m_isBus ? tr("Rename Bus") : tr("Rename Net"));
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    layout->addLayout(form);
    m_name->setText(m_was);
    if (const board::Net* it = withId(design.circuit.nets, net); it && !it->given) {
        m_name->setPlaceholderText(tr("%1 has no name of its own yet").arg(it->name));
    }
    form->addRow(tr("Name"), m_name);
    if (!item.isNull()) {
        auto* where = new QVBoxLayout;
        where->addWidget(m_everywhere);
        where->addWidget(m_here);
        form->addRow(tr("Change it"), where);
    }
    const bool nowhere = !m_isBus && net.isNull(); // on nothing yet: there is only this one
    (nowhere ? m_here : m_everywhere)->setChecked(true);
    m_everywhere->setEnabled(!nowhere);
    m_reach->addItems({tr("All pages"), tr("This page only")});
    m_reach->setCurrentIndex(m_wasOnPage);
    if (m_isLabel) {
        form->addRow(tr("This label holds on"), m_reach);
    }
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->setToolTip(tr("Select a place to see it on its page"));
    layout->addWidget(m_table, 1);
    for (QLabel* text : {m_effect, m_notes}) {
        text->setWordWrap(true);
        layout->addWidget(text);
    }
    m_effect->setStyleSheet(QStringLiteral("color: #9C3B19; font-weight: 600;"));
    layout->addWidget(m_buttons);
    resize(560, 420);

    m_later->setSingleShot(true);
    m_later->setInterval(120);
    connect(m_later, &QTimer::timeout, this, &NetDialog::look);
    connect(m_name, &QLineEdit::textChanged, this, [this] {
        m_buttons->button(QDialogButtonBox::Ok)->setEnabled(false); // until it is known what it does
        m_later->start();
    });
    connect(m_everywhere, &QRadioButton::toggled, this, &NetDialog::look);
    connect(m_reach, &QComboBox::currentIndexChanged, this, &NetDialog::look);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] {
        const auto rows = m_table->selectionModel()->selectedRows();
        if (!rows.isEmpty() && m_reveal) {
            const NetPlace& place = m_places[rows.front().row()];
            m_reveal(place.page, place.item);
        }
    });
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    m_name->selectAll();
    m_name->setFocus();
    look();
}

void NetDialog::type(const QString& name) {
    m_name->setText(name);
    m_later->stop();
    look();
}

QString NetDialog::label() const { return m_isBus ? tr("Rename Bus") : tr("Rename Net"); }

void NetDialog::look() {
    m_later->stop();
    const QString name = m_name->text().trimmed();
    const int number = board::pageAt(m_design.circuit, m_page);
    const bool here = m_here->isChecked(), renames = name != m_was, reaches = m_isLabel && (m_reach->currentIndex() == 1) != m_wasOnPage;
    m_result = m_design;
    const auto kind = m_isBus ? NetPlace::Kind::Bus : m_isLabel ? NetPlace::Kind::Label : NetPlace::Kind::Supply;
    board::Renaming plan;
    if (here && renames) {
        const bool bus = electrical::isBus(name);
        plan.problem = name.isEmpty() ? tr("A name is needed.") : electrical::faultOf(name);
        if (plan.problem.isEmpty() && bus != m_isBus) {
            plan.problem = bus ? tr("%1 is the name of a bus, and this is one net.").arg(name)
                               : tr("A bus needs the names of its signals, such as D[0..7] or I2C{SDA SCL}.");
        }
        board::Page& on = m_result.circuit.pages[number];
        if (plan.problem.isEmpty()) {
            for (Label& l : on.labels) {
                l.text = l.id == m_item ? name : l.text;
            }
            for (electrical::Supply& s : on.supplies) {
                s.name = s.id == m_item ? name : s.name;
            }
            plan.places.append({kind, m_page, m_item, m_was, name});
        }
    } else if (renames) {
        plan = m_isBus ? board::renameBus(m_result, m_page, m_item, name) : board::renameNet(m_result, m_net, name, m_was);
    }
    if (plan.problem.isEmpty() && reaches) {
        for (Label& l : m_result.circuit.pages[number].labels) {
            l.onPage = l.id == m_item ? m_reach->currentIndex() == 1 : l.onPage;
        }
    }
    if (plan.problem.isEmpty()) {
        settle(m_result);
        plan.effect = effectOf(m_design.circuit, m_result.circuit);
    }
    if (plan.places.isEmpty() && plan.problem.isEmpty() && !m_item.isNull()) {
        plan.places.append({kind, m_page, m_item, m_was, m_was});
    }
    m_places = plan.places;
    {
        const QSignalBlocker quiet(m_table);
        m_table->clearSelection();
        m_table->setRowCount(static_cast<int>(m_places.size()));
        for (int i = 0; i < m_places.size(); ++i) {
            const NetPlace& place = m_places[i];
            const board::Page* page = withId(m_design.circuit.pages, place.page);
            const QStringList cells{page ? page->name : QString(), wordFor(place.kind), place.was, place.now};
            for (int k = 0; k < cells.size(); ++k) {
                m_table->setItem(i, k, new QTableWidgetItem(cells[k]));
            }
        }
    }
    QStringList notes = plan.notes;
    if (m_isBus && plan.problem.isEmpty() && !renames) {
        if (const QStringList unused = board::unusedSignals(m_design, m_page, m_item); !unused.isEmpty()) {
            const QString more = unused.size() > 8 ? QStringLiteral(" …") : QString();
            notes << tr("No pin is on %1 yet.").arg(unused.mid(0, 8).join(QStringLiteral(", ")) + more);
        }
    }
    m_effect->setText(plan.problem.isEmpty() ? plan.effect.text() : plan.problem);
    m_effect->setVisible(!m_effect->text().isEmpty());
    m_notes->setText(notes.join(QLatin1Char(' ')));
    m_notes->setVisible(!notes.isEmpty());
    QPushButton* ok = m_buttons->button(QDialogButtonBox::Ok);
    ok->setText(!plan.effect.joined.isEmpty() && renames ? tr("Rename and Join") : renames ? tr("Rename") : tr("OK"));
    ok->setEnabled(plan.problem.isEmpty() && (renames || reaches));
}

// --- supplies -----------------------------------------------------------------------------------------------

QIcon symbolIcon(const electrical::Symbol& symbol, electrical::SymbolStyle style) {
    QPixmap out(48, 48);
    out.fill(Qt::white);
    if (!symbol.units.isEmpty()) {
        const drawing::Box2 box = electrical::boxOf(symbol.units.front(), style).grown(0.4);
        const double scale = 44.0 / std::max({box.width(), box.height(), 1.0});
        QPainter p(&out);
        p.setRenderHint(QPainter::Antialiasing);
        p.translate(24, 24);
        p.scale(scale, -scale);
        p.translate(-(box.x0 + box.x1) / 2, -(box.y0 + box.y1) / 2);
        drawing::PaintOptions options;
        options.minWidth = 2.0 / scale;
        drawing::paint(p, electrical::itemsOf(symbol, 1, style, {}, {}), options);
    }
    return QIcon(out);
}

SupplyDialog::SupplyDialog(const Design& design, QWidget* parent)
    : QDialog(parent), m_design(design), m_symbols(board::supplySymbols(design, board::symbolFolders(board::Libraries::global()))),
      m_table(tableOf({tr("Name"), tr("Symbol")})), m_problem(new QLabel) {
    setWindowTitle(tr("Your Supplies"));
    for (const auto& symbol : m_symbols) {
        m_icons.push_back(symbolIcon(*symbol, design.drafting.symbols));
    }
    auto* layout = new QVBoxLayout(this);
    auto* text = new QLabel(tr("These are offered when a supply (V) or a ground (G) is placed. Symbols of your own are drawn in the Symbol "
                               "Editor with \"Supply symbol\" ticked."));
    text->setWordWrap(true);
    layout->addWidget(text);
    auto* row = new QHBoxLayout;
    layout->addLayout(row, 1);
    row->addWidget(m_table, 1);
    m_table->setIconSize(QSize(24, 24));
    m_table->verticalHeader()->setDefaultSectionSize(30);
    auto* buttons = new QVBoxLayout;
    row->addLayout(buttons);
    const auto button = [&](const QString& name, std::function<void()> run) {
        auto* b = new QPushButton(name);
        b->setAutoDefault(false);
        buttons->addWidget(b);
        connect(b, &QPushButton::clicked, this, std::move(run));
    };
    button(tr("Add"), [this] {
        add({tr("NEW"), QStringLiteral("supply")});
        m_table->setCurrentCell(m_table->rowCount() - 1, 0);
        m_table->editItem(m_table->currentItem());
    });
    button(tr("Remove"), [this] {
        if (m_table->currentRow() >= 0) {
            m_table->removeRow(m_table->currentRow());
        }
    });
    button(tr("Move Up"), [this] { move(-1); });
    button(tr("Move Down"), [this] { move(1); });
    button(tr("Usual Ones"), [this] { fill(board::usualSupplies()); });
    buttons->addStretch();
    m_problem->setStyleSheet(QStringLiteral("color: #9C3B19; font-weight: 600;"));
    m_problem->setWordWrap(true);
    m_problem->hide();
    layout->addWidget(m_problem);
    auto* box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    layout->addWidget(box);
    connect(box, &QDialogButtonBox::accepted, this, &SupplyDialog::accept);
    connect(box, &QDialogButtonBox::rejected, this, &QDialog::reject);
    resize(520, 460);
    fill(board::suppliesOf(Settings::global()));
}

void SupplyDialog::add(const board::SupplyKind& kind) {
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    m_table->setItem(row, 0, new QTableWidgetItem(kind.name));
    auto* box = new QComboBox;
    box->setIconSize(QSize(24, 24));
    for (std::size_t i = 0; i < m_symbols.size(); ++i) {
        box->addItem(m_icons[i], m_symbols[i]->title, m_symbols[i]->name);
    }
    if (box->findData(kind.symbol) < 0) { // of a library that is not there now: the name is kept
        box->addItem(tr("%1 (not found)").arg(kind.symbol), kind.symbol);
    }
    box->setCurrentIndex(box->findData(kind.symbol));
    m_table->setCellWidget(row, 1, box);
}

void SupplyDialog::fill(const QList<board::SupplyKind>& kinds) {
    m_table->setRowCount(0);
    for (const board::SupplyKind& kind : kinds) {
        add(kind);
    }
}

QList<board::SupplyKind> SupplyDialog::kinds() const {
    QList<board::SupplyKind> out;
    for (int i = 0; i < m_table->rowCount(); ++i) {
        out.append({m_table->item(i, 0)->text().trimmed(), qobject_cast<QComboBox*>(m_table->cellWidget(i, 1))->currentData().toString()});
    }
    return out;
}

void SupplyDialog::move(int by) {
    const int row = m_table->currentRow(), to = row + by;
    if (row < 0 || to < 0 || to >= m_table->rowCount()) {
        return;
    }
    QList<board::SupplyKind> all = kinds();
    all.swapItemsAt(row, to);
    fill(all);
    m_table->setCurrentCell(to, 0);
}

void SupplyDialog::accept() {
    m_table->setCurrentItem(nullptr); // what is being typed counts
    try {
        board::keepSupplies(Settings::global(), kinds());
    } catch (const std::runtime_error& e) {
        m_problem->setText(QString::fromUtf8(e.what()));
        m_problem->show();
        return;
    }
    QDialog::accept();
}

} // namespace bl::ui
