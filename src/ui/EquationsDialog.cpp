#include "ui/EquationsDialog.h"

#include "core/Expression.h"
#include "core/Units.h"
#include "doc/Configurations.h"
#include "doc/Equations.h"

#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QSplitter>
#include <QTableWidget>
#include <QVBoxLayout>

namespace bl::ui {
namespace {

enum Column { kName, kExpression, kValue };
constexpr int kNameRole = Qt::UserRole + 1;

QString valueText(const doc::ModelValue& v, const Units& u) {
    switch (v.kind) {
    case doc::ModelValue::Kind::Length: return QString::fromStdString(units::formatLength(v.value, u));
    case doc::ModelValue::Kind::Angle: return QString::fromStdString(units::formatAngle(v.value, u));
    case doc::ModelValue::Kind::Number: return QString::number(v.value);
    case doc::ModelValue::Kind::Count: return QString::number(static_cast<long long>(v.value));
    }
    return {};
}

} // namespace

EquationsDialog::EquationsDialog(const doc::PartModel& model, QWidget* parent)
    : QDialog(parent), m_model(model), m_table(new QTableWidget(0, 3, this)), m_values(new QListWidget(this)),
      m_status(new QLabel(this)), m_remove(new QPushButton(tr("Remove"), this)),
      m_up(new QPushButton(tr("Move Up"), this)), m_down(new QPushButton(tr("Move Down"), this)) {
    setWindowTitle(tr("Equations"));
    setObjectName(QStringLiteral("EquationsDialog"));
    resize(860, 480);
    auto* layout = new QVBoxLayout(this);

    auto* hint = new QLabel(tr("Each row sets a global variable (<i>Width</i> = 40mm) or a value of the part "
                               "(<i>Sketch1.D1</i> = Width / 2). Plain numbers count in the part's units, angles in "
                               "degrees. Functions: sin cos tan sqrt abs min max round, and pi."),
                            this);
    hint->setWordWrap(true);
    layout->addWidget(hint);

    auto* splitter = new QSplitter(this);
    auto* left = new QWidget(splitter);
    auto* leftLayout = new QVBoxLayout(left);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    m_table->setHorizontalHeaderLabels({tr("Name"), tr("Expression"), tr("Value")});
    m_table->horizontalHeader()->setSectionResizeMode(kName, QHeaderView::Interactive);
    m_table->horizontalHeader()->setSectionResizeMode(kExpression, QHeaderView::Stretch);
    m_table->horizontalHeader()->setSectionResizeMode(kValue, QHeaderView::Interactive);
    m_table->setColumnWidth(kName, 150);
    m_table->setColumnWidth(kValue, 150);
    m_table->verticalHeader()->setVisible(false);
    m_table->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_table->setSelectionMode(QAbstractItemView::SingleSelection);
    m_table->setEditTriggers(QAbstractItemView::AllEditTriggers);
    leftLayout->addWidget(m_table, 1);
    auto* rowButtons = new QHBoxLayout;
    auto* add = new QPushButton(tr("Add"), this);
    rowButtons->addWidget(add);
    rowButtons->addWidget(m_remove);
    rowButtons->addWidget(m_up);
    rowButtons->addWidget(m_down);
    rowButtons->addStretch(1);
    leftLayout->addLayout(rowButtons);

    auto* right = new QWidget(splitter);
    auto* rightLayout = new QVBoxLayout(right);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->addWidget(new QLabel(tr("Values in this part (double-click to use one):"), right));
    auto* filter = new QLineEdit(right);
    filter->setPlaceholderText(tr("Filter"));
    filter->setClearButtonEnabled(true);
    rightLayout->addWidget(filter);
    for (const doc::ModelValue& v : doc::modelValues(m_model)) {
        auto* item = new QListWidgetItem(QStringLiteral("%1   %2").arg(v.name, valueText(v, m_model.units)), m_values);
        item->setData(kNameRole, v.name);
    }
    if (m_values->count() == 0) {
        auto* item = new QListWidgetItem(tr("No dimensions or feature values yet."), m_values);
        item->setFlags(Qt::NoItemFlags);
    }
    rightLayout->addWidget(m_values, 1);
    splitter->addWidget(left);
    splitter->addWidget(right);
    splitter->setStretchFactor(0, 3);
    splitter->setStretchFactor(1, 2);
    layout->addWidget(splitter, 1);

    m_status->setWordWrap(true);
    layout->addWidget(m_status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);

    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(add, &QPushButton::clicked, this, [this] {
        addRow({}, {});
        m_table->setCurrentCell(m_table->rowCount() - 1, kName);
        m_table->editItem(m_table->item(m_table->rowCount() - 1, kName));
    });
    connect(m_remove, &QPushButton::clicked, this, [this] {
        if (const int row = m_table->currentRow(); row >= 0) {
            m_table->removeRow(row);
            evaluate();
        }
    });
    connect(m_up, &QPushButton::clicked, this, [this] { moveRow(-1); });
    connect(m_down, &QPushButton::clicked, this, [this] { moveRow(1); });
    connect(m_table, &QTableWidget::itemChanged, this, [this] {
        if (!m_updating) {
            evaluate();
        }
    });
    connect(m_table, &QTableWidget::itemSelectionChanged, this, [this] {
        const int row = m_table->currentRow();
        m_remove->setEnabled(row >= 0);
        m_up->setEnabled(row > 0);
        m_down->setEnabled(row >= 0 && row + 1 < m_table->rowCount());
    });
    connect(m_values, &QListWidget::itemDoubleClicked, this, [this](QListWidgetItem* item) {
        if (const QString name = item->data(kNameRole).toString(); !name.isEmpty()) {
            insertName(name);
        }
    });
    connect(filter, &QLineEdit::textChanged, this, [this](const QString& text) {
        for (int i = 0; i < m_values->count(); ++i) {
            QListWidgetItem* item = m_values->item(i);
            item->setHidden(!text.isEmpty() && !item->text().contains(text, Qt::CaseInsensitive));
        }
    });

    for (const doc::Equation& eq : model.equations) {
        addRow(eq.target, eq.expression);
    }
    m_remove->setEnabled(false);
    m_up->setEnabled(false);
    m_down->setEnabled(false);
    evaluate();
}

std::vector<doc::Equation> EquationsDialog::equations() const {
    std::vector<doc::Equation> out;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        doc::Equation eq;
        eq.target = m_table->item(row, kName)->text().trimmed();
        eq.expression = m_table->item(row, kExpression)->text().trimmed();
        if (!eq.target.isEmpty() || !eq.expression.isEmpty()) {
            out.push_back(eq);
        }
    }
    return out;
}

void EquationsDialog::addEquation(const QString& target, const QString& expression) {
    addRow(target, expression);
    evaluate();
}

void EquationsDialog::addRow(const QString& target, const QString& expression) {
    m_updating = true;
    const int row = m_table->rowCount();
    m_table->insertRow(row);
    m_table->setItem(row, kName, new QTableWidgetItem(target));
    m_table->setItem(row, kExpression, new QTableWidgetItem(expression));
    auto* value = new QTableWidgetItem;
    value->setFlags(Qt::ItemIsEnabled | Qt::ItemIsSelectable);
    m_table->setItem(row, kValue, value);
    m_updating = false;
}

void EquationsDialog::moveRow(int delta) {
    const int row = m_table->currentRow();
    const int to = row + delta;
    if (row < 0 || to < 0 || to >= m_table->rowCount()) {
        return;
    }
    m_updating = true;
    for (int c : {kName, kExpression}) {
        QTableWidgetItem* a = m_table->takeItem(row, c);
        QTableWidgetItem* b = m_table->takeItem(to, c);
        m_table->setItem(row, c, b);
        m_table->setItem(to, c, a);
    }
    m_updating = false;
    m_table->setCurrentCell(to, m_table->currentColumn());
    evaluate();
}

void EquationsDialog::insertName(const QString& name) {
    int row = m_table->currentRow();
    if (row < 0) {
        // No row picked: a new row that sets this value.
        addRow(name, {});
        row = m_table->rowCount() - 1;
        m_table->setCurrentCell(row, kExpression);
        m_table->editItem(m_table->item(row, kExpression));
        evaluate();
        return;
    }
    QTableWidgetItem* target = m_table->item(row, kName);
    if (target->text().trimmed().isEmpty()) {
        target->setText(name);
        return;
    }
    QTableWidgetItem* expression = m_table->item(row, kExpression);
    QString text = expression->text();
    if (!text.isEmpty() && !text.endsWith(QLatin1Char(' '))) {
        text += QLatin1Char(' ');
    }
    const int dot = name.lastIndexOf(QLatin1Char('.'));
    text += dot < 0 ? name
                    : QString::fromStdString(expr::quoteName(name.left(dot).toStdString(), name.mid(dot + 1).toStdString()));
    expression->setText(text);
}

void EquationsDialog::evaluate() {
    doc::PartModel work = m_model;
    work.equations.clear();
    std::vector<int> rows;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        doc::Equation eq;
        eq.target = m_table->item(row, kName)->text();
        eq.expression = m_table->item(row, kExpression)->text();
        if (eq.target.trimmed().isEmpty() && eq.expression.trimmed().isEmpty()) {
            continue;
        }
        work.equations.push_back(eq);
        rows.push_back(row);
    }
    doc::applyEquations(work);
    m_updating = true;
    int errors = 0;
    for (int row = 0; row < m_table->rowCount(); ++row) {
        QTableWidgetItem* value = m_table->item(row, kValue);
        value->setText({});
        value->setToolTip({});
        value->setForeground(palette().color(QPalette::Text));
    }
    for (size_t i = 0; i < rows.size(); ++i) {
        const doc::Equation& eq = work.equations[i];
        QTableWidgetItem* value = m_table->item(rows[i], kValue);
        if (!eq.error.isEmpty()) {
            ++errors;
            value->setText(tr("Error"));
            value->setToolTip(eq.error);
            value->setForeground(QColor(0xc0, 0x39, 0x2b));
        } else {
            value->setText(eq.valueText);
        }
    }
    m_updating = false;
    const QStringList renamed = doc::followRenamedVariables(work, m_model);
    if (const QString why = errors == 0 ? doc::configurationBroken(work, m_model) : QString(); !why.isEmpty()) {
        m_status->setText(tr("A configuration will not work any more: %1").arg(why));
        m_status->setStyleSheet(QStringLiteral("color: #c0392b"));
    } else if (errors == 0) {
        m_status->setText(rows.empty() ? tr("No equations yet: Add one, or double-click a value on the right.")
                       : renamed.isEmpty()
                           ? tr("All equations work out.")
                           : tr("All equations work out. The new name goes into the configurations that use it: %1.")
                                 .arg(renamed.join(QStringLiteral(", "))));
        m_status->setStyleSheet({});
    } else {
        // The first problem in full; the others are in the Value tooltips.
        QString first;
        for (const doc::Equation& eq : work.equations) {
            if (!eq.error.isEmpty()) {
                first = QStringLiteral("%1: %2").arg(eq.target.trimmed().isEmpty() ? tr("(no name)") : eq.target.trimmed(),
                                                      eq.error);
                break;
            }
        }
        m_status->setText(tr("%n equation(s) cannot be worked out and change nothing. %1", nullptr, errors).arg(first));
        m_status->setStyleSheet(QStringLiteral("color: #c0392b"));
    }
}

} // namespace bl::ui
