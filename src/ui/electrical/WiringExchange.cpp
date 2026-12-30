#include "board/read/WiringFiles.h"
#include "ui/electrical/ConnectionGrid.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QLabel>
#include <QListWidget>
#include <QMenu>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSignalBlocker>
#include <QSplitter>
#include <QToolButton>
#include <QVBoxLayout>
#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {
using namespace electrical;

class Import final : public QDialog {
    WiringDocument& document;
    electrical::exchange::Input input;
    std::optional<electrical::exchange::Changes> pending;
    QListWidget* devices = nullptr;
    QListWidget* nets = nullptr;
    QPlainTextEdit* changes = new QPlainTextEdit(this);
    QDialogButtonBox* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    QListWidget* choose(QSplitter* parent, QString title, const QStringList& names, bool parts) {
        auto* panel = new QWidget(parent);
        auto* col = new QVBoxLayout(panel);
        col->addWidget(new QLabel(title));
        auto* list = new QListWidget(panel);
        col->addWidget(list);
        for (auto& tag : names) {
            auto text = tag;
            if (parts && !input.devices[tag].partNumber.isEmpty())
                text += "   " + input.devices[tag].partNumber;
            if (!parts) {
                QStringList ends;
                for (auto& end : input.nets[tag])
                    ends << end.first + "." + end.second;
                text += "   " + ends.join(", ");
            }
            auto* item = new QListWidgetItem(text, list);
            item->setToolTip(text);
            item->setData(Qt::UserRole, tag);
            item->setCheckState(Qt::Checked);
        }
        auto* row = new QHBoxLayout;
        col->addLayout(row);
        for (bool all : {true, false}) {
            auto* b = new QPushButton(all ? tr("All") : tr("None"), panel);
            row->addWidget(b);
            connect(b, &QPushButton::clicked, this, [=, this] {
                QSignalBlocker block(list);
                for (int i = 0; i < list->count(); ++i)
                    list->item(i)->setCheckState(all ? Qt::Checked : Qt::Unchecked);
                refresh();
            });
        }
        connect(list, &QListWidget::itemChanged, this, [this] { refresh(); });
        return list;
    }
    void refresh() {
        pending.reset();
        auto picked = [](QListWidget* list) {
            QStringList names;
            for (int i = 0; i < list->count(); ++i)
                if (list->item(i)->checkState() == Qt::Checked)
                    names << list->item(i)->data(Qt::UserRole).toString();
            return names;
        };
        electrical::exchange::Choice selection;
        if (devices)
            selection = {picked(devices), picked(nets)};
        QStringList report;
        try {
            pending = electrical::exchange::preview(document.project(), input, selection);
            auto& t = pending->table;
            report << pending->items;
            auto show = [&](const QString& heading, const QStringList& values) {
                if (!values.empty())
                    report << tr("%1 (%2)").arg(heading).arg(values.size()) << values.join(", ");
            };
            show(tr("New wires"), t.added);
            show(tr("Changed wires"), t.changed);
            show(tr("Unchanged wires"), t.same);
            report << pending->notes;
            if (!pending->different())
                report << tr("No changes.");
            if (!t.ids.empty()) {
                report << "" << tr("Proposed connections");
                QSet<QUuid> incoming(t.ids.cbegin(), t.ids.cend());
                auto rows = table::rowsOf(t.project);
                for (int i = 0; i < rows.size(); ++i) {
                    if (!incoming.contains(t.project.wires[i].id))
                        continue;
                    auto& c = rows[i];
                    auto end = [&](int k) {
                        return c[k] + (c[k + 1].isEmpty() ? QString{} : "." + c[k + 1]);
                    };
                    report << QString("%1    %2  →  %3    %4    %5")
                                  .arg(c[table::Number], end(table::From), end(table::To), c[table::Signal],
                                       c[table::CableTag]);
                }
            }
        } catch (const std::exception& e) {
            pending.reset();
            report << QString::fromUtf8(e.what());
        }
        changes->setPlainText(report.join('\n'));
        buttons->button(QDialogButtonBox::Ok)->setEnabled(pending && pending->different());
    }

public:
    Import(WiringDocument& d, electrical::exchange::Input file, QWidget* parent)
        : QDialog(parent), document(d), input(std::move(file)) {
        setWindowTitle(tr("Import Wiring"));
        resize(input.netlist() ? 900 : 580, 510);
        auto* column = new QVBoxLayout(this);
        if (input.netlist())
            column->addWidget(new QLabel(tr("Select the connectors and nets to wire. Three or more pins on a "
                                            "net will meet at a splice.")));
        auto* split = new QSplitter(this);
        column->addWidget(split, 1);
        if (input.netlist()) {
            devices = choose(split, tr("Parts to use as devices"), input.devices.keys(), true);
            nets = choose(split, tr("Nets to wire"), input.nets.keys(), false);
        }
        changes->setReadOnly(true);
        split->addWidget(changes);
        split->setStretchFactor(split->count() - 1, 2);
        buttons->button(QDialogButtonBox::Ok)->setText(tr("Import"));
        column->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(buttons, &QDialogButtonBox::accepted, this, [this] {
            if (!pending)
                return;
            document.transact(tr("Import Wiring"), [&](Project& p) {
                p = std::move(pending->table.project);
                return true;
            });
            accept();
        });
        refresh();
    }
    void demonstrate() {
        if (!pending) {
            spdlog::error("demo wiring-import: {}", changes->toPlainText().toStdString());
            return;
        }
        auto& p = pending->table.project;
        spdlog::info("demo wiring-import: {} devices, {} wires, {} splices, {} applied", p.devices.size(),
                     p.wires.size(), p.splices.size(), document.project().wires.size());
    }
};
} // namespace

QWidget* wiringFiles(electrical::WiringDocument& d, QWidget* parent, std::function<bool()> ready) {
    auto* button = new QToolButton(parent);
    auto* menu = new QMenu(button);
    button->setText(QObject::tr("Wiring Files"));
    button->setMenu(menu);
    button->setPopupMode(QToolButton::InstantPopup);
    menu->addAction(QObject::tr("Import Net List or Harness…"), parent, [parent, &d, ready] {
        if (!ready())
            return;
        auto path = QFileDialog::getOpenFileName(parent, QObject::tr("Import Wiring"));
        if (path.isEmpty())
            return;
        try {
            Import dialog(d, board::read::openWiring(path), parent);
            dialog.exec();
        } catch (const std::exception& e) {
            QMessageBox::warning(parent, QObject::tr("Import Wiring"), QString::fromUtf8(e.what()));
        }
    });
    menu->addAction(QObject::tr("Export Wiring…"), parent, [parent, &d, ready] {
        if (!ready())
            return;
        auto path = QFileDialog::getSaveFileName(
            parent, QObject::tr("Export Wiring"), {},
            QObject::tr("Line harness (*.harness);;Harness YAML (*.yaml);;Bracket netlist (*.net);;Signal "
                        "list (*.signals);;Component blocks (*.blocks)"));
        if (path.isEmpty())
            return;
        try {
            board::read::writeWiring(d.project(), path);
        } catch (const std::exception& e) {
            QMessageBox::warning(parent, QObject::tr("Export Wiring"), QString::fromUtf8(e.what()));
        }
    });
    return button;
}

void showWiringImport(electrical::WiringDocument& d, QWidget* parent) {
    auto* dialog =
        new Import(d,
                   board::read::wiringInput("*PART*\nJ1 Plug\nJ2 Socket\nJ3 Tap\n*NET*\n*SIGNAL* "
                                            "Return\nJ1.1 J2.1 J3.1\n*SIGNAL* Data\nJ1.2 J2.2\n*END*\n"),
                   parent);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
    dialog->demonstrate();
}
} // namespace bl::ui
