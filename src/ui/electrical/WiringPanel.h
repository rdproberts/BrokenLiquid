#pragma once

// What the check of a wiring project finds, beside its tables and its diagram. It follows every edit while it is shown.

#include "electrical/WiringCheck.h"
#include "ui/electrical/FindingsPanel.h"

#include <QPointer>

#include <functional>

class QTimer;

namespace bl::ui {

class WiringPanel : public FindingsPanel {
    Q_OBJECT
public:
    WiringPanel(electrical::WiringDocument& document, QWidget* parent);

    // What the parts around the wires say. Asked for before each look, as they may have been changed in other tabs.
    void setFit(std::function<electrical::WiringFit(const electrical::Project&)> fit) { m_fit = std::move(fit); }
    void refresh(); // at once; otherwise it waits until the edit is done
    void select(electrical::WiringFault fault); // the first of that sort, as a click on it does

signals:
    void wanted(const electrical::WiringFinding& finding);      // somebody wants to see it
    void solidWanted(const electrical::WiringFinding& finding); // in the assembly

private:
    void showEvent(QShowEvent* event) override;
    void editRules();

    QPointer<electrical::WiringDocument> m_document;
    std::function<electrical::WiringFit(const electrical::Project&)> m_fit;
    QList<electrical::WiringFinding> m_found; // in the order of the rows
    QPushButton* m_solid;
    QTimer* m_wait;
};

// How much each thing weighs, which pins may be joined, and what names of signals mean. True: something was changed.
enum class WiringRulesTab { Weights, Names, Pins };
bool editWiringRules(QWidget* parent, electrical::WiringRules& rules, WiringRulesTab tab = WiringRulesTab::Weights);

} // namespace bl::ui
