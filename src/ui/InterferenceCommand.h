#pragma once

#include "assembly/Interference.h"
#include "ui/InteractiveCommand.h"

class QCheckBox;
class QLabel;
class QTreeWidget;

namespace bl::ui {

// Interference Detection (PLAN.md 6.8): finds where components run into each other, lists the pairs by
// volume and shows the shared volumes in red (the one picked in the list alone). With components
// selected first, only those are compared. Screws in tapped holes (threaded fits) are left out unless
// asked for. A tool window: it changes nothing.
class InterferenceCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit InterferenceCommand(CommandHost& host) : InteractiveCommand(host) {}

    QString id() const override { return QStringLiteral("assembly.interference"); }
    QString title() const override { return tr("Interference Detection"); }
    QString iconName() const override { return QStringLiteral("interference"); }
    bool confirms() const override { return false; }

    void start() override;
    void unitsChanged() override;

    const assembly::InterferenceResult& result() const { return m_result; } // for the smoke test

private:
    void calculate();
    void list();
    void show();

    QList<QUuid> m_components; // none: all that are shown
    assembly::InterferenceResult m_result;
    std::vector<assembly::Interference> m_shown; // found, and the threaded fits when they are included
    QLabel* m_summary = nullptr;
    QCheckBox* m_threaded = nullptr;
    QTreeWidget* m_list = nullptr;
};

} // namespace bl::ui
