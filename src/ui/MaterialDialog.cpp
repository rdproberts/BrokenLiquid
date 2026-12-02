#include "ui/MaterialDialog.h"

#include "core/Paths.h"

#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMap>
#include <QPushButton>
#include <QTreeWidget>
#include <QTreeWidgetItemIterator>
#include <QVBoxLayout>

namespace bl::ui {
namespace {
constexpr int kIndexRole = Qt::UserRole + 1;
} // namespace

MaterialDialog::MaterialDialog(const doc::Material& current, const Units& units, QWidget* parent)
    : QDialog(parent), m_library(doc::materialLibrary()), m_units(units), m_tree(new QTreeWidget(this)),
      m_name(new QLineEdit(this)), m_density(new QDoubleSpinBox(this)), m_note(new QLabel(this)) {
    setWindowTitle(tr("Material"));
    setObjectName(QStringLiteral("MaterialDialog"));
    resize(460, 520);
    auto* layout = new QVBoxLayout(this);

    m_tree->setHeaderLabels({tr("Material"), tr("Density (g/cm³)")});
    m_tree->setRootIsDecorated(true);
    m_tree->setUniformRowHeights(true);
    m_tree->header()->setStretchLastSection(false);
    m_tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    m_tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    QMap<QString, QTreeWidgetItem*> groups;
    for (size_t i = 0; i < m_library.size(); ++i) {
        const doc::MaterialInfo& info = m_library[i];
        QTreeWidgetItem*& group = groups[info.group];
        if (!group) {
            group = new QTreeWidgetItem(m_tree, {info.group});
            group->setFlags(Qt::ItemIsEnabled);
            group->setExpanded(true);
        }
        auto* item = new QTreeWidgetItem(group, {info.name, QString::number(info.density, 'f', 2)});
        item->setData(0, kIndexRole, static_cast<int>(i));
        item->setTextAlignment(1, Qt::AlignRight | Qt::AlignVCenter);
    }
    layout->addWidget(m_tree, 1);

    auto* form = new QFormLayout;
    m_name->setPlaceholderText(tr("Pick one above or type a name"));
    form->addRow(tr("Name"), m_name);
    m_density->setRange(0.0, 30.0);
    m_density->setDecimals(3);
    m_density->setSingleStep(0.01);
    m_density->setSuffix(tr(" g/cm³"));
    form->addRow(tr("Density"), m_density);
    layout->addLayout(form);

    m_note->setWordWrap(true);
    m_note->setObjectName(QStringLiteral("PaneHint"));
    layout->addWidget(m_note);
    auto* hint = new QLabel(
        tr("Your own materials can go in materials.json in the settings folder:\n%1")
            .arg(QString::fromStdWString((paths::configDir() / "materials.json").wstring())),
        this);
    hint->setWordWrap(true);
    hint->setObjectName(QStringLiteral("PaneHint"));
    hint->setTextInteractionFlags(Qt::TextSelectableByMouse);
    layout->addWidget(hint);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    layout->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    QPushButton* ok = buttons->button(QDialogButtonBox::Ok);

    connect(m_tree, &QTreeWidget::itemSelectionChanged, this, &MaterialDialog::libraryPicked);
    connect(m_tree, &QTreeWidget::itemDoubleClicked, this, [this](QTreeWidgetItem* item) {
        if (item->data(0, kIndexRole).isValid()) {
            accept();
        }
    });
    auto refresh = [this, ok] {
        ok->setEnabled(material().isSet() || m_name->text().trimmed().isEmpty());
        updateNote();
    };
    auto edited = [this, refresh] {
        if (!m_updating) {
            m_updating = true;
            m_tree->clearSelection(); // a typed material is a custom one
            m_updating = false;
        }
        refresh();
    };
    connect(m_name, &QLineEdit::textChanged, this, edited);
    connect(m_density, &QDoubleSpinBox::valueChanged, this, edited);

    m_updating = true;
    selectByName(current.name);
    m_name->setText(current.name);
    m_density->setValue(current.isSet() ? current.density : 0.0);
    m_updating = false;
    refresh();
}

doc::Material MaterialDialog::material() const {
    doc::Material m;
    m.name = m_name->text().trimmed();
    m.density = m_density->value();
    if (!m.isSet()) {
        return {};
    }
    return m;
}

void MaterialDialog::selectByName(const QString& name) {
    for (QTreeWidgetItemIterator it(m_tree); *it; ++it) {
        const QVariant index = (*it)->data(0, kIndexRole);
        if (index.isValid() && m_library[static_cast<size_t>(index.toInt())].name == name) {
            m_tree->setCurrentItem(*it);
            m_tree->scrollToItem(*it);
            return;
        }
    }
}

void MaterialDialog::libraryPicked() {
    if (m_updating) {
        return;
    }
    const QList<QTreeWidgetItem*> items = m_tree->selectedItems();
    if (items.isEmpty() || !items.front()->data(0, kIndexRole).isValid()) {
        return;
    }
    const doc::MaterialInfo& info = m_library[static_cast<size_t>(items.front()->data(0, kIndexRole).toInt())];
    m_updating = true;
    m_name->setText(info.name);
    m_density->setValue(info.density);
    m_updating = false;
    updateNote();
}

void MaterialDialog::updateNote() {
    const doc::Material m = material();
    if (m_name->text().trimmed().isEmpty()) {
        m_note->setText(tr("No material: mass properties show volume and area only."));
    } else if (!m.isSet()) {
        m_note->setText(tr("Enter a density above zero."));
    } else if (m_units.system == UnitSystem::Metre || m_units.system == UnitSystem::Inch) {
        m_note->setText(tr("In this part's units: %1").arg(QString::fromStdString(units::formatDensity(m.density, m_units))));
    } else {
        m_note->clear();
    }
}

} // namespace bl::ui
