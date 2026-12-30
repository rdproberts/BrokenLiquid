#include "ui/board/ComponentDialog.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QVBoxLayout>

namespace bl::ui {

using board::Component;

ComponentDialog::ComponentDialog(const board::Design& design, const Component& component, const QString& field, QWidget* parent)
    : QDialog(parent), m_name(new QLineEdit(component.reference, this)),
      m_value(new QLineEdit(component.value, this)), m_number(new QLineEdit(component.partNumber, this)), m_footprint(new QComboBox(this)),
      m_leftOut(new QCheckBox(tr("Leave it off the finished board"), this)),
      m_locked(new QCheckBox(tr("Keep it when numbering again"), this)), m_problem(new QLabel(this)),
      m_buttons(new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this)) {
    setWindowTitle(tr("Edit %1").arg(component.reference));
    setMinimumWidth(380);
    for (const Component& c : design.circuit.components) {
        if (c.id != component.id) {
            m_taken << c.reference;
        }
    }
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    layout->addLayout(form);
    if (const auto part = design.parts.value(component.part)) {
        auto* about = new QLabel(part->description.isEmpty() ? part->name : QStringLiteral("%1: %2").arg(part->name, part->description), this);
        about->setWordWrap(true);
        about->setTextFormat(Qt::PlainText);
        form->addRow(tr("Component"), about);
        for (const board::FootprintChoice& c : part->footprints) {
            m_footprint->addItem(c.footprint);
        }
    } else {
        m_footprint->addItem({});
        m_footprint->addItems(design.footprints.keys());
    }
    if (m_footprint->findText(component.footprint) < 0) {
        m_footprint->addItem(component.footprint);
    }
    m_footprint->setCurrentText(component.footprint);
    m_footprint->setEnabled(m_footprint->count() > 1);
    m_leftOut->setChecked(component.doNotFit);
    m_locked->setChecked(component.locked);
    form->addRow(tr("Reference"), m_name);
    form->addRow({}, m_locked);
    form->addRow(tr("Value"), m_value);
    form->addRow(tr("Part number"), m_number);
    form->addRow(tr("Footprint"), m_footprint);
    for (const board::Field& f : component.fields) {
        auto* edit = new QLineEdit(f.value, this);
        form->addRow(f.name, edit);
        m_fields.emplace_back(f.name, edit);
    }
    form->addRow({}, m_leftOut);
    m_problem->setObjectName(QStringLiteral("PaneHint"));
    m_problem->setWordWrap(true);
    layout->addWidget(m_problem);
    layout->addWidget(m_buttons);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_name, &QLineEdit::textChanged, this, &ComponentDialog::check);
    QLineEdit* first = field == QLatin1String("reference") ? m_name : m_value;
    for (const auto& [name, edit] : m_fields) {
        first = name == field ? edit : first;
    }
    first->setFocus();
    first->selectAll();
    check();
}

void ComponentDialog::check() {
    const QString name = m_name->text().trimmed();
    const QString problem = name.isEmpty()           ? tr("It needs a reference.")
                            : m_taken.contains(name, Qt::CaseInsensitive) ? tr("Another component is called %1 too. Both are shown in red until one has another name.").arg(name)
                                                     : QString();
    m_problem->setText(problem);
    m_problem->setVisible(!problem.isEmpty());
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(!name.isEmpty());
}

void ComponentDialog::apply(Component& component) const {
    component.reference = m_name->text().trimmed();
    component.value = m_value->text().trimmed();
    component.partNumber = m_number->text().trimmed();
    component.footprint = m_footprint->currentText();
    component.doNotFit = m_leftOut->isChecked();
    component.locked = m_locked->isChecked();
    for (std::size_t i = 0; i < m_fields.size(); ++i) {
        component.fields[static_cast<qsizetype>(i)].value = m_fields[i].second->text().trimmed();
    }
}

} // namespace bl::ui
