#include "ui/board/CircuitPanel.h"

#include "board/BoardDocument.h"

#include <QPushButton>
#include <QTimer>
#include <QToolButton>

#include <algorithm>

namespace bl::ui {

CircuitPanel::CircuitPanel(board::BoardDocument* document, QWidget* parent)
    : FindingsPanel(QStringLiteral("CircuitPanel"), parent), m_document(document), m_mark(addButton(tr("Mark as Not Connected"))), m_wait(new QTimer(this)) {
    setNothing(tr("The circuit has none of the faults that are looked for."));
    const QToolButton* rules = addTool(tr("Rules…"), tr("Choose what is looked for, and which pins may meet"));
    m_mark->hide();
    m_wait->setSingleShot(true);
    m_wait->setInterval(0);
    connect(m_wait, &QTimer::timeout, this, &CircuitPanel::refresh);
    connect(document, &doc::DocumentBase::modelChanged, this, [this] {
        if (isVisible()) {
            m_wait->start();
        }
    });
    connect(this, &FindingsPanel::picked, this, [this](int row) {
        if (row < m_found.size() && !m_found.at(row).page.isNull()) {
            emit wanted(m_found.at(row).page, m_found.at(row).item);
        }
    });
    connect(this, &FindingsPanel::chosenChanged, this, [this] {
        m_mark->setVisible(std::ranges::any_of(selected(), [this](int row) {
            const board::CircuitFinding f = m_found.value(row);
            return f.net.isNull() && (f.fault == board::CircuitFault::PinOpen || f.fault == board::CircuitFault::InputOpen);
        }));
    });
    connect(this, &FindingsPanel::ignoreAsked, this, [this](const QStringList& keys, const QString& reason) {
        if (!m_document) {
            return;
        }
        m_document->transact(reason.isEmpty() ? tr("Count Again") : tr("Ignore"), [&](board::Design& design) {
            bool any = false;
            for (const QString& key : keys) {
                any |= board::ignoreFinding(design, key, reason);
            }
            return any;
        });
    });
    connect(m_mark, &QPushButton::clicked, this, &CircuitPanel::mark);
    connect(rules, &QToolButton::clicked, this, &CircuitPanel::editRules);
}

void CircuitPanel::showEvent(QShowEvent* event) {
    FindingsPanel::showEvent(event);
    m_wait->start();
}

void CircuitPanel::refresh() {
    m_wait->stop();
    if (!m_document) {
        return;
    }
    m_found = m_document->circuitFindings();
    QList<FindingRow> rows;
    rows.reserve(m_found.size());
    for (const board::CircuitFinding& f : std::as_const(m_found)) {
        rows << FindingRow{int(f.fault), board::titleOf(f.fault), f.key, f.text, f.help, f.weight == board::FindingWeight::Error, f.ignored};
    }
    list(std::move(rows), board::summaryOf(m_found));
}

void CircuitPanel::select(board::CircuitFault fault) {
    refresh();
    choose(int(fault));
}

void CircuitPanel::mark() {
    if (m_document) {
        m_document->transact(tr("Not Connected"), [&](board::Design& design) {
            bool any = false;
            for (const int row : selected()) {
                any |= board::markOpen(design, m_found.at(row));
            }
            return any;
        });
    }
}

void CircuitPanel::editRules() {
    if (!m_document) {
        return;
    }
    board::CircuitRules rules = m_document->design().circuitRules;
    if (editCircuitRules(this, rules)) {
        m_document->transact(tr("Rules of the Check"), [&](board::Design& design) {
            design.circuitRules = rules;
            return true;
        });
    }
}

} // namespace bl::ui
