#include "ui/board/ImportParts.h"

#include "board/Library.h"
#include "board/read/Parts.h"
#include "doc/Archive.h"
#include "ui/board/PartPicture.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QDropEvent>
#include <QFileDialog>
#include <QFutureWatcher>
#include <QLabel>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>
#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {

bool partFiles(const QStringList& paths) {
    for (const auto& path : paths) {
        if (board::read::libraryFile(path))
            return true;
        if (path.endsWith(".zip", Qt::CaseInsensitive)) {
            // A ZIP of plots belongs to the layer viewer.
            for (const QString& name : doc::archiveNames(path))
                if (board::read::libraryFile(name))
                    return true;
        }
    }
    return false;
}

namespace {
class ImportDialog final : public QDialog {
    QListWidget* list = new QListWidget(this);
    PartPictures* pictures = new PartPictures(this);
    QPlainTextEdit* details = new QPlainTextEdit(this);
    QPushButton* save = new QPushButton(tr("Add Selected to My Components"), this);
    QList<board::read::Imported> parts;
    int revision = 0, loads = 0;

    struct Read {
        QList<board::read::Imported> parts;
        QString problem;
    };

public:
    bool demo = false;

    explicit ImportDialog(QWidget* parent) : QDialog(parent) {
        setWindowTitle(tr("Import Components"));
        resize(860, 540);
        setAcceptDrops(true);
        auto* column = new QVBoxLayout(this);
        auto* top = new QHBoxLayout;
        auto* browse = new QPushButton(tr("Choose Files…"), this);
        top->addWidget(browse);
        top->addWidget(
            new QLabel(tr("Drop a ZIP here, or select symbols, footprints and STEP files together.")), 1);
        column->addLayout(top);
        auto* middle = new QHBoxLayout;
        column->addLayout(middle, 1);
        list->setSelectionMode(QAbstractItemView::ExtendedSelection);
        list->setAcceptDrops(false);
        middle->addWidget(list, 1);
        auto* right = new QVBoxLayout;
        middle->addLayout(right, 3);
        right->addWidget(pictures);
        details->setReadOnly(true);
        details->setAcceptDrops(false);
        right->addWidget(details, 1);
        column->addWidget(new QLabel(tr("Files keep their owners’ terms. Check the licence and the library "
                                        "warnings before adding them.")));
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
        buttons->addButton(save, QDialogButtonBox::AcceptRole);
        column->addWidget(buttons);
        save->setEnabled(false);
        connect(browse, &QPushButton::clicked, this, [this] {
            auto paths = QFileDialog::getOpenFileNames(
                this, tr("Symbols and Footprints"), {},
                tr("Component files (*.zip *.*_sym *.*_mod *.sym *.mod *.step *.stp);;All files (*)"));
            if (!paths.empty())
                load(paths);
        });
        connect(list, &QListWidget::currentRowChanged, this, [this](int row) { preview(row); });
        connect(list, &QListWidget::itemSelectionChanged, this,
                [this] { save->setEnabled(!list->selectedItems().empty()); });
        connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
        connect(save, &QPushButton::clicked, this, [this] { store(); });
    }
    void load(const QStringList& files) {
        list->clear();
        parts.clear();
        details->setPlainText(tr("Reading…"));
        auto* job = new QFutureWatcher<Read>(this);
        connect(job, &QFutureWatcher<Read>::finished, this, [this, job, id = ++loads] {
            job->deleteLater();
            if (id == loads)
                show(job->result());
        });
        job->setFuture(QtConcurrent::run([files]() -> Read { // a large library takes a while
            try {
                return {board::read::importParts(files), {}};
            } catch (const std::exception& ex) {
                return {{}, QString::fromUtf8(ex.what())};
            }
        }));
    }
    using QDialog::show;
    void show(const Read& read) {
        parts = read.parts;
        for (auto& p : std::as_const(parts))
            list->addItem(p.whole.part.name);
        if (parts.empty())
            details->setPlainText(tr("Could not read the components. Check the files and try again.\n%1").arg(read.problem));
        else
            list->setCurrentRow(0);
        if (demo)
            report();
    }
    void report() {
        if (parts.empty()) {
            spdlog::warn("demo import-components: {}", details->toPlainText().toStdString());
            return;
        }
        auto& w = parts.front().whole;
        spdlog::info("demo import-components: {} parts, {} pins, {} pads, {} notes", parts.size(),
                     w.symbol ? w.symbol->units.front().pins.size() : 0,
                     w.footprints.empty() ? 0 : w.footprints.first()->pads.size(),
                     parts.front().omitted.size());
    }

private:
    void dragEnterEvent(QDragEnterEvent* e) override {
        if (e->mimeData()->hasUrls())
            e->acceptProposedAction();
    }
    void dropEvent(QDropEvent* e) override {
        QStringList paths;
        for (const auto& url : e->mimeData()->urls())
            if (url.isLocalFile())
                paths << url.toLocalFile();
        e->acceptProposedAction();
        if (!paths.empty())
            QTimer::singleShot(0, this, [this, paths] { load(paths); });
    }
    void preview(int row) {
        ++revision;
        pictures->symbol.reset();
        pictures->footprint.reset();
        pictures->drawing = false;
        pictures->body = {};
        pictures->update();
        if (row < 0 || row >= parts.size())
            return;
        const auto& p = parts.at(row);
        const auto& w = p.whole;
        pictures->symbol = w.symbol;
        QStringList info{w.part.name, w.part.description};
        if (w.symbol)
            for (auto& u : w.symbol->units) {
                QStringList pins;
                for (auto& pin : u.pins)
                    pins << QString("%1 %2").arg(pin.number, pin.name).trimmed();
                info << tr("%1 · Pins (%2)   %3").arg(u.name).arg(pins.size()).arg(pins.join(", "));
            }
        if (!w.footprints.empty()) {
            pictures->footprint = w.footprints.first();
            const auto& fp = *pictures->footprint;
            QStringList pads;
            for (auto& pad : fp.pads)
                pads << (pad.number.isEmpty() ? tr("unnumbered") : pad.number);
            info << tr("%1 · Pads (%2)   %3").arg(fp.name).arg(pads.size()).arg(pads.join(", "));
            if (!w.models.empty()) {
                info << tr("Model   %1").arg(fp.body.name);
                pictures->drawing = true;
                auto* job = new QFutureWatcher<QImage>(this);
                connect(job, &QFutureWatcher<QImage>::finished, this, [this, job, id = revision] {
                    job->deleteLater();
                    if (id != revision)
                        return;
                    pictures->body = job->result();
                    pictures->drawing = false;
                    pictures->update();
                    if (pictures->body.isNull())
                        details->appendPlainText(tr("Could not show this model. Check the STEP file."));
                });
                job->setFuture(QtConcurrent::run(bodyPicture, w, fp.name, std::max(pictures->bodySize(), 160)));
            }
        }
        if (!p.omitted.empty())
            info << "" << tr("Changes and omissions") << p.omitted;
        try {
            auto issues = p.problems();
            info << "" << (issues.empty() ? tr("Library checks passed") : tr("Library checks")) << issues;
            save->setEnabled(!list->selectedItems().empty());
        } catch (const std::exception& ex) {
            info << tr("Check the geometry before importing.") << QString::fromUtf8(ex.what());
            save->setEnabled(false);
        }
        for (auto& f : w.part.fields)
            info << QString("%1   %2").arg(f.name, f.value);
        details->setPlainText(info.join('\n'));
    }
    void store() {
        auto& libraries = board::Libraries::global();
        int added = 0;
        try {
            libraries.refresh();
            libraries.wait();
            for (auto* item : list->selectedItems()) {
                const auto& p = parts.at(list->row(item));
                const auto& name = p.whole.part.name;
                const auto& own = libraries.entries().at(1).library;
                if (own && own->find(name) &&
                    QMessageBox::question(this, windowTitle(), tr("Replace %1 in My components?").arg(name),
                                          QMessageBox::Yes | QMessageBox::No,
                                          QMessageBox::No) != QMessageBox::Yes)
                    continue;
                p.problems();
                libraries.save(p.whole);
                item->setSelected(false);
                ++added;
            }
            if (added)
                accept();
        } catch (const std::exception& ex) {
            QMessageBox::warning(this, windowTitle(),
                                 tr("Added %1. Could not save the next component.\n%2")
                                     .arg(added)
                                     .arg(QString::fromUtf8(ex.what())));
        }
    }
};
} // namespace

void importParts(QWidget* window, const QStringList& paths, bool demo) {
    auto* dialog = new ImportDialog(window);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->open();
    dialog->demo = demo;
    if (demo) { // from the folder of the sources
        dialog->load({"tests/electrical/data/contact.board_sym", "tests/electrical/data/contact.board_mod"});
    } else if (!paths.empty())
        dialog->load(paths);
}
} // namespace bl::ui
