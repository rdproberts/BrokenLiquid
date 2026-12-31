#include "ui/electrical/ReportPanel.h"

#include "assembly/AssemblyRebuild.h"
#include "drawing/Output.h"
#include "electrical/Reports.h"
#include "electrical/WiringDocument.h"
#include "ui/DocumentView.h"

#include <QAbstractTableModel>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QPushButton>
#include <QScrollArea>
#include <QSpinBox>
#include <QStackedWidget>
#include <QTableView>
#include <QTimer>
#include <QVBoxLayout>

namespace bl::ui {
namespace {
using namespace electrical;

class ReportTable : public QAbstractTableModel {
public:
    using QAbstractTableModel::QAbstractTableModel;
    ReportRows rows;
    int rowCount(const QModelIndex& = {}) const override { return rows.empty() ? 0 : int(rows.size()) - 1; }
    int columnCount(const QModelIndex& = {}) const override {
        return rows.empty() ? 0 : int(rows.front().size());
    }
    QVariant data(const QModelIndex& i, int role) const override {
        if (!i.isValid() || role != Qt::DisplayRole)
            return {};
        return rows[i.row() + 1].at(i.column());
    }
    QVariant headerData(int i, Qt::Orientation orientation, int role) const override {
        if (orientation == Qt::Horizontal && role == Qt::DisplayRole && !rows.empty())
            return rows.front().value(i);
        return QAbstractTableModel::headerData(i, orientation, role);
    }
    void set(ReportRows values) {
        beginResetModel();
        rows = std::move(values);
        endResetModel();
    }
};

QStringList keys(const QLineEdit& entry) {
    QStringList result;
    for (const auto& s : entry.text().split(','))
        if (!s.trimmed().isEmpty())
            result << s.trimmed();
    return result;
}

bool configure(QWidget* parent, ReportSpec& spec) {
    QDialog dlg(parent);
    dlg.setWindowTitle(QObject::tr("Report columns and totals"));
    QFormLayout form(&dlg);
    QListWidget fieldsList;
    fieldsList.setDragDropMode(QAbstractItemView::InternalMove);
    auto names = spec.columns + fields(spec.source);
    names.removeDuplicates();
    for (const auto& name : names) {
        auto* item = new QListWidgetItem(name, &fieldsList);
        item->setCheckState(spec.columns.contains(name) ? Qt::Checked : Qt::Unchecked);
        item->setFlags(item->flags() & ~Qt::ItemIsDropEnabled);
    }
    form.addRow(QObject::tr("Tick columns and drag them into order"), &fieldsList);
    form.addRow(new QLabel(QObject::tr("Separate column names with commas. A leading minus sorts down.")));
    QLineEdit sort(spec.order.join(", ")), groups(spec.groups.join(", ")), sums(spec.sums.join(", "));
    form.addRow(QObject::tr("Sort by"), &sort);
    form.addRow(QObject::tr("Group by"), &groups);
    form.addRow(QObject::tr("Sum"), &sums);
    QSpinBox size;
    size.setRange(1, 30);
    size.setValue(spec.pageRows);
    form.addRow(QObject::tr("Rows per sheet"), &size);
    QDialogButtonBox buttons(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    form.addRow(&buttons);
    QObject::connect(&buttons, &QDialogButtonBox::rejected, &dlg, &QDialog::reject);
    QObject::connect(&buttons, &QDialogButtonBox::accepted, &dlg, [&] {
        auto next = spec;
        next.columns.clear();
        for (int i = 0; i < fieldsList.count(); ++i) {
            const auto* item = fieldsList.item(i);
            if (item->checkState() == Qt::Checked)
                next.columns << item->text();
        }
        next.order = keys(sort);
        next.groups = keys(groups);
        next.sums = keys(sums);
        next.pageRows = size.value();
        try {
            checkReport(next);
            spec = next;
            dlg.accept();
        } catch (const std::exception& e) {
            QMessageBox::warning(&dlg, dlg.windowTitle(), QString::fromUtf8(e.what()));
        }
    });
    return dlg.exec() == QDialog::Accepted;
}

class Reports : public QWidget {
public:
    Reports(WiringDocument& d, QWidget* parent) : QWidget(parent), project(d) {
        auto* layout = new QVBoxLayout(this);
        auto* top = new QHBoxLayout;
        layout->addLayout(top);
        top->addWidget(&choice);
        filter.setPlaceholderText(tr("Filter text or Column=value"));
        top->addWidget(&filter, 1);
        const auto button = [&](const QString& title, auto action) {
            auto* b = new QPushButton(title);
            top->addWidget(b);
            connect(b, &QPushButton::clicked, this, action);
            return b;
        };
        button(tr("Columns…"), [this] {
            if (configure(this, spec))
                refresh();
        });
        button(tr("Save as…"), [this] { save(); });
        remove = button(tr("Delete"), [this] {
            const auto name = choice.currentText();
            if (QMessageBox::question(this, tr("Reports"), tr("Remove report %1?").arg(name)) ==
                QMessageBox::Yes)
                project.transact(tr("Remove report"), [&](Project& p) { return p.reports.remove(name) > 0; });
        });
        button(tr("CSV…"), [this] { write(false); });
        button(tr("PDF…"), [this] { write(true); });
        layout->addWidget(&stack, 1);
        grid.setModel(&table);
        grid.setAlternatingRowColors(true);
        grid.horizontalHeader()->setResizeContentsPrecision(80);
        stack.addWidget(&grid);
        auto* scroll = new QScrollArea;
        scroll->setAlignment(Qt::AlignCenter);
        scroll->setWidget(&picture);
        stack.addWidget(scroll);
        auto* bar = new QHBoxLayout;
        layout->addLayout(bar);
        auto* preview = new QPushButton(tr("Drawing sheets"));
        preview->setObjectName("reportSheets");
        preview->setCheckable(true);
        bar->addWidget(preview);
        bar->addWidget(&page);
        page.hide();
        bar->addWidget(&status, 1);
        status.setTextFormat(Qt::PlainText);
        timer.setSingleShot(true);
        connect(&timer, &QTimer::timeout, this, [this] { refresh(); });
        connect(&filter, &QLineEdit::textEdited, this, [this] {
            spec.filter = filter.text();
            timer.start(120);
        });
        connect(&choice, &QComboBox::currentTextChanged, this, [this] { choose(); });
        connect(&page, &QSpinBox::valueChanged, this, [this] { paintSheet(); });
        connect(preview, &QPushButton::toggled, this, [this](bool show) {
            stack.setCurrentIndex(show ? 1 : 0);
            page.setVisible(show);
            refresh();
        });
        connect(&project, &WiringDocument::modelChanged, this, [this] {
            const auto name = choice.currentText();
            const auto reports = project.project().reports;
            const bool changed = reports.value(name) != saved.value(name);
            saved = reports;
            fill(name);
            if (changed)
                choose();
            else if (isVisible())
                refresh();
        });
        saved = project.project().reports;
        fill("wires");
        choose();
    }

protected:
    void showEvent(QShowEvent* e) override {
        QWidget::showEvent(e);
        for (const auto& c : watch)
            disconnect(c);
        watch.clear();
        for (auto* d : documents())
            if (d != &project)
                watch.push_back(connect(d, &doc::DocumentBase::modelChanged, this, [this] {
                    if (isVisible())
                        timer.start(0);
                }));
        refresh();
    }

private:
    std::vector<doc::DocumentBase*> documents() const {
        std::vector<doc::DocumentBase*> all;
        for (auto* view : window()->findChildren<DocumentView*>())
            if (view->base())
                all.push_back(view->base());
        return all;
    }
    void fill(const QString& name) {
        QSignalBlocker blocked(choice);
        choice.clear();
        choice.addItems(presets() + saved.keys());
        choice.setCurrentText(choice.findText(name) < 0 ? "wires" : name);
        remove->setEnabled(saved.contains(choice.currentText()));
    }
    void choose() {
        spec = reportSpec(project.project(), choice.currentText());
        filter.setText(spec.filter);
        remove->setEnabled(saved.contains(choice.currentText()));
        if (isVisible())
            refresh();
    }
    void save() {
        const auto name =
            QInputDialog::getText(this, tr("Save report"), tr("Report name"), QLineEdit::Normal,
                                  saved.contains(choice.currentText()) ? choice.currentText() : QString())
                .trimmed();
        if (name.isEmpty())
            return;
        if (saved.contains(name) &&
            QMessageBox::question(this, tr("Save report"), tr("Replace report %1?").arg(name)) !=
                QMessageBox::Yes)
            return;
        try {
            project.transact(tr("Save report"), [&](Project& p) {
                saveReport(p, name, spec);
                return true;
            });
            choice.setCurrentText(name);
        } catch (const std::exception& e) {
            QMessageBox::warning(this, tr("Reports"), QString::fromUtf8(e.what()));
        }
    }
    bool refresh() {
        timer.stop();
        try {
            const auto& p = project.project();
            table.set(reportRows(p, spec, cutLengths(p, parts, documents())));
            grid.resizeColumnsToContents();
            status.setText(tr("%1 rows. Blank lengths or masses mean the cut or type data are unavailable.")
                               .arg(table.rowCount()));
            if (stack.currentIndex()) {
                sheets = reportSheets(table.rows, choice.currentText(), p.units, spec.pageRows);
                QSignalBlocker blocked(page);
                page.setRange(1, int(sheets.sheets.size()));
                page.setSuffix(tr(" of %1").arg(page.maximum()));
                paintSheet();
            }
            return true;
        } catch (const std::exception& e) {
            table.set({});
            picture.clear();
            status.setText(QString::fromUtf8(e.what()));
            return false;
        }
    }
    void paintSheet() {
        if (page.value() < 1 || page.value() > int(sheets.sheets.size()))
            return;
        const auto& sheet = sheets.sheets[page.value() - 1];
        picture.setPixmap(QPixmap::fromImage(
            drawing::imageOf(drawing::displayOf(sheets, sheet, choice.currentText()), 96)));
        picture.adjustSize();
    }
    void write(bool pdf) {
        const auto ext = pdf ? ".pdf" : ".csv";
        const auto path = QFileDialog::getSaveFileName(this, tr("Save report"), choice.currentText() + ext,
                                                       pdf ? tr("PDF (*.pdf)") : tr("CSV (*.csv)"));
        if (path.isEmpty() || !refresh())
            return;
        try {
            if (!path.endsWith(ext, Qt::CaseInsensitive)) {
                QMessageBox::warning(this, tr("Reports"), tr("Choose a file ending in %1.").arg(ext));
                return;
            }
            if (!pdf)
                writeReport(table.rows, path);
            else {
                const auto model = reportSheets(table.rows, choice.currentText(), project.units(), spec.pageRows);
                QString why;
                if (drawing::exportSheets(model, choice.currentText(), path, &why).empty())
                    QMessageBox::warning(this, tr("Reports"), why);
            }
        } catch (const std::exception& e) {
            QMessageBox::warning(this, tr("Reports"), QString::fromUtf8(e.what()));
        }
    }
    WiringDocument& project;
    assembly::PartCache parts; // of harnesses that are not open
    QMap<QString, ReportSpec> saved;
    ReportSpec spec;
    QComboBox choice;
    QLineEdit filter;
    QPushButton* remove = nullptr;
    QStackedWidget stack;
    ReportTable table;
    QTableView grid;
    QLabel picture, status;
    QSpinBox page;
    QTimer timer;
    drawing::DrawingModel sheets;
    QList<QMetaObject::Connection> watch;
};
} // namespace

QWidget* reportPanel(WiringDocument& document, QWidget* parent) {
    return new Reports(document, parent);
}
} // namespace bl::ui
