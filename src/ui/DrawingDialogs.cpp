#include "ui/DrawingDialogs.h"
#include "ui/board/ComponentFiles.h"

#include "core/Paths.h"
#include "drawing/DrawingFile.h"

#include <QComboBox>
#include <QCoreApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRadioButton>
#include <QTableWidget>
#include <QVBoxLayout>

#include <algorithm>
#include <cmath>

namespace bl::ui {

using drawing::DraftingStandard;
using drawing::Paper;

namespace {

bool isAnsi(Paper paper) { return paper >= Paper::AnsiA; }

QString paperText(const drawing::PaperSize& size) {
    return QObject::tr("%1  (%2 × %3 mm)").arg(QString::fromLatin1(size.name)).arg(size.width).arg(size.height);
}

QDialogButtonBox* okCancel(QDialog* dialog) {
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, dialog, &QDialog::reject);
    return buttons;
}

QFileInfoList templates() {
    return QDir(drawingTemplateFolder())
        .entryInfoList({QStringLiteral("*.") + QLatin1String(drawing::kDrawingTemplateExtension)}, QDir::Files, QDir::Name);
}

constexpr const char* kIso = "iso";
constexpr const char* kAnsi = "ansi";

} // namespace

QString drawingTemplateFolder() { return QString::fromStdWString((paths::configDir() / "templates").wstring()); }

void fillScales(QComboBox* box, DraftingStandard standard, std::optional<double> current, const QString& unset) {
    const QSignalBlocker quiet(box);
    box->clear();
    box->setEditable(true);
    box->setInsertPolicy(QComboBox::NoInsert);
    box->lineEdit()->setAccessibleName(QCoreApplication::translate("DrawingDialogs", "Scale"));
    if (!unset.isEmpty()) {
        box->addItem(unset);
    }
    for (double scale : drawing::preferredScales(standard)) {
        box->addItem(drawing::scaleText(scale), scale);
    }
    if (current) {
        box->setEditText(drawing::scaleText(*current));
    } else {
        box->setCurrentIndex(0);
    }
}

std::optional<double> scaleOf(const QComboBox* box) {
    if (box->count() > 0 && !box->itemData(0).isValid() && box->currentText() == box->itemText(0)) {
        return std::nullopt;
    }
    const std::optional<double> scale = drawing::scaleFrom(box->currentText());
    return scale && *scale >= 1e-4 && *scale <= 1e4 ? scale : std::nullopt;
}

// --- New Drawing ------------------------------------------------------------------------------------

NewDrawingDialog::NewDrawingDialog(const std::vector<Model>& models, DraftingStandard standard, QWidget* parent)
    : QDialog(parent), m_model(new QComboBox(this)), m_template(new QComboBox(this)), m_paper(new QComboBox(this)),
      m_auto(new QRadioButton(tr("Auto Drawing: views, sections, dimensions and notes"), this)),
      m_three(new QRadioButton(tr("Front, top and side view"), this)), m_empty(new QRadioButton(tr("Empty sheet"), this)) {
    setWindowTitle(tr("New Drawing"));
    setMinimumWidth(480);
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    layout->addLayout(form);

    for (const Model& m : models) {
        m_model->addItem(m.text, m.file);
        m_model->setItemData(m_model->count() - 1, m.unsaved, Qt::UserRole + 1);
        m_model->setItemData(m_model->count() - 1, m.file.isEmpty() ? tr("Will be saved first") : QDir::toNativeSeparators(m.file),
                             Qt::ToolTipRole);
    }
    m_model->addItem(tr("(none yet)"), QString());
    m_model->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_model->setMinimumContentsLength(30);
    auto* browse = new QPushButton(tr("Browse…"), this);
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString at = m_model->currentData().toString();
        const QString path = QFileDialog::getOpenFileName(this, tr("Part or Assembly"), at.isEmpty() ? QString() : QFileInfo(at).absolutePath(),
                                                          modelFilter());
        if (!path.isEmpty()) {
            m_model->insertItem(0, QFileInfo(path).fileName(), QFileInfo(path).absoluteFilePath());
            m_model->setItemData(0, QDir::toNativeSeparators(path), Qt::ToolTipRole);
            m_model->setCurrentIndex(0);
        }
    });
    auto* row = new QHBoxLayout;
    row->addWidget(m_model, 1);
    row->addWidget(browse);
    form->addRow(tr("Drawing of"), row);

    m_template->addItem(tr("ISO: A sizes, first-angle projection"), QLatin1String(kIso));
    m_template->addItem(tr("ANSI: letter sizes, third-angle projection"), QLatin1String(kAnsi));
    for (const QFileInfo& file : templates()) {
        m_template->addItem(tr("Template: %1").arg(file.completeBaseName()), file.absoluteFilePath());
    }
    m_template->setCurrentIndex(standard == DraftingStandard::Ansi ? 1 : 0);
    auto* other = new QPushButton(tr("Browse…"), this);
    connect(other, &QPushButton::clicked, this, [this] {
        const QString path = QFileDialog::getOpenFileName(this, tr("Drawing Template"), drawingTemplateFolder(),
                                                          tr("Drawing templates (*.bldraw-t);;BrokenLiquid drawings (*.bldraw)"));
        if (!path.isEmpty()) {
            m_template->addItem(tr("Template: %1").arg(QFileInfo(path).completeBaseName()), QFileInfo(path).absoluteFilePath());
            m_template->setCurrentIndex(m_template->count() - 1);
        }
    });
    auto* templateRow = new QHBoxLayout;
    templateRow->addWidget(m_template, 1);
    templateRow->addWidget(other);
    form->addRow(tr("Template"), templateRow);
    form->addRow(tr("Sheet size"), m_paper);

    auto* start = new QGroupBox(tr("Start with"), this);
    auto* startLayout = new QVBoxLayout(start);
    startLayout->addWidget(m_auto);
    startLayout->addWidget(m_three);
    startLayout->addWidget(m_empty);
    m_auto->setChecked(true);
    layout->addWidget(start);
    auto* hint = new QLabel(tr("Everything stays editable: views and dimensions can be moved, changed, added and deleted."), this);
    hint->setObjectName(QStringLiteral("PaneHint"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    layout->addWidget(okCancel(this));

    connect(m_template, &QComboBox::currentIndexChanged, this, &NewDrawingDialog::fillPapers);
    connect(m_model, &QComboBox::currentIndexChanged, this, &NewDrawingDialog::updateChoices);
    fillPapers();
    updateChoices();
}

void NewDrawingDialog::fillPapers() {
    m_paper->clear();
    const QString kind = m_template->currentData().toString();
    const bool own = kind != QLatin1String(kIso) && kind != QLatin1String(kAnsi);
    m_paper->addItem(own ? tr("The template's") : tr("Automatic: the smallest that shows it well"));
    if (!own) {
        for (const drawing::PaperSize& size : drawing::paperSizes()) {
            if (isAnsi(size.paper) == (kind == QLatin1String(kAnsi))) {
                m_paper->addItem(paperText(size), static_cast<int>(size.paper));
            }
        }
    }
    m_paper->setEnabled(!own);
}

void NewDrawingDialog::updateChoices() {
    const bool any = !m_model->currentData().toString().isEmpty() || !m_model->currentData(Qt::UserRole + 1).toUuid().isNull();
    m_auto->setEnabled(any);
    m_three->setEnabled(any);
    if (!any) {
        m_empty->setChecked(true);
    } else if (m_empty->isChecked() && !m_auto->isChecked()) {
        m_auto->setChecked(true);
    }
}

NewDrawingChoice NewDrawingDialog::choice() const {
    NewDrawingChoice c;
    c.model = m_model->currentData().toString();
    c.unsaved = m_model->currentData(Qt::UserRole + 1).toUuid();
    const QString kind = m_template->currentData().toString();
    if (kind == QLatin1String(kAnsi)) {
        c.standard = DraftingStandard::Ansi;
    } else if (kind != QLatin1String(kIso)) {
        c.templateFile = kind;
    }
    if (m_paper->currentData().isValid()) {
        c.paper = static_cast<Paper>(m_paper->currentData().toInt());
    }
    c.start = m_auto->isChecked()    ? NewDrawingChoice::Start::AutoDrawing
              : m_three->isChecked() ? NewDrawingChoice::Start::ThreeViews
                                     : NewDrawingChoice::Start::Empty;
    return c;
}

// --- Sheet Properties -------------------------------------------------------------------------------

SheetPropertiesDialog::SheetPropertiesDialog(const drawing::DrawingModel& model, int sheet, QWidget* parent, bool circuit)
    : QDialog(parent), m_name(new QLineEdit(this)), m_paper(new QComboBox(this)), m_portrait(new QComboBox(this)),
      m_scale(new QComboBox(this)), m_format(new QComboBox(this)), m_standard(new QComboBox(this)),
      m_angle(new QComboBox(this)) {
    const drawing::Sheet& s = model.sheets[static_cast<size_t>(sheet)];
    setWindowTitle(circuit ? tr("Page Properties") : tr("Sheet Properties"));
    setMinimumWidth(420);
    auto* layout = new QVBoxLayout(this);

    auto* page = new QGroupBox(circuit ? tr("This page") : tr("This sheet"), this);
    auto* form = new QFormLayout(page);
    m_name->setText(s.name);
    form->addRow(tr("Name"), m_name);
    for (const drawing::PaperSize& size : drawing::paperSizes()) {
        m_paper->addItem(paperText(size), static_cast<int>(size.paper));
    }
    m_paper->setCurrentIndex(m_paper->findData(static_cast<int>(s.paper)));
    form->addRow(tr("Size"), m_paper);
    m_portrait->addItems({tr("Landscape"), tr("Portrait")});
    m_portrait->setCurrentIndex(s.portrait ? 1 : 0);
    form->addRow(tr("Orientation"), m_portrait);
    fillScales(m_scale, model.standard, s.scale);
    m_scale->setToolTip(tr("For the views without a scale of their own"));
    form->addRow(tr("Scale"), m_scale);
    form->setRowVisible(m_scale, !circuit);
    m_format->addItem(tr("The standard's"), QString());
    if (s.format) {
        m_format->addItem(tr("Its own"), QStringLiteral("own"));
        m_format->setCurrentIndex(1);
    }
    for (const QFileInfo& file : templates()) {
        m_format->addItem(tr("From template: %1").arg(file.completeBaseName()), file.absoluteFilePath());
    }
    form->addRow(tr("Border and title block"), m_format);
    layout->addWidget(page);

    auto* all = new QGroupBox(circuit ? tr("All pages") : tr("The whole drawing"), this);
    auto* allForm = new QFormLayout(all);
    m_standard->addItems({tr("ISO"), tr("ANSI")});
    m_standard->setCurrentIndex(model.standard == DraftingStandard::Ansi ? 1 : 0);
    allForm->addRow(tr("Drafting standard"), m_standard);
    m_angle->addItems({tr("First angle"), tr("Third angle")});
    m_angle->setCurrentIndex(model.firstAngle ? 0 : 1);
    allForm->addRow(tr("Projection"), m_angle);
    allForm->setRowVisible(m_angle, !circuit);
    layout->addWidget(all);
    layout->addWidget(okCancel(this));
}

void SheetPropertiesDialog::apply(drawing::DrawingModel& model, int sheet) const {
    drawing::Sheet& s = model.sheets[static_cast<size_t>(sheet)];
    if (!m_name->text().trimmed().isEmpty()) {
        s.name = m_name->text().trimmed();
    }
    s.paper = static_cast<Paper>(m_paper->currentData().toInt());
    s.portrait = m_portrait->currentIndex() == 1;
    if (const std::optional<double> scale = scaleOf(m_scale)) {
        s.scale = *scale;
    }
    const QString format = m_format->currentData().toString();
    if (format.isEmpty()) {
        s.format.reset();
    } else if (format != QLatin1String("own")) {
        if (const drawing::LoadedDrawing t = drawing::loadDrawing(format); t.ok && !t.model.sheets.empty()) {
            const drawing::Sheet& from = t.model.sheets.front();
            s.format = drawing::formatOf(t.model, from);
            s.paper = from.paper; // it is drawn for that size
            s.portrait = from.portrait;
        }
    }
    model.standard = m_standard->currentIndex() == 1 ? DraftingStandard::Ansi : DraftingStandard::Iso;
    model.firstAngle = m_angle->currentIndex() == 0;
}

// --- Title block ------------------------------------------------------------------------------------

namespace {

// "PartNumber" -> "Part number"
QString fieldLabel(const QString& field) {
    QString out;
    for (const QChar c : field) {
        if (c.isUpper() && !out.isEmpty()) {
            out += QLatin1Char(' ');
            out += c.toLower();
        } else {
            out += c;
        }
    }
    return out;
}

QString keyOf(QString name) { return name.remove(QLatin1Char(' ')).toLower(); }

} // namespace

TitleBlockDialog::TitleBlockDialog(const drawing::DrawingModel& model, const drawing::Sheet& sheet, const QString& fileName,
                                   QWidget* parent, bool circuit)
    : QDialog(parent), m_old(model.properties) {
    setWindowTitle(tr("Edit Title Block"));
    setMinimumWidth(420);
    auto* layout = new QVBoxLayout(this);
    auto* form = new QFormLayout;
    layout->addLayout(form);
    drawing::DrawingModel bare = model; // what the fields show by themselves
    bare.properties.clear();
    for (const QString& field : drawing::titleFields()) {
        if (circuit && field == QLatin1String("Material")) {
            continue;
        }
        auto* edit = new QLineEdit(this);
        for (const doc::CustomProperty& p : m_old) {
            if (keyOf(p.name) == keyOf(field)) {
                edit->setText(p.value);
            }
        }
        edit->setPlaceholderText(drawing::withFields(QLatin1Char('{') + field + QLatin1Char('}'), bare, sheet, fileName));
        form->addRow(fieldLabel(field), edit);
        m_fields.emplace_back(field, edit);
    }
    auto* hint = new QLabel(circuit ? tr("All pages have the same title block. The page's name, size and number and the name of the file "
                                         "fill themselves in.")
                                    : tr("A field left empty shows what the model's own properties say. The rest of the title block "
                                         "(scale, size, sheet number, projection) fills itself in."),
                            this);
    hint->setObjectName(QStringLiteral("PaneHint"));
    hint->setWordWrap(true);
    layout->addWidget(hint);
    layout->addWidget(okCancel(this));
}

std::vector<doc::CustomProperty> TitleBlockDialog::properties() const {
    std::vector<doc::CustomProperty> out = m_old;
    for (const auto& [field, edit] : m_fields) {
        const QString value = edit->text().trimmed();
        const auto same = std::find_if(out.begin(), out.end(),
                                       [&field = field](const doc::CustomProperty& p) { return keyOf(p.name) == keyOf(field); });
        if (value.isEmpty() && same != out.end()) {
            out.erase(same);
        } else if (same != out.end()) {
            same->value = value;
        } else if (!value.isEmpty()) {
            out.push_back({field, value});
        }
    }
    return out;
}

// --- Table ------------------------------------------------------------------------------------------

TableDialog::TableDialog(const std::vector<QStringList>& cells, QWidget* parent) : QDialog(parent), m_table(new QTableWidget(this)) {
    setWindowTitle(tr("Table"));
    resize(560, 320);
    auto* layout = new QVBoxLayout(this);
    qsizetype columns = 1;
    for (const QStringList& row : cells) {
        columns = std::max(columns, row.size());
    }
    m_table->setColumnCount(static_cast<int>(columns));
    m_table->setRowCount(std::max(1, static_cast<int>(cells.size())));
    for (int r = 0; r < static_cast<int>(cells.size()); ++r) {
        for (int c = 0; c < cells[static_cast<size_t>(r)].size(); ++c) {
            m_table->setItem(r, c, new QTableWidgetItem(cells[static_cast<size_t>(r)][c]));
        }
    }
    m_table->horizontalHeader()->hide();
    m_table->horizontalHeader()->setSectionResizeMode(QHeaderView::Stretch);
    m_table->verticalHeader()->setToolTip(tr("The first row is the header"));
    layout->addWidget(m_table);
    auto* row = new QHBoxLayout;
    const auto button = [&](const QString& text, const std::function<void()>& fn) {
        auto* b = new QPushButton(text, this);
        b->setAutoDefault(false);
        connect(b, &QPushButton::clicked, this, fn);
        row->addWidget(b);
    };
    button(tr("Add Row"), [this] { m_table->insertRow(m_table->currentRow() < 0 ? m_table->rowCount() : m_table->currentRow() + 1); });
    button(tr("Add Column"),
           [this] { m_table->insertColumn(m_table->currentColumn() < 0 ? m_table->columnCount() : m_table->currentColumn() + 1); });
    button(tr("Delete Row"), [this] {
        if (m_table->rowCount() > 1 && m_table->currentRow() >= 0) {
            m_table->removeRow(m_table->currentRow());
        }
    });
    button(tr("Delete Column"), [this] {
        if (m_table->columnCount() > 1 && m_table->currentColumn() >= 0) {
            m_table->removeColumn(m_table->currentColumn());
        }
    });
    row->addStretch();
    layout->addLayout(row);
    layout->addWidget(okCancel(this));
}

std::vector<QStringList> TableDialog::cells() const {
    std::vector<QStringList> out;
    for (int r = 0; r < m_table->rowCount(); ++r) {
        QStringList row;
        for (int c = 0; c < m_table->columnCount(); ++c) {
            const QTableWidgetItem* item = m_table->item(r, c);
            row << (item ? item->text() : QString());
        }
        out.push_back(row);
    }
    return out;
}

} // namespace bl::ui
