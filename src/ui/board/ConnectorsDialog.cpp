#include "ui/board/ConnectorsDialog.h"

#include "core/NameOrder.h"
#include "doc/BoardConnectors.h"
#include "render/OcctViewer.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QSet>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {
namespace {

using doc::BoardWay;
enum Column { Reference, Footprint, Pins, Out, kColumns };
constexpr int kSides = 10; // in the list of choices: this and the side

// As seen from above, as the layout shows it.
QString sideName(int side) {
    const QString names[]{ConnectorsDialog::tr("To the right (+X)"), ConnectorsDialog::tr("Upwards in the layout (+Y)"), ConnectorsDialog::tr("To the left (−X)"),
                          ConnectorsDialog::tr("Downwards in the layout (−Y)")};
    return names[side];
}

} // namespace

ConnectorsDialog::ConnectorsDialog(const doc::BoardShape& board, const QUuid& feature, render::OcctViewer& viewer, QWidget* parent)
    : QDialog(parent), m_board(board), m_feature(feature), m_viewer(viewer), m_table(new QTableWidget(0, kColumns)), m_all(new QCheckBox(tr("Show all parts"))),
      m_way(new QComboBox), m_hint(new QLabel) {
    setWindowTitle(tr("Board Connectors"));
    resize(560, 460);
    auto* intro = new QLabel(tr("Cables and wiring projects find these parts as connectors, with the signals of the board. Arrows show which way their wires leave."));
    intro->setWordWrap(true);
    m_table->setHorizontalHeaderLabels({tr("Part"), tr("Footprint"), tr("Pins"), tr("Wires leave")});
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::ExtendedSelection);
    m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_table->verticalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(Footprint, QHeaderView::Stretch);
    m_way->addItem(tr("As worked out"), -1);
    m_way->addItem(tr("No connector"), static_cast<int>(BoardWay::No));
    m_way->addItem(tr("Away from the board"), static_cast<int>(BoardWay::Up));
    for (int side = 0; side < 4; ++side) {
        m_way->addItem(sideName(side), kSides + side);
    }
    m_hint->setWordWrap(true);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto* form = new QFormLayout;
    form->addRow(tr("Selected parts"), m_way);
    auto* layout = new QVBoxLayout(this);
    layout->addWidget(intro);
    layout->addWidget(m_table, 1);
    layout->addWidget(m_all);
    layout->addLayout(form);
    layout->addWidget(m_hint);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_all, &QCheckBox::toggled, this, &ConnectorsDialog::list);
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] { showChoice(), mark(); });
    connect(m_way, &QComboBox::activated, this, &ConnectorsDialog::choose);
    list();
    m_table->setFocus();
}

ConnectorsDialog::~ConnectorsDialog() {
    clearMarks();
    m_viewer.redraw();
}

void ConnectorsDialog::list() {
    QSet<QString> picked;
    for (const QTableWidgetItem* item : m_table->selectedItems()) {
        picked.insert(item->data(Qt::UserRole).toString());
    }
    std::vector<const doc::BoardShape::Placement*> parts;
    for (const auto& part : m_board.placements) {
        // One that was taken out stays in sight, so that it can be put back.
        if (m_all->isChecked() || doc::wayOf(m_board, part) || m_board.connectors.contains(part.identity())) {
            parts.push_back(&part);
        }
    }
    std::ranges::stable_sort(parts, [](const auto* a, const auto* b) {
        return compareNames(QString::fromStdString(a->reference), QString::fromStdString(b->reference)) < 0;
    });
    const QSignalBlocker block(m_table);
    m_table->setRowCount(static_cast<int>(parts.size()));
    for (int row = 0; row < m_table->rowCount(); ++row) {
        const auto& part = *parts[static_cast<std::size_t>(row)];
        const auto way = doc::wayOf(m_board, part);
        const QString out = !way ? tr("No connector") : *way == BoardWay::Up ? tr("Away from the board") : sideName(doc::sideOf(part, *way));
        const QString cells[]{QString::fromStdString(part.reference), QString::fromStdString(part.kind), QString::number(part.pins.size()),
                              m_board.connectors.contains(part.identity()) ? tr("%1, as you said").arg(out) : out};
        for (int column = 0; column < kColumns; ++column) {
            auto* item = new QTableWidgetItem(cells[column]);
            item->setData(Qt::UserRole, QString::fromStdString(part.identity()));
            item->setToolTip(cells[column]);
            m_table->setItem(row, column, item);
            item->setSelected(picked.contains(item->data(Qt::UserRole).toString()));
        }
    }
    m_table->resizeColumnToContents(Reference);
    m_table->resizeColumnToContents(Pins);
    m_table->resizeColumnToContents(Out);
    if (picked.isEmpty() && m_table->rowCount() > 0) {
        m_table->selectRow(0);
    }
    m_hint->setText(m_table->rowCount() == 0 ? tr("No connectors were found. Show all parts and choose those that are.") : QString());
    m_hint->setVisible(!m_hint->text().isEmpty());
    showChoice();
    mark();
}

void ConnectorsDialog::showChoice() {
    std::optional<int> shown;
    bool same = true;
    for (const QModelIndex& row : m_table->selectionModel()->selectedRows()) {
        const auto said = m_board.connectors.find(row.data(Qt::UserRole).toString().toStdString());
        int value = -1;
        if (said != m_board.connectors.end() && said->second != BoardWay::Yes) {
            value = static_cast<int>(said->second);
            if (said->second >= BoardWay::Right) {
                const auto part = std::ranges::find(m_board.placements, said->first, &doc::BoardShape::Placement::identity);
                value = kSides + doc::sideOf(*part, said->second);
            }
        }
        same = same && shown.value_or(value) == value;
        shown = value;
    }
    m_way->setEnabled(shown.has_value());
    m_way->setCurrentIndex(shown && same ? m_way->findData(*shown) : -1);
}

void ConnectorsDialog::choose() {
    const int value = m_way->currentData().toInt();
    for (const QModelIndex& row : m_table->selectionModel()->selectedRows()) {
        const std::string key = row.data(Qt::UserRole).toString().toStdString();
        const auto part = std::ranges::find(m_board.placements, key, &doc::BoardShape::Placement::identity);
        if (value < 0) {
            m_board.connectors.erase(key);
        } else {
            m_board.connectors[key] = value >= kSides ? doc::wayTo(*part, value - kSides) : static_cast<BoardWay>(value);
        }
    }
    list();
}

void ConnectorsDialog::clearMarks() {
    for (const auto& mark : m_marks) {
        m_viewer.remove(mark);
    }
    m_marks.clear();
}

void ConnectorsDialog::mark() {
    clearMarks();
    QSet<QUuid> picked;
    for (const QModelIndex& row : m_table->selectionModel()->selectedRows()) {
        picked.insert(doc::boardPartId(m_feature, row.data(Qt::UserRole).toString().toStdString()));
    }
    Bnd_Box around;
    for (const auto& edge : m_board.outline) {
        around.Add(gp_Pnt(planar::toMm(edge.start.x), planar::toMm(edge.start.y), 0.0));
    }
    const Quantity_Color strong(0.96, 0.45, 0.06, Quantity_TOC_sRGB);
    for (const auto& point : doc::boardConnections(m_board, m_feature)) {
        const bool isPicked = picked.contains(point.part);
        m_marks.push_back(new ConnectionMarker(point, around, isPicked ? strong : ConnectionMarker::standardColor(), isPicked));
        m_viewer.showOverlay(m_marks.back(), true, false);
    }
    m_viewer.redraw();
}

} // namespace bl::ui
