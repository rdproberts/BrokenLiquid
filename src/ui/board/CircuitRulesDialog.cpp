// What the electrical check looks for, and which kinds of pin may meet.

#include "ui/board/CircuitPanel.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace bl::ui {

using board::CircuitFault;
using board::CircuitRules;
using board::FindingWeight;

namespace {

class RulesDialog : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(RulesDialog)
public:
    RulesDialog(QWidget* parent, CircuitRules& rules) : QDialog(parent), m_rules(rules), m_table(new QTableWidget(electrical::kPinKinds, electrical::kPinKinds)) {
        setWindowTitle(tr("Rules of the Electrical Check"));
        auto* tabs = new QTabWidget(this);
        auto* faults = new QWidget;
        auto* form = new QFormLayout(faults);
        for (int i = 0; i < board::kCircuitFaults; ++i) {
            auto* box = new QComboBox;
            box->addItems({tr("Off"), tr("Warning"), tr("Error")});
            connect(box, &QComboBox::activated, this, [this, i](int weight) { m_rules.setWeight(CircuitFault(i), FindingWeight(weight)); });
            form->addRow(board::titleOf(CircuitFault(i)), box);
            m_weights[i] = box;
        }
        tabs->addTab(faults, tr("What to Look For"));
        auto* pins = new QWidget;
        auto* column = new QVBoxLayout(pins);
        auto* hint = new QLabel(tr("May these two be on one net? Click a field to change it. What a pin does is set in its symbol."));
        hint->setWordWrap(true);
        column->addWidget(hint);
        QStringList names;
        for (int i = 0; i < electrical::kPinKinds; ++i) {
            names << electrical::titleOf(electrical::PinKind(i));
        }
        QStringList narrow = names;
        for (QString& name : narrow) {
            name.replace(QLatin1Char(' '), QLatin1Char('\n'));
        }
        m_table->setHorizontalHeaderLabels(narrow);
        m_table->setVerticalHeaderLabels(names);
        m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        m_table->verticalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        m_table->setEditTriggers(QAbstractItemView::NoEditTriggers);
        m_table->setSelectionMode(QAbstractItemView::NoSelection);
        for (int a = 0; a < electrical::kPinKinds; ++a) {
            for (int b = 0; b < electrical::kPinKinds; ++b) {
                auto* cell = new QTableWidgetItem;
                cell->setTextAlignment(Qt::AlignCenter);
                m_table->setItem(a, b, cell);
            }
        }
        const auto next = [this](int a, int b) {
            const auto one = electrical::PinKind(a), other = electrical::PinKind(b);
            m_rules.setPair(one, other, FindingWeight((int(m_rules.pair(one, other)) + 1) % 3));
            fill();
        };
        connect(m_table, &QTableWidget::cellClicked, this, next);
        column->addWidget(m_table, 1);
        tabs->addTab(pins, tr("Which Pins May Meet"));
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(tabs, 1);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto* reset = buttons->addButton(tr("As at the Start"), QDialogButtonBox::ResetRole);
        connect(reset, &QPushButton::clicked, this, [this] {
            auto ignored = m_rules.ignored;
            m_rules = {};
            m_rules.ignored = std::move(ignored);
            fill();
        });
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(buttons);
        resize(880, 560);
        fill();
    }

    void showPins() { findChild<QTabWidget*>()->setCurrentIndex(1); }

private:
    void fill() {
        for (int i = 0; i < board::kCircuitFaults; ++i) {
            m_weights[i]->setCurrentIndex(int(m_rules.weight(CircuitFault(i))));
        }
        const QString words[]{QString(), tr("Warning"), tr("Error")};
        const QColor colours[]{Qt::transparent, QColor(214, 138, 0, 90), QColor(214, 58, 42, 110)};
        for (int a = 0; a < electrical::kPinKinds; ++a) {
            for (int b = 0; b < electrical::kPinKinds; ++b) {
                const int weight = int(m_rules.pair(electrical::PinKind(a), electrical::PinKind(b)));
                m_table->item(a, b)->setText(words[weight]);
                m_table->item(a, b)->setBackground(colours[weight]);
            }
        }
    }

    CircuitRules& m_rules;
    std::array<QComboBox*, board::kCircuitFaults> m_weights{};
    QTableWidget* m_table;
};

} // namespace

bool editCircuitRules(QWidget* parent, CircuitRules& rules, bool pins) {
    CircuitRules next = rules;
    RulesDialog dialog(parent, next);
    if (pins) {
        dialog.showPins();
    }
    if (dialog.exec() != QDialog::Accepted || next == rules) {
        return false;
    }
    rules = std::move(next);
    return true;
}

} // namespace bl::ui
