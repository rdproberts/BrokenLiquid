#include "ui/electrical/WiringPanel.h"

#include "electrical/WiringDocument.h"
#include "ui/electrical/RuleForms.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTabWidget>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>

#include <algorithm>

namespace bl::ui {

using namespace electrical;

WiringPanel::WiringPanel(WiringDocument& document, QWidget* parent)
    : FindingsPanel(QStringLiteral("WiringPanel"), parent), m_document(&document), m_solid(addButton(tr("Show in 3D"))), m_wait(new QTimer(this)) {
    setNothing(tr("The wiring has none of the faults that are looked for."));
    const QToolButton* rules = addTool(tr("Rules…"), tr("Choose what is looked for, which pins may be joined and what names of signals mean"));
    m_solid->setToolTip(tr("Mark its wires in the linked assembly"));
    m_solid->hide();
    m_wait->setSingleShot(true);
    m_wait->setInterval(0);
    connect(m_wait, &QTimer::timeout, this, &WiringPanel::refresh);
    const auto later = [this] {
        if (isVisible()) {
            m_wait->start();
        }
    };
    connect(&document, &doc::DocumentBase::modelChanged, this, later);
    connect(&document, &WiringDocument::boardsChanged, this, later);
    connect(this, &FindingsPanel::picked, this, [this](int row) {
        if (row < m_found.size()) {
            emit wanted(m_found.at(row));
        }
    });
    connect(this, &FindingsPanel::chosenChanged, this, [this] {
        const QList<int> chosen = selected();
        m_solid->setVisible(m_document && !m_document->project().assembly.id.isNull() && chosen.size() == 1 && !m_found.value(chosen.front()).wires.isEmpty());
    });
    connect(m_solid, &QPushButton::clicked, this, [this] {
        if (const QList<int> chosen = selected(); chosen.size() == 1) {
            emit solidWanted(m_found.value(chosen.front()));
        }
    });
    connect(this, &FindingsPanel::ignoreAsked, this, [this](const QStringList& keys, const QString& reason) {
        if (!m_document) {
            return;
        }
        m_document->transact(reason.isEmpty() ? tr("Count Again") : tr("Ignore"), [&](Project& p) {
            bool any = false;
            for (const QString& key : keys) {
                any |= ignoreFinding(p.rules.ignored, key, reason);
            }
            return any;
        });
    });
    connect(rules, &QToolButton::clicked, this, &WiringPanel::editRules);
}

void WiringPanel::showEvent(QShowEvent* event) {
    FindingsPanel::showEvent(event);
    m_wait->start();
}

void WiringPanel::refresh() {
    m_wait->stop();
    if (!m_document) {
        return;
    }
    m_found = wiringFindings(*m_document, m_fit ? m_fit(m_document->project()) : WiringFit{});
    QList<FindingRow> rows;
    rows.reserve(m_found.size());
    for (const WiringFinding& f : std::as_const(m_found)) {
        rows << FindingRow{int(f.fault), titleOf(f.fault), f.key, f.text, f.help, f.weight == FindingWeight::Error, f.ignored};
    }
    list(std::move(rows), summaryOf(m_found));
}

void WiringPanel::select(WiringFault fault) {
    refresh();
    choose(int(fault));
}

void WiringPanel::editRules() {
    if (!m_document) {
        return;
    }
    WiringRules rules = m_document->project().rules;
    if (editWiringRules(this, rules)) {
        m_document->transact(tr("Rules of the Check"), [&](Project& p) {
            p.rules = rules;
            return true;
        });
    }
}

namespace {

class RulesDialog : public QDialog {
    Q_DECLARE_TR_FUNCTIONS(WiringRulesDialog)
public:
    RulesDialog(QWidget* parent, WiringRules& rules, WiringRulesTab tab) : QDialog(parent), m_rules(rules), m_words(new QTableWidget(0, 2)) {
        setWindowTitle(tr("Rules of the Wiring Check"));
        QStringList titles;
        for (int i = 0; i < kWiringFaults; ++i) {
            titles << titleOf(WiringFault(i));
        }
        auto* tabs = new QTabWidget;
        auto* weights = new WeightForm(titles, [this](int i) { return m_rules.weight(WiringFault(i)); }, [this](int i, FindingWeight w) { m_rules.setWeight(WiringFault(i), w); });
        tabs->addTab(weights, tr("What to Look For"));
        tabs->addTab(names(), tr("Names of Signals"));
        auto* pairs = new PinPairTable(m_rules.pairs, tr("May these two be joined? Click a field to change it. What a pin does is set with the device. Where it is not said, the name of the signal counts."));
        tabs->addTab(pairs, tr("Which Pins May Meet"));
        tabs->setCurrentIndex(int(tab));
        auto* layout = new QVBoxLayout(this);
        layout->addWidget(tabs, 1);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        auto* reset = buttons->addButton(tr("As at the Start"), QDialogButtonBox::ResetRole);
        connect(reset, &QPushButton::clicked, this, [=, this] {
            auto ignored = m_rules.ignored;
            m_rules = {};
            m_rules.ignored = std::move(ignored);
            weights->fill();
            pairs->fill();
            fillWords();
        });
        connect(buttons, &QDialogButtonBox::accepted, this, [this] {
            takeWords();
            accept();
        });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        layout->addWidget(buttons);
        resize(880, 560);
    }

private:
    QWidget* names() {
        auto* page = new QWidget;
        auto* column = new QVBoxLayout(page);
        auto* hint = new QLabel(tr("A name is taken apart into words: SENSOR_5V is SENSOR and 5V. # stands for a number, and a number behind a word is left out. "
                                   "\"None of these\" takes the meaning from the whole name, so that GND_DETECT is no ground."));
        hint->setWordWrap(true);
        column->addWidget(hint);
        m_words->setHorizontalHeaderLabels({tr("Word"), tr("Means")});
        m_words->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
        m_words->verticalHeader()->hide();
        column->addWidget(m_words, 1);
        auto* row = new QHBoxLayout;
        auto* add = new QPushButton(tr("Add Word"));
        auto* remove = new QPushButton(tr("Remove"));
        connect(add, &QPushButton::clicked, this, [this] {
            addWord({}, SignalMeaning::Supply);
            m_words->setCurrentCell(m_words->rowCount() - 1, 0);
            m_words->editItem(m_words->currentItem());
        });
        connect(remove, &QPushButton::clicked, this, [this] {
            if (m_words->currentRow() >= 0) {
                m_words->removeRow(m_words->currentRow());
            }
        });
        row->addWidget(add);
        row->addWidget(remove);
        row->addStretch(1);
        column->addLayout(row);
        fillWords();
        return page;
    }
    void addWord(const QString& word, SignalMeaning meaning) {
        const int row = m_words->rowCount();
        m_words->insertRow(row);
        m_words->setItem(row, 0, new QTableWidgetItem(word));
        auto* box = new QComboBox;
        for (int i = 0; i < kSignalMeanings; ++i) {
            box->addItem(titleOf(SignalMeaning(i)));
        }
        box->setCurrentIndex(int(meaning));
        m_words->setCellWidget(row, 1, box);
    }
    void fillWords() {
        m_words->setRowCount(0);
        for (const SignalMeaning meaning : {SignalMeaning::Ground, SignalMeaning::Supply, SignalMeaning::Sends, SignalMeaning::Receives, SignalMeaning::Nothing}) {
            for (const auto& [word, means] : m_rules.words.asKeyValueRange()) {
                if (means == meaning) {
                    addWord(word, means);
                }
            }
        }
    }
    void takeWords() {
        m_rules.words.clear();
        for (int row = 0; row < m_words->rowCount(); ++row) {
            if (const QString word = m_words->item(row, 0)->text().trimmed().toUpper(); !word.isEmpty()) {
                m_rules.words.insert(word, SignalMeaning(static_cast<QComboBox*>(m_words->cellWidget(row, 1))->currentIndex()));
            }
        }
    }

    WiringRules& m_rules;
    QTableWidget* m_words;
};

} // namespace

bool editWiringRules(QWidget* parent, WiringRules& rules, WiringRulesTab tab) {
    WiringRules next = rules;
    RulesDialog dialog(parent, next, tab);
    if (dialog.exec() != QDialog::Accepted || next == rules) {
        return false;
    }
    rules = std::move(next);
    return true;
}

} // namespace bl::ui
