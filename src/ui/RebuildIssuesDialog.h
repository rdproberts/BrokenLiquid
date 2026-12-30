#pragma once

#include "doc/PartModel.h"

#include <QDialog>
#include <QUuid>

class QTreeWidget;

namespace bl::ui {

// One feature (or equation) that did not build cleanly.
struct RebuildIssue {
    enum class Kind { Feature, Equation };
    Kind kind = Kind::Feature;
    QUuid feature;   // Feature: the feature (or sketch) to edit
    QString name;    // what the tree calls it, or the equation's target
    QString message; // why
    bool error = false; // false: a warning (built, but needs a look)
    std::optional<gp_Pnt> bend;
    double radius = 0;
};

// The errors first, then the warnings, each in history order.
std::vector<RebuildIssue> rebuildIssues(const doc::PartModel& model);

// Rebuild Issues (PLAN.md 6.9): the features and equations with errors or warnings, and why.
// Double-click (or Edit) closes the list and opens the one picked for editing.
class RebuildIssuesDialog : public QDialog {
    Q_OBJECT
public:
    RebuildIssuesDialog(const doc::PartModel& model, QWidget* parent = nullptr);

    // After exec() returns Accepted: the issue to edit.
    const RebuildIssue* chosen() const { return m_chosen >= 0 ? &m_issues[static_cast<size_t>(m_chosen)] : nullptr; }

private:
    std::vector<RebuildIssue> m_issues;
    QTreeWidget* m_list;
    int m_chosen = -1;
};

} // namespace bl::ui
