#include "ui/MainWindow.h"

#include "board/BoardImport.h"
#include "board/BoardExchange.h"
#include "board/StepBoard.h"
#include "board/read/BoardFile.h"
#include "core/Settings.h"
#include "ui/AssemblyTreePanel.h"
#include "ui/CommandRegistry.h"
#include "ui/FeatureTreePanel.h"

#include <QCheckBox>
#include <QDialogButtonBox>
#include <QDoubleSpinBox>
#include <QFileDialog>
#include <QFileSystemWatcher>
#include <QFormLayout>
#include <QHeaderView>
#include <QInputDialog>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QProgressDialog>
#include <QPushButton>
#include <QTableWidget>
#include <QTabWidget>
#include <QDir>
#include <QVBoxLayout>

#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

bool optionsFor(QWidget* parent, const QString& file, doc::BoardOptions& options) {
    auto& settings = Settings::global();
    const auto remembered = settings.get<std::map<std::string, int64_t>>("boards.heights", {});
    QDialog window(parent);
    window.setWindowTitle(MainWindow::tr("Board from File"));
    auto* form = new QFormLayout(&window);
    auto* parts = new QCheckBox(MainWindow::tr("Include parts"), &window);
    parts->setChecked(true);
    auto* flip = new QCheckBox(MainWindow::tr("Bottom side up"), &window);
    auto* vias = new QCheckBox(MainWindow::tr("Drill the vias"), &window);
    vias->setToolTip(MainWindow::tr("Hundreds of small holes make the board slow to turn. Leave them out for a housing."));
    form->addRow(parts, flip);
    const bool step = board::isStepBoard(file), pair = board::isIdf(file);
    if (step || pair) vias->hide();
    else form->addRow(vias);
    const auto height = [&](int64_t nm, double minimum) {
        auto* field = new QDoubleSpinBox(&window);
        field->setDecimals(3);
        field->setRange(minimum, 1000.);
        field->setSuffix(MainWindow::tr(" mm"));
        field->setValue(planar::toMm(nm));
        QObject::connect(parts, &QCheckBox::toggled, field, &QWidget::setEnabled);
        return field;
    };
    auto* minimum = height(0, 0);
    form->addRow(MainWindow::tr("Leave out parts below"), minimum);
    const auto confirm = [&] {
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        QObject::connect(buttons, &QDialogButtonBox::accepted, &window, &QDialog::accept);
        QObject::connect(buttons, &QDialogButtonBox::rejected, &window, &QDialog::reject);
        form->addRow(buttons);
        if (window.exec() != QDialog::Accepted) return false;
        options.withParts = parts->isChecked();
        options.bottomUp = flip->isChecked();
        options.minimumHeight = planar::fromMm(minimum->value());
        return true;
    };
    if (step) {
        auto* note = new QLabel(MainWindow::tr("STEP solids keep their shapes. Check the parts marked as guessed."));
        note->setWordWrap(true);
        form->addRow(note);
        return confirm();
    }
    auto* folder = new QLineEdit(pair ? board::pairedLibrary(file)
                                     : QString::fromStdString(settings.get<std::string>("boards.models", "")));
    auto* choose = new QPushButton(MainWindow::tr("Browse…"));
    auto* browse = new QHBoxLayout;
    browse->addWidget(folder);
    browse->addWidget(choose);
    if (pair) {
        form->addRow(MainWindow::tr("IDF library"), browse);
        QObject::connect(choose, &QPushButton::clicked, &window, [&] {
            const auto path = QFileDialog::getOpenFileName(&window, MainWindow::tr("IDF library"),
                                                            folder->text(), MainWindow::tr("Library (*.emp *.ldf)"));
            if (!path.isEmpty()) folder->setText(path);
        });
        if (!confirm()) return false;
        options.idfLibrary = folder->text().trimmed().toStdString();
        return true;
    }
    form->addRow(MainWindow::tr("STEP model folder"), browse);
    QObject::connect(parts, &QCheckBox::toggled, folder, &QWidget::setEnabled);
    QObject::connect(parts, &QCheckBox::toggled, choose, &QWidget::setEnabled);
    QObject::connect(choose, &QPushButton::clicked, &window, [&] {
        const auto path = QFileDialog::getExistingDirectory(&window, MainWindow::tr("STEP model folder"), folder->text());
        if (!path.isEmpty()) folder->setText(path);
    });
    std::map<std::string, QDoubleSpinBox*> fields;
    for (const auto& part : board::read::openBoard(file.toStdWString()).parts) {
        if (part.library.find("MountingHole") == std::string::npos) fields.try_emplace(part.library);
    }
    auto* table = new QTableWidget(int(fields.size()), 2);
    table->setHorizontalHeaderLabels({MainWindow::tr("Footprint"), MainWindow::tr("Estimated height")});
    table->horizontalHeader()->setSectionResizeMode(0, QHeaderView::Stretch);
    table->horizontalHeader()->resizeSection(1, 155);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    table->verticalHeader()->hide();
    int row = 0;
    for (auto& [name, field] : fields) {
        field = height(remembered.contains(name) ? remembered.at(name) : options.defaultHeight, .001);
        table->setItem(row, 0, new QTableWidgetItem(QString::fromStdString(name)));
        table->setCellWidget(row++, 1, field);
    }
    form->addRow(new QLabel(MainWindow::tr("A part without a STEP model is a box around its pads, as high as given here.")));
    form->addRow(table);
    window.resize(520, 400);
    if (!confirm()) return false;
    options.vias = vias->isChecked();
    options.modelFolder = folder->text().trimmed().toStdString();
    for (const auto& [name, field] : fields) options.heights[name] = planar::fromMm(field->value());
    return true;
}

void remember(const doc::BoardOptions& options) {
    auto& settings = Settings::global();
    auto all = settings.get<std::map<std::string, int64_t>>("boards.heights", {});
    for (const auto& [key, value] : options.heights) all[key] = value;
    settings.set("boards.heights", all);
    settings.set("boards.models", options.modelFolder);
}

board::Progress progressFor(QProgressDialog& dialog) {
    dialog.setMinimumDuration(250);
    dialog.setCancelButton(nullptr);
    dialog.setLabelText(MainWindow::tr("Reading board parts…"));
    return [&dialog](int done, int count) {
        if (!done) dialog.setRange(0, count + 1);
        if (done % 10 == 0 || done == count) dialog.setValue(done);
    };
}

board::Snapshot withPlate(QWidget* parent, QProgressDialog& progress, const auto& read) {
    try {
        return read(0);
    } catch (const board::ChoosePlate& choice) {
        progress.reset();
        const auto label = QInputDialog::getItem(parent, MainWindow::tr("Choose Board Plate"),
                                                 MainWindow::tr("Which solid is the plate?"),
                                                 choice.choices, 0, false);
        if (label.isEmpty()) return {};
        return read(label.section('.', 0, 0).toInt());
    }
}

bool review(QWidget* parent, const doc::BoardShape& board) {
    QDialog window(parent);
    window.setWindowTitle(MainWindow::tr("Reload Board"));
    auto* layout = new QVBoxLayout(&window);
    auto* changes = new QListWidget;
    changes->addItems(board::messages(board));
    if (!changes->count()) changes->addItem(MainWindow::tr("No mechanical changes found."));
    layout->addWidget(new QLabel(MainWindow::tr("Review the changes before replacing the saved copy.")));
    layout->addWidget(changes);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Apply | QDialogButtonBox::Cancel);
    QObject::connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, &window, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &window, &QDialog::reject);
    layout->addWidget(buttons);
    window.resize(500, 340);
    return window.exec() == QDialog::Accepted;
}
} // namespace

void MainWindow::registerBoardImport() {
    m_registry->add({"learn.controller", tr("Tutorial: A circuit board in its housing"), tr("Fit a controller and check a new revision"), "learn"},
                    [this] { controllerExample(); });
    m_registry->add({"help.controller", tr("A circuit board in its housing"), tr("Read the guide and start the tutorial"), "tree-board"},
                    [this] { showHelp("controller"); });
    for (const auto* id : {"learn.controller", "help.controller"})
        m_registry->action(id)->setVisible(Settings::global().get<bool>("ui.previewBoards", false));
    m_registry->add({"board.openings", tr("Connector Openings…"), tr("Cut the selected outside wall for connectors"), "extrude-cut"},
                    [this] { housingFeature(false); });
    m_registry->add({"board.bosses", tr("Bosses on Board Holes…"), tr("Support the board at its fixing holes"), "mounting-boss"},
                    [this] { housingFeature(true); });
    m_registry->add({"board.fromFile", tr("Board from File…"), tr("Add a linked board to this part"), "tree-board"},
                    [this] { boardFromFile(false); });
    m_registry->add({"board.insert", tr("Insert Board…"), tr("Add a linked board component"), "tree-board"},
                    [this] { boardFromFile(true); });
    m_registry->add({"board.reload", tr("Reload Board…"), tr("Review changes to a linked board"), "rebuild"},
                    [this] { reloadBoard(); });
    m_registry->add({"board.outline", tr("Export Board Outline…"), tr("Write the outline as DXF"), "export-dxf"},
                    [this] { boardExchange("outline"); });
    m_registry->add({"board.areas", tr("Board Keep-outs…"), tr("Set area and height limits"), "tree-board"},
                    [this] { boardExchange("areas"); });
    m_registry->add({"board.idf", tr("Export Board as IDF…"), tr("Write the board and library"), "tree-board"},
                    [this] { boardExchange("idf"); });
}

void MainWindow::updateBoardImport() {
    auto* part = activeDocument();
    auto* assembly = activeAssembly();
    QStringList paths;
    const auto collect = [&](const doc::PartModel& model) {
        if (!model.boardCount) return;
        for (const auto& f : model.features) {
            if (!f.board || !f.board->link) continue;
            paths << QString::fromStdString(f.board->link->path);
            const auto& library = f.board->link->options.idfLibrary;
            if (!library.empty()) paths << QString::fromStdString(library);
        }
    };
    if (part) collect(part->model());
    if (assembly) {
        for (const auto& c : assembly->model().components) {
            if (c.part && !c.isCopy()) collect(*c.part);
        }
    }
    paths.removeDuplicates();
    bool housing = false;
    if (part) {
        for (auto* view : views()) {
            if (auto* a = view->assembly(); a && a->usesFile(part->filePath())) {
                housing = std::ranges::any_of(a->model().components, [](const auto& c) {
                    return c.part && c.part->boardCount;
                });
                if (housing) break;
            }
        }
    }
    const bool hasBoard = part && std::ranges::any_of(part->model().features, [](const auto& f) { return bool(f.board); });
    const bool offer = housing || hasBoard || !paths.isEmpty() || Settings::global().get<bool>("ui.previewBoards", false);
    const bool changed = m_registry->action("board.insert")->isVisible() != offer;
    const auto show = [&](const QString& key, bool enabled) {
        auto* action = m_registry->action(key);
        action->setVisible(offer);
        action->setEnabled(enabled);
    };
    show("learn.controller", true);
    show("help.controller", true);
    show("board.openings", housing);
    show("board.bosses", housing);
    show("board.fromFile", part != nullptr);
    show("board.insert", assembly != nullptr);
    show("board.reload", !paths.isEmpty());
    show("board.outline", part != nullptr);
    show("board.areas", hasBoard);
    show("board.idf", hasBoard);
    if (changed && m_search) refreshCommandSearch();
    if (!paths.isEmpty() && !m_boardFiles) {
        m_boardFiles = new QFileSystemWatcher(this);
        connect(m_boardFiles, &QFileSystemWatcher::fileChanged, this, [this](const QString& file) {
            if (QFileInfo::exists(file) && !m_boardFiles->files().contains(file)) m_boardFiles->addPath(file);
            if (activeDocument()) m_tree->refresh();
            if (activeAssembly()) m_assemblyTree->refresh();
            showStatus(tr("Board source changed. Choose Insert > Reload Board to review it."), 10000);
        });
    }
    if (m_boardFiles) {
        const auto watched = m_boardFiles->files();
        for (const auto& path : watched) if (!paths.contains(path)) m_boardFiles->removePath(path);
        for (const auto& path : paths) if (!watched.contains(path) && QFileInfo::exists(path)) m_boardFiles->addPath(path);
    }
}

void MainWindow::boardFromFile(bool insert) {
    if (insert ? !activeAssembly() : !activeDocument()) return;
    finishCommand(false);
    const auto file = QFileDialog::getOpenFileName(this, tr("Board from File"), {},
                                                  tr("Board files (*_pcb *.step *.stp *.emn *.bdf);;STEP (*.step *.stp);;"
                                                     "IDF (*.emn *.bdf);;All files (*)"));
    if (file.isEmpty()) return;
    try {
        doc::BoardOptions options;
        if (!optionsFor(this, file, options)) return;
        QString target;
        if (insert) {
            target = QFileDialog::getSaveFileName(this, tr("New board part"), board::newBoardFile(file),
                                                  tr("BrokenLiquid parts (*.blpart)"));
            if (target.isEmpty()) return;
        }
        QProgressDialog progress(this);
        auto snapshot = withPlate(this, progress, [&](int plate) {
            options.plate = plate;
            return board::fromFile(file, options, progressFor(progress));
        });
        if (!snapshot) return;
        progress.setLabelText(tr("Building board…"));
        if (insert) {
            board::saveBoardPart(snapshot, target);
            progress.close();
            insertComponent(target);
        } else {
            board::applyBoard(*activeDocument(), snapshot);
            progress.close();
            m_registry->trigger("view.fit");
        }
        if (!board::isStepBoard(file) && !board::isIdf(file)) remember(options);
        if (!board::messages(*snapshot).empty()) showStatus(board::messages(*snapshot).join(' '), 15000);
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Board from File"), QString::fromUtf8(e.what()));
    }
}

void MainWindow::reloadBoard() {
    finishCommand(false);
    try {
        auto* part = activeDocument();
        auto* assembly = activeAssembly();
        const doc::PartModel* model = part ? &part->model() : nullptr;
        QUuid id;
        QString path;
        if (assembly) {
            const auto selection = m_assemblyTree->selectedComponents();
            for (const auto& c : assembly->model().components) {
                if (!c.part || c.isCopy() || (!selection.empty() && !selection.contains(c.id))) continue;
                for (const auto& f : c.part->features) {
                    if (!f.board || !f.board->link) continue;
                    if (model) throw std::runtime_error(tr("Select one linked board component.").toStdString());
                    path = c.file;
                    model = c.part.get();
                    id = f.id;
                }
            }
        } else if (part) {
            id = m_tree->selectedFeature();
            if (id.isNull() && model->boardCount > 1)
                throw std::runtime_error(tr("Select the Board feature to reload.").toStdString());
        }
        if (!model) throw std::runtime_error(tr("Select a linked board.").toStdString());
        id = board::linkedBoard(*model, id).id;
        const auto sourceId = model->fileId;
        board::Assemblies open;
        for (auto* v : views()) if (v->assembly()) open.push_back(&v->assembly()->model());
        QProgressDialog progress(this);
        const auto snapshot = withPlate(this, progress, [&](int plate) {
            return board::previewReload(*model, id, open, progressFor(progress), plate);
        });
        if (!snapshot) return;
        progress.close();
        if (!review(this, *snapshot)) return;
        if (assembly) {
            if (!viewOfFile(path)) openFile(path);
            auto* view = viewOfFile(path);
            if (!view || !view->document()) return;
            m_documents->setCurrentWidget(view);
            part = view->document();
            assembly->watchPart(*part);
        }
        if (part->fileId() != sourceId) throw std::runtime_error(tr("The part changed. Review it again.").toStdString());
        board::applyBoard(*part, snapshot, id);
        showStatus(tr("Board reloaded. Save the part to keep the changes. Ctrl+Z restores the previous board."));
    } catch (const std::exception& e) {
        QMessageBox::warning(this, tr("Reload Board"), QString::fromUtf8(e.what()));
    }
}

void MainWindow::runInsertBoardDemo() {
    const QFileInfo sample("tests/electrical/data/board-30-a.board_pcb");
    const auto output = board::newBoardFile(QFileInfo(m_smokeOut).absoluteDir().filePath("demo.board_pcb"));
    auto snapshot = board::fromFile(sample.absoluteFilePath());
    board::saveBoardPart(snapshot, output);
    auto* a = newAssembly();
    insertComponent(output);
    m_registry->trigger("view.fit");
    spdlog::info("demo insert-board: {} component, {} placements, {} holes", a->model().components.size(),
                 snapshot->placements.size(), snapshot->holes.size());
}

} // namespace bl::ui
