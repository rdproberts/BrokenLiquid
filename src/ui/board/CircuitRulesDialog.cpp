// What the electrical check looks for, and which kinds of pin may meet.

#include "ui/board/CircuitPanel.h"
#include "ui/electrical/RuleForms.h"

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QPushButton>
#include <QTabWidget>
#include <QVBoxLayout>

namespace bl::ui {

using board::CircuitFault;
using board::CircuitRules;
using board::FindingWeight;

namespace {

class RulesDialog : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(RulesDialog)
public:
    RulesDialog(QWidget* parent, CircuitRules& rules, bool pins) : QDialog(parent) {
        setWindowTitle(tr("Rules of the Electrical Check"));
        QStringList titles;
        for (int i = 0; i < board::kCircuitFaults; ++i) {
            titles << board::titleOf(CircuitFault(i));
        }
        auto* tabs = new QTabWidget(this);
        auto* weights = new WeightForm(titles, [&rules](int i) { return rules.weight(CircuitFault(i)); }, [&rules](int i, FindingWeight weight) { rules.setWeight(CircuitFault(i), weight); });
        tabs->addTab(weights, tr("What to Look For"));
        auto* pairs = new PinPairTable(rules.pairs, tr("May these two be on one net? Click a field to change it. What a pin does is set in its symbol."));
        tabs->addTab(pairs, tr("Which Pins May Meet"));
        tabs->setCurrentIndex(pins ? 1 : 0);
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(tabs, 1);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto* reset = buttons->addButton(tr("As at the Start"), QDialogButtonBox::ResetRole);
        connect(reset, &QPushButton::clicked, this, [&rules, weights, pairs] {
            auto ignored = rules.ignored;
            rules = {};
            rules.ignored = std::move(ignored);
            weights->fill();
            pairs->fill();
        });
        connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(buttons);
        resize(880, 560);
    }
};

} // namespace

bool editCircuitRules(QWidget* parent, CircuitRules& rules, bool pins) {
    CircuitRules next = rules;
    RulesDialog dialog(parent, next, pins);
    if (dialog.exec() != QDialog::Accepted || next == rules) {
        return false;
    }
    rules = std::move(next);
    return true;
}

} // namespace bl::ui
