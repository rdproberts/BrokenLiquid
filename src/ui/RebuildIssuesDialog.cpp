#include "ui/RebuildIssuesDialog.h"
#include "doc/Route.h"

#include "ui/FeatureTreePanel.h"
#include "ui/Icons.h"

#include <QDialogButtonBox>
#include <QHeaderView>
#include <QLabel>
#include <QPushButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace bl::ui {

std::vector<RebuildIssue> rebuildIssues(const doc::PartModel& m) {
    std::vector<RebuildIssue> errors, warnings;
    for (const doc::Feature& f : m.features) {
        if (f.state != doc::FeatureState::Error && f.state != doc::FeatureState::Warning) {
            continue;
        }
        RebuildIssue issue;
        issue.feature = f.id;
        issue.name = f.name;
        if (const doc::SketchFeature* s = f.type == doc::FeatureType::Sketch ? m.sketch(f.id) : nullptr) {
            issue.name = s->name;
        }
        if (f.routed && !f.routed->bends.empty() && f.state == doc::FeatureState::Warning) {
            const auto length = [&](double mm) { return QString::fromStdString(units::formatLength(mm, m.units)); };
            for (const auto& b : f.routed->bends) {
                issue.bend = b.at;
                issue.radius = b.radius;
                issue.message = QObject::tr("Bend radius %1, needs %2. Move a guide farther away.")
                                    .arg(length(b.radius), length(b.required));
                warnings.push_back(issue);
            }
            continue;
        }
        issue.message = f.message;
        issue.error = f.state == doc::FeatureState::Error;
        (issue.error ? errors : warnings).push_back(std::move(issue));
    }
    for (const doc::Equation& eq : m.equations) {
        if (!eq.error.isEmpty()) {
            RebuildIssue issue;
            issue.kind = RebuildIssue::Kind::Equation;
            issue.name = eq.target + QStringLiteral(" = ") + eq.expression;
            issue.message = eq.error;
            issue.error = true;
            errors.push_back(std::move(issue));
        }
    }
    errors.insert(errors.end(), std::make_move_iterator(warnings.begin()), std::make_move_iterator(warnings.end()));
    return errors;
}

RebuildIssuesDialog::RebuildIssuesDialog(const doc::PartModel& model, QWidget* parent)
    : QDialog(parent), m_issues(rebuildIssues(model)), m_list(new QTreeWidget) {
    setWindowTitle(tr("Rebuild Issues"));
    resize(640, 320);
    auto* layout = new QVBoxLayout(this);
    int errors = 0;
    for (const RebuildIssue& issue : m_issues) {
        errors += issue.error ? 1 : 0;
    }
    const int warnings = static_cast<int>(m_issues.size()) - errors;
    QString counts = errors > 0 && warnings > 0 ? tr("%1 and %2").arg(tr("%n error(s)", nullptr, errors),
                                                                        tr("%n warning(s)", nullptr, warnings))
                     : errors > 0                 ? tr("%n error(s)", nullptr, errors)
                                                  : tr("%n warning(s)", nullptr, warnings);
    auto* summary = new QLabel(m_issues.empty() ? tr("Every feature built without a problem.")
                                                : tr("%1. Double-click one to open it.").arg(counts));
    summary->setWordWrap(true);
    layout->addWidget(summary);

    m_list->setColumnCount(3);
    m_list->setHeaderLabels({tr("Feature"), tr("Kind"), tr("Problem")});
    m_list->setRootIsDecorated(false);
    m_list->setUniformRowHeights(false);
    m_list->setWordWrap(true);
    m_list->header()->setStretchLastSection(true);
    for (const RebuildIssue& issue : m_issues) {
        auto* item = new QTreeWidgetItem(m_list);
        item->setText(0, issue.name);
        item->setText(1, issue.error ? tr("Error") : tr("Warning"));
        item->setText(2, issue.message);
        item->setToolTip(2, issue.message);
        const QColor color = issue.error ? QColor(0xD0, 0x30, 0x30) : QColor(0xD0, 0x8A, 0x10);
        item->setForeground(1, color);
        if (issue.kind == RebuildIssue::Kind::Equation) {
            item->setIcon(0, icon(QStringLiteral("equations")));
        } else if (const doc::Feature* f = model.feature(issue.feature)) {
            item->setIcon(0, icon(featureIconName(*f)));
        }
    }
    m_list->resizeColumnToContents(0);
    m_list->resizeColumnToContents(1);
    layout->addWidget(m_list, 1);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    QPushButton* edit = buttons->addButton(tr("Edit"), QDialogButtonBox::AcceptRole);
    edit->setEnabled(false);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_list, &QTreeWidget::currentItemChanged, this, [this, edit](QTreeWidgetItem* item) {
        m_chosen = item ? m_list->indexOfTopLevelItem(item) : -1;
        edit->setEnabled(m_chosen >= 0);
        edit->setText(chosen() && chosen()->bend ? tr("Go to") : tr("Edit"));
    });
    connect(edit, &QPushButton::clicked, this, [this] {
        if (m_chosen >= 0) {
            accept();
        }
    });
    connect(m_list, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        m_chosen = m_list->indexOfTopLevelItem(item);
        accept();
    });
    if (!m_issues.empty()) {
        m_list->setCurrentItem(m_list->topLevelItem(0));
    }
}

} // namespace bl::ui
