// The main window's drawing documents (PLAN.md 6.9): new, open, save, export, print, and the edits the
// sheet and the Drawing Tree ask for. The commands that take picks on the sheet live in
// DrawingCommands.cpp and AnnotationCommands.cpp.

#include "ui/MainWindow.h"

#include "assembly/AssemblyDocument.h"
#include "core/Settings.h"
#include "doc/Autosave.h"
#include "doc/Document.h"
#include "doc/PartFile.h"
#include "doc/Weld.h"
#include "drawing/Annotations.h"
#include "drawing/Arrange.h"
#include "drawing/AutoDimension.h"
#include "drawing/AutoDrawing.h"
#include "drawing/HoleTable.h"
#include "drawing/DrawingDocument.h"
#include "drawing/DrawingFile.h"
#include "drawing/Output.h"
#include "ui/AnnotationCommands.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/DrawingCommands.h"
#include "ui/DrawingDialogs.h"
#include "ui/DrawingTreePanel.h"
#include "ui/Icons.h"
#include "ui/PropertyPanel.h"
#include "ui/ResourcePane.h"
#include "ui/SheetView.h"

#include <spdlog/spdlog.h>

#include <QApplication>
#include <QDate>
#include <QDir>
#include <QDragEnterEvent>
#include <QFileDialog>
#include <QFileInfo>
#include <QInputDialog>
#include <QMenu>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPrintDialog>
#include <QPrinter>
#include <QPushButton>
#include <QSaveFile>
#include <QStatusBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>

#include <algorithm>
#include <cmath>
#include <map>

namespace bl::ui {

using drawing::Annotation;
using drawing::AnnotationType;
using drawing::DrawingDocument;
using drawing::DrawingModel;
using drawing::P2;
using drawing::Sheet;
using drawing::View;
using drawing::ViewKind;

namespace {

// The busy cursor while something takes a moment.
class Busy {
public:
    Busy() { QApplication::setOverrideCursor(Qt::BusyCursor); }
    ~Busy() { QApplication::restoreOverrideCursor(); }
    Busy(const Busy&) = delete;
    Busy& operator=(const Busy&) = delete;
};

drawing::DraftingStandard standardSetting() {
    const std::string s = Settings::global().get<std::string>("drawing.standard", "ISO");
    return s == "ANSI" ? drawing::DraftingStandard::Ansi : drawing::DraftingStandard::Iso;
}

QString modelOf(const Sheet& sheet) {
    for (const View& v : sheet.views) {
        if (v.kind == ViewKind::Model && !v.file.isEmpty()) {
            return v.file;
        }
    }
    return {};
}

// What the sheet's drawing is of; else what another sheet is of.
QString modelOf(const DrawingDocument& d) {
    if (const QString own = modelOf(d.sheet()); !own.isEmpty()) {
        return own;
    }
    for (const Sheet& s : d.model().sheets) {
        if (const QString other = modelOf(s); !other.isEmpty()) {
            return other;
        }
    }
    return {};
}

bool isAnnotated(const Sheet& sheet, const QUuid& view) {
    return std::any_of(sheet.annotations.begin(), sheet.annotations.end(), [&](const Annotation& n) { return n.view == view; });
}

} // namespace

DrawingDocument* MainWindow::activeDrawing() { return m_activeView ? m_activeView->drawing() : nullptr; }

// --- Commands ---------------------------------------------------------------------------------------

void MainWindow::registerDrawingCommands() {
    auto command = [this](const char* id, const QString& label, const char* iconName, const QString& tip, std::function<void()> fn) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.tooltip = tip;
        m_registry->add(s, [this, fn = std::move(fn)] {
            if (activeDrawing()) {
                fn();
            }
        });
    };
    // The view a command is about: the selected one, else the only one.
    const auto selectedView = [this]() -> QUuid {
        const Sheet& sheet = activeDrawing()->sheet();
        for (const QUuid& id : m_activeView->sheets()->selection()) {
            if (sheet.view(id)) {
                return id;
            }
            if (const Annotation* n = sheet.annotation(id); n && sheet.view(n->view)) {
                return n->view;
            }
        }
        return {};
    };
    const auto needsViews = [this] {
        if (!activeDrawing()->sheet().views.empty()) {
            return true;
        }
        refuse(tr("Add a view to the sheet first (Auto Drawing or Model View)."));
        return false;
    };

    // View Layout
    command("drawing.auto", tr("Auto Drawing"), "auto-drawing",
            tr("Fill the sheet: views, sections, dimensions and notes of a part or assembly"), [this] {
                finishCommand(false);
                DrawingDocument* d = activeDrawing();
                QString file = modelOf(*d);
                if (file.isEmpty()) {
                    file = QFileDialog::getOpenFileName(this, tr("Auto Drawing"), QString(),
                                                        tr("Parts and assemblies (*.blpart *.blasm)"));
                    if (file.isEmpty()) {
                        return;
                    }
                }
                bool onNew = false;
                if (!d->sheet().views.empty()) {
                    QMessageBox ask(QMessageBox::Question, tr("Auto Drawing"),
                                    tr("%1 is not empty.").arg(d->sheet().name), QMessageBox::Cancel, this);
                    const QPushButton* again = ask.addButton(tr("Draw It Again"), QMessageBox::DestructiveRole);
                    const QPushButton* add = ask.addButton(tr("Use a New Sheet"), QMessageBox::AcceptRole);
                    ask.setInformativeText(tr("Drawing it again deletes its views and annotations (Undo brings them back)."));
                    ask.exec();
                    if (ask.clickedButton() != again && ask.clickedButton() != add) {
                        return;
                    }
                    onNew = ask.clickedButton() == add;
                }
                QString error;
                const Busy busy;
                const int index = onNew ? static_cast<int>(d->model().sheets.size()) : d->sheetIndex();
                const bool done = d->transact(tr("Auto Drawing"), [&](DrawingModel& m) {
                    drawing::AutoDrawingOptions options;
                    if (onNew) {
                        Sheet s;
                        s.name = tr("Sheet%1").arg(++m.sheetCount);
                        s.format = m.sheets.front().format;
                        s.paper = m.sheets.front().paper;
                        s.portrait = m.sheets.front().portrait;
                        m.sheets.push_back(s);
                    }
                    Sheet& s = m.sheets[static_cast<size_t>(index)];
                    std::vector<QUuid> old;
                    for (const View& v : s.views) {
                        old.push_back(v.id);
                    }
                    drawing::removeItems(m, old);
                    return drawing::autoDrawing(m, s, file, d->cache(), options, &error);
                });
                if (!done) {
                    QMessageBox::warning(this, tr("Auto Drawing"), error);
                    return;
                }
                d->setSheetIndex(index);
                m_activeView->sheets()->fit();
            });
    command("drawing.threeViews", tr("Three Views"), "three-views", tr("Front, top and side view of a part or assembly"), [this] {
        finishCommand(false);
        DrawingDocument* d = activeDrawing();
        if (!d->sheet().views.empty()) {
            showStatus(tr("The sheet has views already: add a sheet, or use Model View and Projected View."), 6000);
            return;
        }
        QString file = modelOf(*d);
        if (file.isEmpty()) {
            file = QFileDialog::getOpenFileName(this, tr("Three Views"), QString(), tr("Parts and assemblies (*.blpart *.blasm)"));
        }
        if (file.isEmpty()) {
            return;
        }
        QString error;
        const Busy busy;
        if (!editSheet(tr("Three Views"),
                       [&](DrawingModel& m, Sheet& s) { return drawing::threeViews(m, s, file, d->cache(), &error); })) {
            QMessageBox::warning(this, tr("Three Views"), error);
        }
    });
    command("drawing.modelView", tr("Model View"), "model-view", tr("Place a view of a part or assembly, from any side"),
            [this] { placeModelView(drawing::Orientation::Front); });
    command("drawing.projected", tr("Projected View"), "projected-view", tr("A view of the same model from the side"),
            [this, selectedView, needsViews] {
                if (needsViews()) {
                    startCommand(std::make_unique<ProjectedViewCommand>(*this, selectedView()));
                }
            });
    command("drawing.section", tr("Section View"), "drawing-section", tr("Cut a view along a line to show the inside"),
            [this, needsViews] {
                if (needsViews()) {
                    startCommand(std::make_unique<SectionViewCommand>(*this));
                }
            });
    command("drawing.detail", tr("Detail View"), "detail-view", tr("Show a small part of a view larger"), [this, needsViews] {
        if (needsViews()) {
            startCommand(std::make_unique<DetailViewCommand>(*this));
        }
    });
    command("drawing.update", tr("Update Views"), "update-views", tr("Open the models again and draw every view afresh (Ctrl+B)"),
            [this] { updateViews(); });

    // Annotation
    command("annotate.dimension", tr("Dimension"), "dimension", tr("Dimension an edge, or between two edges or points"),
            [this, needsViews] {
                if (needsViews()) {
                    startCommand(std::make_unique<DimensionCommand>(*this));
                }
            });
    command("annotate.modelDimensions", tr("Model Dimensions"), "model-dimensions",
            tr("Show the dimensions of the part's sketches in the selected view, or in every view"), [this, selectedView, needsViews] {
                finishCommand(false);
                if (!needsViews()) {
                    return;
                }
                const QUuid only = selectedView();
                int count = 0;
                editSheet(tr("Model Dimensions"), [&](DrawingModel& m, Sheet& s) {
                    std::vector<QUuid> added;
                    for (const View& v : std::vector<View>(s.views)) {
                        if (only.isNull() || v.id == only) {
                            const std::vector<QUuid> ids = drawing::addModelDimensions(m, s, v.id);
                            added.insert(added.end(), ids.begin(), ids.end());
                        }
                    }
                    drawing::resolveAnnotations(m, s);
                    drawing::arrange(m, s, added);
                    count = static_cast<int>(added.size());
                    return count > 0;
                });
                showStatus(count > 0 ? tr("Added %n dimension(s).", nullptr, count)
                                     : tr("No sketch of the part lies square to the view and still has dimensions to show."),
                           6000);
            });
    command("annotate.auto", tr("Auto Dimension"), "auto-dimension",
            tr("Add the dimensions, centre marks and callouts the drawing still needs to define the part"), [this, needsViews] {
                finishCommand(false);
                if (!needsViews()) {
                    return;
                }
                int count = 0;
                {
                    const Busy busy;
                    editSheet(tr("Auto Dimension"), [&](DrawingModel& m, Sheet& s) {
                        count = static_cast<int>(drawing::autoDimension(m, s).size());
                        return count > 0;
                    });
                }
                const drawing::DimensionCheck check = drawing::checkDimensions(activeDrawing()->model(), activeDrawing()->sheet());
                showStatus((count > 0 ? tr("Added %n annotation(s). ", nullptr, count) : QString()) +
                               (check.complete() ? tr("The drawing defines the part completely.")
                                                 : tr("Not shown by these views: %1.").arg(check.missing.mid(0, 3).join(QStringLiteral(", ")))),
                           10000);
            });
    command("annotate.arrange", tr("Arrange Annotations"), "arrange",
            tr("Give the selected dimensions and notes, or all of them, tidy places"), [this, needsViews] {
                finishCommand(false);
                if (!needsViews()) {
                    return;
                }
                const QList<QUuid> selected = m_activeView->sheets()->selection();
                editSheet(tr("Arrange Annotations"), [&](DrawingModel& m, Sheet& s) {
                    std::vector<QUuid> ids;
                    for (const Annotation& n : s.annotations) {
                        const bool moves = n.type == AnnotationType::Dimension || n.type == AnnotationType::HoleCallout ||
                                           (n.type == AnnotationType::Note && n.anchors[0].kind != drawing::Anchor::Kind::None);
                        const bool wanted = selected.isEmpty() || selected.contains(n.id) || selected.contains(n.view);
                        if (moves && wanted && n.state != drawing::AnnotationState::Dangling) {
                            ids.push_back(n.id);
                        }
                    }
                    drawing::arrange(m, s, ids);
                    std::map<QUuid, std::vector<QUuid>> balloons;
                    for (const Annotation& n : s.annotations) {
                        if (n.type == AnnotationType::Balloon &&
                            (selected.isEmpty() || selected.contains(n.id) || selected.contains(n.view))) {
                            balloons[n.view].push_back(n.id);
                        }
                    }
                    for (const auto& [view, some] : balloons) {
                        drawing::arrangeBalloons(m, s, view, some);
                    }
                    return true;
                });
            });
    command("annotate.note", tr("Note"), "note", tr("Text on the sheet, or with a leader to an edge"),
            [this] { startCommand(std::make_unique<LeaderCommand>(*this, AnnotationType::Note)); });
    command("annotate.holeCallout", tr("Hole Callout"), "hole-callout", tr("Say how large and deep a hole is"), [this, needsViews] {
        if (needsViews()) {
            startCommand(std::make_unique<LeaderCommand>(*this, AnnotationType::HoleCallout));
        }
    });
    command("annotate.balloon", tr("Balloon"), "balloon", tr("Point at a component with its item number"), [this, needsViews] {
        if (needsViews()) {
            startCommand(std::make_unique<LeaderCommand>(*this, AnnotationType::Balloon));
        }
    });
    command("annotate.autoBalloon", tr("Auto Balloon"), "auto-balloon",
            tr("A balloon for every item of the bill of materials the view shows"), [this, selectedView] {
                finishCommand(false);
                QUuid view = selectedView();
                for (const View& v : activeDrawing()->sheet().views) { // the isometric view shows most
                    if (v.assembly && (view.isNull() || (selectedView().isNull() && v.orientation == drawing::Orientation::Isometric))) {
                        view = v.id;
                    }
                }
                const View* shown = activeDrawing()->sheet().view(view);
                if (!shown || !shown->assembly) {
                    showStatus(tr("Balloons need a view of an assembly."));
                    return;
                }
                int count = 0;
                editSheet(tr("Auto Balloon"), [&](DrawingModel& m, Sheet& s) {
                    const bool listed = std::any_of(s.annotations.begin(), s.annotations.end(), [](const Annotation& n) {
                        return n.type == AnnotationType::Table && n.bom;
                    });
                    if (!listed) { // the numbers are the table's
                        drawing::addBom(m, s, view);
                    }
                    count = static_cast<int>(drawing::autoBalloons(m, s, view).size());
                    return count > 0;
                });
                showStatus(count > 0 ? tr("Added %n balloon(s).", nullptr, count) : tr("Every item this view shows has a balloon."));
            });
    command("annotate.centreMark", tr("Centre Mark"), "centre-mark", tr("Mark the middle of holes and arcs"), [this, needsViews] {
        if (needsViews()) {
            startCommand(std::make_unique<CentreCommand>(*this, AnnotationType::CentreMark));
        }
    });
    command("annotate.centreline", tr("Centreline"), "centre-line", tr("The axis of a cylinder, or the line midway between two edges"),
            [this, needsViews] {
                if (needsViews()) {
                    startCommand(std::make_unique<CentreCommand>(*this, AnnotationType::Centreline));
                }
            });
    command("annotate.bom", tr("BOM / Cut List"), "bom", tr("List assembly items or frame members"), [this, selectedView] {
        finishCommand(false);
        QUuid view = selectedView();
        for (const View& v : activeDrawing()->sheet().views) {
            if (view.isNull() && (v.assembly || (v.part && !doc::cutList(*v.part).empty()))) {
                view = v.id;
            }
        }
        const View* shown = activeDrawing()->sheet().view(view);
        if (!shown || (!shown->assembly && (!shown->part || doc::cutList(*shown->part).empty()))) {
            showStatus(tr("Choose a view of an assembly or a part with structural members."));
            return;
        }
        QUuid table;
        editSheet(tr("BOM Table"), [&](DrawingModel& m, Sheet& s) {
            table = drawing::addBom(m, s, view);
            return !table.isNull();
        });
        m_activeView->sheets()->setSelection({table});
        showStatus(tr("Drag the table into place."), 6000);
    });
    command("annotate.holeTable", tr("Hole Table"), "hole-table", tr("List the holes a view shows, with their places and sizes"),
            [this, selectedView, needsViews] {
                if (!needsViews()) {
                    return;
                }
                finishCommand(false);
                QUuid view = selectedView();
                if (view.isNull()) { // the one that shows the most, if none is chosen
                    size_t most = 0;
                    for (const View& v : activeDrawing()->sheet().views) {
                        Annotation holes;
                        drawing::followHoles(activeDrawing()->model(), v, holes);
                        if (holes.holeList && holes.holeList->tags.size() > most) {
                            most = holes.holeList->tags.size();
                            view = v.id;
                        }
                    }
                }
                QUuid table;
                editSheet(tr("Hole Table"), [&](DrawingModel& m, Sheet& s) {
                    table = drawing::addHoleTable(m, s, view);
                    return !table.isNull();
                });
                if (table.isNull()) {
                    showStatus(tr("Choose a view of a part that looks into its round holes, square to the part."));
                    return;
                }
                m_activeView->sheets()->setSelection({table});
                showStatus(tr("Drag the table into place."), 6000);
            });
    command("annotate.table", tr("Table"), "table", tr("A table of texts, for example of revisions"), [this] {
        finishCommand(false);
        TableDialog dialog({{tr("Rev"), tr("Description"), tr("Date"), tr("By")}, {QString(), QString(), QString(), QString()}}, this);
        if (dialog.exec() != QDialog::Accepted) {
            return;
        }
        QUuid id;
        editSheet(tr("Table"), [&](DrawingModel& m, Sheet& s) {
            Annotation n;
            n.type = AnnotationType::Table;
            n.bom = false;
            n.cells = dialog.cells();
            double width = 0.0;
            for (double w : drawing::tableColumns(n.cells, n, 2.5)) {
                width += w;
            }
            const double height = drawing::tableRowHeight(2.5) * static_cast<double>(n.cells.size());
            const drawing::Box2 area = drawing::formatOf(m, s).area;
            const P2 corner{area.x1 - 0.5 * width, area.y1 - 0.5 * height}; // revisions go in the upper right corner
            const P2 middle = drawing::freePlace(m, s, width, height, corner).value_or(corner);
            n.place = {middle.x - 0.5 * width, middle.y + 0.5 * height};
            id = n.id;
            s.annotations.push_back(std::move(n));
            return true;
        });
        m_activeView->sheets()->setSelection({id});
    });

    // Sketch
    command("sheet.line", tr("Line"), "line", tr("Draw lines on the sheet or a view"),
            [this] { startCommand(std::make_unique<SheetSketchCommand>(*this, SheetSketchCommand::Shape::Line)); });
    command("sheet.rectangle", tr("Rectangle"), "rectangle", tr("Draw a rectangle on the sheet or a view"),
            [this] { startCommand(std::make_unique<SheetSketchCommand>(*this, SheetSketchCommand::Shape::Rectangle)); });
    command("sheet.circle", tr("Circle"), "circle", tr("Draw a circle on the sheet or a view"),
            [this] { startCommand(std::make_unique<SheetSketchCommand>(*this, SheetSketchCommand::Shape::Circle)); });

    // Sheet
    command("sheet.properties", tr("Sheet Properties"), "sheet-properties", tr("Size, scale, border and drafting standard"),
            [this] { editSheetProperties(); });
    command("sheet.titleBlock", tr("Edit Title Block"), "title-block", tr("Title, part number, who drew it, ..."),
            [this] { editTitleBlock(); });
    command("sheet.add", tr("Add Sheet"), "add-sheet", tr("Another sheet in this drawing"), [this] { addSheet(); });
    command("sheet.exportPdf", tr("Export PDF"), "export-pdf", tr("All sheets as one PDF, at their true size"),
            [this] { exportDrawing(QStringLiteral("pdf")); });
    command("sheet.exportDxf", tr("Export DXF"), "export-dxf", tr("The sheets as DXF files"),
            [this] { exportDrawing(QStringLiteral("dxf")); });
    command("sheet.exportSvg", tr("Export SVG"), "export-svg", tr("The sheets as SVG pictures"),
            [this] { exportDrawing(QStringLiteral("svg")); });
    command("sheet.saveTemplate", tr("Save As Template"), "save-template",
            tr("Keep the sheets' sizes, borders, notes and standard for new drawings"), [this] { saveDrawingTemplate(); });
}

void MainWindow::placeModelView(drawing::Orientation orientation, bool dragged) {
    if (!activeDrawing()) {
        refuse(tr("Open or make a drawing first."));
        return;
    }
    QStringList files;
    for (const Sheet& s : activeDrawing()->model().sheets) {
        for (const View& v : s.views) {
            if (v.kind == ViewKind::Model && !files.contains(v.file)) {
                files << v.file;
            }
        }
    }
    for (const DocumentView* v : views()) {
        const QString file = v->base()->filePath();
        if (!v->drawing() && (file.endsWith(QLatin1String(".blpart")) || file.endsWith(QLatin1String(".blasm"))) &&
            !files.contains(file)) {
            files << file;
        }
    }
    if (dragged && files.isEmpty()) {
        showStatus(tr("Click the view instead, to choose its part or assembly first."));
        return;
    }
    startCommand(std::make_unique<ModelViewCommand>(*this, files, orientation));
}

void MainWindow::connectDrawingTree() {
    connect(m_drawingTree, &DrawingTreePanel::itemSelectionChanged, this, [this](const QList<QUuid>& ids) {
        if (m_activeView && m_activeView->sheets() && !m_command) {
            m_activeView->sheets()->setSelection(ids);
        }
    });
    connect(m_drawingTree, &DrawingTreePanel::editRequested, this, &MainWindow::editSheetItem);
    connect(m_drawingTree, &DrawingTreePanel::openModelRequested, this, &MainWindow::openViewModel);
    connect(m_drawingTree, &DrawingTreePanel::deleteRequested, this, &MainWindow::deleteSheetItems);
    connect(m_drawingTree, &DrawingTreePanel::sheetPropertiesRequested, this, &MainWindow::editSheetProperties);
    connect(m_drawingTree, &DrawingTreePanel::sheetDeleteRequested, this, &MainWindow::deleteSheet);
    connect(m_drawingTree, &DrawingTreePanel::sheetAddRequested, this, &MainWindow::addSheet);
    connect(m_drawingTree, &DrawingTreePanel::renameRequested, this, [this](const QUuid& id, const QString& name) {
        if (DrawingDocument* d = activeDrawing()) {
            finishCommand(false);
            d->transact(tr("Rename"), [&](DrawingModel& m) {
                for (Sheet& s : m.sheets) {
                    if (s.id == id) {
                        s.name = name;
                    } else if (View* v = s.view(id)) {
                        v->name = name;
                    }
                }
                return true;
            });
        }
    });
}

void MainWindow::connectSheets(DocumentView* view) {
    SheetView* sheets = view->sheets();
    connect(sheets, &SheetView::editRequested, this, &MainWindow::editSheetItem);
    connect(sheets, &SheetView::deleteRequested, this, &MainWindow::deleteSheetItems);
    connect(sheets, &SheetView::contextMenuRequested, this, &MainWindow::showSheetMenu);
    connect(sheets, &SheetView::sheetMenuRequested, this, &MainWindow::showSheetTabMenu);
    connect(sheets, &SheetView::sheetEditRequested, this, &MainWindow::editTitleBlock);
    connect(sheets, &SheetView::viewDragged, this,
            [this](int orientation) { placeModelView(static_cast<drawing::Orientation>(orientation), true); });
    connect(sheets, &SheetView::viewDragEnded, this, [this] { finishCommand(false); });
    connect(view->drawing(), &DrawingDocument::sheetChanged, this, [this] {
        if (m_command) {
            finishCommand(false, true); // it was about the sheet before
        }
        updateDocumentState();
    });
}

// --- New, open, save ----------------------------------------------------------------------------------

void MainWindow::newDrawing(const QString& file) {
    finishCommand(m_command && m_command->keepOnInterrupt());
    std::vector<NewDrawingDialog::Model> models;
    const auto add = [&models](const DocumentView* view) {
        const doc::DocumentBase* d = view->base();
        const bool part = view->document() && !view->document()->model().bodies.empty();
        const bool assembly = view->assembly() && !view->assembly()->model().components.empty();
        if (!part && !assembly) {
            return;
        }
        const bool saved = d->filePath().endsWith(QLatin1String(".blpart"), Qt::CaseInsensitive) ||
                           d->filePath().endsWith(QLatin1String(".blasm"), Qt::CaseInsensitive);
        models.push_back({saved ? QFileInfo(d->filePath()).fileName() : tr("%1 (not saved yet)").arg(d->title()),
                          saved ? d->filePath() : QString(), saved && !d->isModified() ? QUuid() : d->id()});
    };
    if (!file.isEmpty()) {
        models.push_back({QFileInfo(file).fileName(), file, {}});
    } else if (m_activeView) {
        add(m_activeView);
    }
    for (const DocumentView* view : views()) {
        if (view != m_activeView) {
            add(view);
        }
    }
    NewDrawingDialog dialog(models, standardSetting(), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    NewDrawingChoice choice = dialog.choice();
    if (!choice.unsaved.isNull()) { // a drawing shows files
        for (DocumentView* view : views()) {
            if (view->base()->id() == choice.unsaved) {
                if (!saveDocument(view, false)) {
                    return;
                }
                choice.model = view->base()->filePath();
            }
        }
    }
    createDrawing(choice);
}

void MainWindow::makeDrawing() {
    if (!m_activeView || m_activeView->drawing()) {
        return;
    }
    if (const doc::Document* d = m_activeView->document(); d && d->model().bodies.empty()) {
        showStatus(tr("The part has no body to draw yet."));
        return;
    }
    if (const assembly::AssemblyDocument* a = m_activeView->assembly(); a && a->model().components.empty()) {
        showStatus(tr("The assembly has no components to draw yet."));
        return;
    }
    newDrawing();
}

DrawingDocument* MainWindow::createDrawing(const NewDrawingChoice& choice) {
    DrawingModel model;
    model.sheets.front().name = tr("Sheet1");
    if (!choice.templateFile.isEmpty()) {
        drawing::LoadedDrawing loaded = drawing::loadDrawing(choice.templateFile);
        if (!loaded.ok) {
            QMessageBox::warning(this, tr("New Drawing"), loaded.error);
            return nullptr;
        }
        model = drawing::fromTemplate(drawing::templateOf(loaded.model));
    } else {
        model.standard = choice.standard;
        model.firstAngle = choice.standard == drawing::DraftingStandard::Iso;
        model.units = newDocumentUnits();
        if (choice.paper) {
            model.sheets.front().paper = *choice.paper;
        } else if (choice.standard == drawing::DraftingStandard::Ansi) {
            model.sheets.front().paper = drawing::Paper::AnsiB;
        }
    }
    const auto property = [&model](const QString& name, const QString& value) {
        const bool there = std::any_of(model.properties.begin(), model.properties.end(),
                                       [&name](const doc::CustomProperty& p) { return p.name == name; });
        if (!there && !value.isEmpty()) {
            model.properties.push_back({name, value});
        }
    };
    property(QStringLiteral("DrawnBy"), QString::fromStdString(Settings::global().get<std::string>("drawing.drawnBy", "")));
    property(QStringLiteral("Date"), QDate::currentDate().toString(Qt::ISODate));

    const Busy busy;
    const QString file = choice.model.isEmpty() ? QString() : QFileInfo(choice.model).absoluteFilePath();
    if (!file.isEmpty() && choice.templateFile.isEmpty()) { // dimensions in the units the model is made in
        if (const std::shared_ptr<const doc::PartModel> part = m_partCache->get(file).part) {
            model.units = part->units;
        }
    }
    const QString title = file.isEmpty() ? tr("Drawing%1").arg(++m_drawingCounter) : QFileInfo(file).completeBaseName();
    auto document = std::make_unique<DrawingDocument>(title, std::move(model), *m_partCache);
    DrawingDocument* d = document.get();
    QString error;
    if (!file.isEmpty() && choice.start != NewDrawingChoice::Start::Empty) {
        const bool all = choice.start == NewDrawingChoice::Start::AutoDrawing;
        d->transact(all ? tr("Auto Drawing") : tr("Three Views"), [&](DrawingModel& m) {
            drawing::AutoDrawingOptions options;
            options.paper = choice.templateFile.isEmpty() ? choice.paper : std::optional(m.sheets.front().paper);
            if (!all) {
                options.section = options.isometric = options.dimensions = options.notes = false;
                options.front = drawing::Orientation::Front;
            }
            return drawing::autoDrawing(m, m.sheets.front(), file, d->cache(), options, &error);
        });
    }
    closePristine();
    addDocument(std::move(document));
    if (!error.isEmpty()) {
        QMessageBox::warning(this, tr("New Drawing"), error);
    } else {
        showStatus(d->sheet().views.empty()
                       ? tr("New drawing. Auto Drawing fills it; Model View places single views.")
                       : tr("Drag views and dimensions to move them; double-click them to change them."),
                   10000);
    }
    return d;
}

void MainWindow::openDrawing(const QString& path) {
    const QString absolute = QFileInfo(path).absoluteFilePath();
    if (DocumentView* view = viewOfFile(absolute)) {
        m_documents->setCurrentWidget(view); // already open
        checkFilesOnDisk(view);
        return;
    }
    DrawingDocument* d = nullptr;
    {
        const Busy busy;
        drawing::LoadedDrawing loaded = drawing::loadDrawing(absolute);
        if (!loaded.ok) {
            QApplication::restoreOverrideCursor();
            QMessageBox::warning(this, tr("Open"), loaded.error);
            QApplication::setOverrideCursor(Qt::BusyCursor);
            return;
        }
        closePristine();
        auto document = std::make_unique<DrawingDocument>(QFileInfo(path).completeBaseName(), std::move(loaded.model),
                                                          *m_partCache, absolute);
        d = document.get();
        addDocument(std::move(document));
    }
    addRecentFile(absolute);
    rememberFolder(path);

    // Models that are not there: the views show their last lines. Offer to point at them.
    QStringList missing;
    for (const Sheet& s : d->model().sheets) {
        for (const View& v : s.views) {
            if (v.kind == ViewKind::Model && v.state == drawing::ViewState::Missing && !missing.contains(v.file)) {
                missing << v.file;
            }
        }
    }
    if (!missing.isEmpty() &&
        QMessageBox::question(this, tr("Open"),
                              tr("%n model(s) of %1 could not be found: its views are shown as last saved. Locate them now?",
                                 nullptr, static_cast<int>(missing.size()))
                                  .arg(QFileInfo(path).fileName())) == QMessageBox::Yes) {
        std::map<QString, QString> found;
        for (const QString& file : missing) {
            const QString chosen = QFileDialog::getOpenFileName(this, tr("Locate %1").arg(QFileInfo(file).fileName()),
                                                                QFileInfo(absolute).absolutePath(),
                                                                tr("Parts and assemblies (*.blpart *.blasm)"));
            if (!chosen.isEmpty()) {
                found.emplace(file, QFileInfo(chosen).absoluteFilePath());
            }
        }
        if (!found.empty()) {
            d->transact(tr("Locate Models"), [&found](DrawingModel& m) {
                for (Sheet& s : m.sheets) {
                    for (View& v : s.views) {
                        if (const auto it = found.find(v.file); it != found.end() && v.kind == ViewKind::Model) {
                            v.file = it->second;
                            v.fileId = {}; // taken from the file found
                            v.instead.clear();
                        }
                    }
                }
                return true;
            });
        }
    }
    int dangling = 0;
    for (const Sheet& s : d->model().sheets) {
        dangling += static_cast<int>(std::count_if(s.annotations.begin(), s.annotations.end(), [](const Annotation& n) {
            return n.state == drawing::AnnotationState::Dangling;
        }));
    }
    showStatus(dangling ? tr("Opened %1: %n annotation(s) lost what they were attached to (red).", nullptr, dangling)
                              .arg(QFileInfo(path).fileName())
                        : tr("Opened %1.").arg(QFileInfo(path).fileName()),
               6000);
}

bool MainWindow::saveDrawing(DocumentView* view, bool saveAs) {
    DrawingDocument* d = view->drawing();
    QString path = d->filePath();
    if (saveAs || !drawing::isDrawingFile(path)) {
        const QString model = modelOf(*d); // beside the model, by default
        const QString dir = !path.isEmpty()    ? QFileInfo(path).absolutePath()
                            : !model.isEmpty() ? QFileInfo(model).absolutePath()
                                               : QString::fromStdString(Settings::global().get<std::string>("files.lastDir", ""));
        path = QFileDialog::getSaveFileName(this, tr("Save As"), QDir(dir).filePath(d->title() + QStringLiteral(".bldraw")),
                                            tr("BrokenLiquid drawings (*.bldraw)"));
        if (path.isEmpty()) {
            return false;
        }
        if (!drawing::isDrawingFile(path)) {
            path += QStringLiteral(".bldraw");
        }
    }
    if (!mayWrite(view, path)) {
        return false;
    }
    QString error;
    doc::SavingAs as(*d, path);
    if (!drawing::saveDrawing(d->committed(), path, &error, drawing::thumbnailOf(d->committed()))) {
        QMessageBox::warning(this, tr("Save"), error);
        return false;
    }
    as.saved();
    d->setFilePath(QFileInfo(path).absoluteFilePath());
    d->setTitle(QFileInfo(path).completeBaseName());
    d->markSaved();
    if (m_autosave) {
        m_autosave->remove(d->id());
    }
    addRecentFile(path);
    rememberFolder(path);
    showStatus(tr("Saved %1. The models it shows are in their own files.").arg(QDir::toNativeSeparators(path)));
    updateTabText(view);
    return true;
}

void MainWindow::saveDrawingTemplate() {
    const DrawingDocument* d = activeDrawing();
    if (!d) {
        return;
    }
    finishCommand(false);
    const QString folder = drawingTemplateFolder();
    QDir().mkpath(folder);
    QString path = QFileDialog::getSaveFileName(this, tr("Save As Template"),
                                                QDir(folder).filePath(tr("My template") + QStringLiteral(".bldraw-t")),
                                                tr("Drawing templates (*.bldraw-t)"));
    if (path.isEmpty()) {
        return;
    }
    if (!path.endsWith(QLatin1String(".bldraw-t"), Qt::CaseInsensitive)) {
        path += QStringLiteral(".bldraw-t");
    }
    QString error;
    if (!drawing::saveDrawing(drawing::templateOf(d->model()), path, &error)) {
        QMessageBox::warning(this, tr("Save As Template"), error);
        return;
    }
    showStatus(tr("Saved the template. New Drawing offers it under Template."), 8000);
}

// --- Export and print -----------------------------------------------------------------------------------

void MainWindow::exportDrawing(const QString& wanted) {
    const DrawingDocument* d = activeDrawing();
    if (!d) {
        return;
    }
    finishCommand(false);
    Settings& s = Settings::global();
    const std::vector<std::pair<QString, QString>> formats{{QStringLiteral("pdf"), tr("PDF, all sheets (*.pdf)")},
                                                           {QStringLiteral("dxf"), tr("DXF (*.dxf)")},
                                                           {QStringLiteral("svg"), tr("SVG (*.svg)")},
                                                           {QStringLiteral("png"), tr("PNG picture, 300 dpi (*.png)")}};
    const QString first = !wanted.isEmpty() ? wanted : QString::fromStdString(s.get<std::string>("export.lastDrawingFormat", "pdf"));
    QStringList filters;
    QString selected;
    for (const auto& [extension, text] : formats) {
        if (wanted.isEmpty() || wanted == extension) {
            filters << text;
        }
        if (extension == first) {
            selected = text;
        }
    }
    const QString dir = QString::fromStdString(s.get<std::string>("files.exportDir", s.get<std::string>("files.lastDir", "")));
    QString path = QFileDialog::getSaveFileName(this, tr("Export"), QDir(dir).filePath(d->title() + QLatin1Char('.') + first),
                                                filters.join(QStringLiteral(";;")), &selected);
    if (path.isEmpty()) {
        return;
    }
    QString format = QFileInfo(path).suffix().toLower();
    const bool known = std::any_of(formats.begin(), formats.end(), [&format](const auto& f) { return f.first == format; });
    if (!known || (!wanted.isEmpty() && format != wanted)) {
        for (const auto& [extension, text] : formats) {
            format = text == selected ? extension : format;
        }
        path += QLatin1Char('.') + format;
    }
    s.set("export.lastDrawingFormat", format.toStdString());
    s.set("files.exportDir", QFileInfo(path).absolutePath().toStdString());

    const Busy busy;
    QString error;
    const QStringList written = drawing::exportSheets(d->model(), d->title(), path, &error);
    if (!error.isEmpty()) {
        QApplication::restoreOverrideCursor();
        QMessageBox::warning(this, tr("Export"), error);
        QApplication::setOverrideCursor(Qt::BusyCursor);
        return;
    }
    QStringList off;
    for (const Sheet& sheet : d->model().sheets) {
        if (const QStringList here = drawing::offPaper(d->model(), sheet); !here.isEmpty()) {
            off << tr("%1: %2").arg(sheet.name, here.join(QStringLiteral(", ")));
        }
    }
    showStatus((written.size() == 1 ? tr("Exported %1.").arg(QDir::toNativeSeparators(written.front()))
                                    : tr("Exported %n files, one for each sheet, to %1.", nullptr, static_cast<int>(written.size()))
                                          .arg(QDir::toNativeSeparators(QFileInfo(path).absolutePath()))) +
                   (off.isEmpty() ? QString() : QLatin1Char(' ') + tr("Off the paper, wholly or in part: %1.").arg(off.join(QStringLiteral("; ")))),
               off.isEmpty() ? 8000 : 20000);
}

void MainWindow::printDrawing() {
    const DrawingDocument* d = activeDrawing();
    if (!d) {
        return;
    }
    finishCommand(false);
    std::vector<drawing::Display> sheets;
    for (const Sheet& s : d->model().sheets) {
        sheets.push_back(drawing::displayOf(d->model(), s, d->title()));
    }
    const auto layoutFor = [](const drawing::Display& sheet) {
        const bool landscape = sheet.width > sheet.height;
        const QSizeF upright(std::min(sheet.width, sheet.height), std::max(sheet.width, sheet.height));
        QPageLayout layout(QPageSize(upright, QPageSize::Millimeter, QString(), QPageSize::FuzzyMatch),
                           landscape ? QPageLayout::Landscape : QPageLayout::Portrait, QMarginsF());
        layout.setMode(QPageLayout::FullPageMode);
        return layout;
    };
    QPrinter printer(QPrinter::HighResolution);
    printer.setDocName(d->title());
    printer.setPageLayout(layoutFor(sheets[static_cast<size_t>(d->sheetIndex())]));
    QPrintDialog dialog(&printer, this);
    dialog.setWindowTitle(tr("Print Drawing"));
    dialog.setMinMax(1, static_cast<int>(sheets.size()));
    if (sheets.size() > 1) {
        dialog.setOption(QAbstractPrintDialog::PrintPageRange);
        dialog.setOption(QAbstractPrintDialog::PrintCurrentPage);
    }
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    printer.setFullPage(true); // whatever the dialog made of it: sheets bring their own margins
    std::vector<size_t> pages;
    for (size_t i = 0; i < sheets.size(); ++i) {
        const int number = static_cast<int>(i) + 1;
        const bool range = printer.printRange() == QPrinter::PageRange;
        const bool current = printer.printRange() == QPrinter::CurrentPage;
        if ((!range || (number >= printer.fromPage() && number <= printer.toPage())) &&
            (!current || static_cast<int>(i) == d->sheetIndex())) {
            pages.push_back(i);
        }
    }
    if (pages.empty()) {
        return;
    }
    // The paper picked in the dialog counts. A sheet larger than it is printed smaller only if the
    // user says so: a drawing at another scale than it claims is a trap.
    const QSizeF paper = printer.pageLayout().fullRect(QPageLayout::Millimeter).size();
    const QSizeF chosen(std::min(paper.width(), paper.height()), std::max(paper.width(), paper.height()));
    const auto fits = [&chosen](const drawing::Display& s) {
        return std::min(s.width, s.height) <= chosen.width() + 2.0 && std::max(s.width, s.height) <= chosen.height() + 2.0;
    };
    bool shrink = false;
    if (std::any_of(pages.begin(), pages.end(), [&](size_t i) { return !fits(sheets[i]); })) {
        QMessageBox ask(QMessageBox::Question, tr("Print"), tr("The sheet is larger than the paper."), QMessageBox::Cancel, this);
        const QPushButton* fit = ask.addButton(tr("Fit to Paper"), QMessageBox::AcceptRole);
        const QPushButton* full = ask.addButton(tr("True Size"), QMessageBox::DestructiveRole);
        ask.setInformativeText(tr("Fitted to the paper it is not at the scale in its title block. At true size its edges are cut off."));
        ask.exec();
        if (ask.clickedButton() != fit && ask.clickedButton() != full) {
            return;
        }
        shrink = ask.clickedButton() == fit;
    }
    QPainter painter;
    for (size_t k = 0; k < pages.size(); ++k) {
        const drawing::Display& sheet = sheets[pages[k]];
        // Each sheet the way round it needs.
        printer.setPageOrientation(sheet.width > sheet.height ? QPageLayout::Landscape : QPageLayout::Portrait);
        if (k == 0 ? !painter.begin(&printer) : !printer.newPage()) {
            QMessageBox::warning(this, tr("Print"), tr("The printer could not be started."));
            return;
        }
        drawing::paintPage(painter, sheet, printer.resolution(), printer.pageLayout().fullRect(QPageLayout::Millimeter).size(), shrink);
    }
    painter.end();
    showStatus(tr("Sent %n sheet(s) to %1.", nullptr, static_cast<int>(pages.size())).arg(printer.printerName()), 8000);
}

// --- Edits -------------------------------------------------------------------------------------------------

bool MainWindow::editSheet(const QString& label, const std::function<bool(DrawingModel&, Sheet&)>& change) {
    DrawingDocument* d = activeDrawing();
    if (!d) {
        return false;
    }
    const size_t index = static_cast<size_t>(d->sheetIndex());
    return d->transact(label, [&](DrawingModel& m) { return change(m, m.sheets[index]); });
}

void MainWindow::editSheetItem(const QUuid& id) {
    DrawingDocument* d = activeDrawing();
    const Sheet* home = d ? d->model().sheetOf(id) : nullptr;
    if (!home) {
        return;
    }
    finishCommand(m_command && m_command->keepOnInterrupt());
    if (home->id != d->sheet().id) {
        d->setSheetIndex(static_cast<int>(home - d->model().sheets.data()));
    }
    const Sheet& sheet = d->sheet();
    if (sheet.view(id)) {
        startCommand(std::make_unique<ViewPropertiesCommand>(*this, id));
        return;
    }
    const Annotation* n = sheet.annotation(id);
    if (!n) {
        return;
    }
    switch (n->type) {
    case AnnotationType::Dimension: startCommand(std::make_unique<DimensionCommand>(*this, id)); break;
    case AnnotationType::Note:
    case AnnotationType::HoleCallout:
    case AnnotationType::Balloon: startCommand(std::make_unique<LeaderCommand>(*this, n->type, id)); break;
    case AnnotationType::Sketch:
        startCommand(std::make_unique<SheetSketchCommand>(*this, SheetSketchCommand::Shape::Line, id));
        break;
    case AnnotationType::Table:
        if (n->bom) {
            if (const auto* view = sheet.view(n->view); view && !view->assembly) {
                showStatus(tr("The cut list follows the structural members in the part."));
                return;
            }
            const QStringList kinds{tr("Sub-assemblies as one item"), tr("Parts only")};
            bool ok = false;
            const QString kind = QInputDialog::getItem(this, tr("Bill of Materials"), tr("List:"), kinds,
                                                       n->bomKind == assembly::BomKind::PartsOnly ? 1 : 0, false, &ok);
            if (ok) {
                editSheet(tr("Edit Table"), [&](DrawingModel&, Sheet& s) {
                    s.annotation(id)->bomKind = kind == kinds[1] ? assembly::BomKind::PartsOnly : assembly::BomKind::TopLevel;
                    return true;
                });
            }
        } else if (n->holes) {
            showStatus(tr("The table follows the holes of its view."));
        } else {
            TableDialog dialog(n->cells, this);
            if (dialog.exec() == QDialog::Accepted) {
                editSheet(tr("Edit Table"), [&](DrawingModel&, Sheet& s) {
                    s.annotation(id)->cells = dialog.cells();
                    s.annotation(id)->columns.clear();
                    return true;
                });
            }
        }
        break;
    case AnnotationType::CentreMark:
    case AnnotationType::Centreline: showStatus(tr("Nothing to set here: it follows the model. Delete removes it.")); break;
    }
}

void MainWindow::deleteSheetItems(const QList<QUuid>& ids) {
    DrawingDocument* d = activeDrawing();
    if (!d || ids.isEmpty()) {
        return;
    }
    finishCommand(false);
    int views = 0, annotations = 0;
    for (const QUuid& id : ids) {
        const Sheet* s = d->model().sheetOf(id);
        views += s && s->view(id) ? 1 : 0;
        annotations += s && s->annotation(id) ? 1 : 0;
    }
    const QString label = views > 0 && annotations == 0   ? tr("Delete Views")
                          : annotations > 0 && views == 0 ? tr("Delete Annotations")
                                                          : tr("Delete");
    int removed = 0;
    d->transact(label, [&](DrawingModel& m) {
        removed = drawing::removeItems(m, {ids.begin(), ids.end()});
        return removed > 0;
    });
    if (removed > ids.size()) {
        showStatus(tr("Deleted %n item(s), with what belonged to the views. Undo brings them back.", nullptr, removed), 6000);
    }
}

void MainWindow::updateViews() {
    DrawingDocument* d = activeDrawing();
    if (!d) {
        return;
    }
    finishCommand(false);
    const Busy busy;
    d->regenerate();
    showStatus(tr("Updated: every model opened again and every view drawn afresh."));
}

void MainWindow::openViewModel(const QUuid& view) {
    const DrawingDocument* d = activeDrawing();
    const Sheet* s = d ? d->model().sheetOf(view) : nullptr;
    const View* v = s ? s->view(view) : nullptr;
    if (v && !v->file.isEmpty()) {
        openFile(QString(v->file));
    }
}

// --- Sheets ---------------------------------------------------------------------------------------------------

void MainWindow::editSheetProperties(int sheet) {
    DrawingDocument* d = activeDrawing();
    if (!d) {
        return;
    }
    finishCommand(false);
    const int index = sheet < 0 ? d->sheetIndex() : sheet;
    SheetPropertiesDialog dialog(d->model(), index, this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    d->transact(tr("Sheet Properties"), [&](DrawingModel& m) {
        Sheet& s = m.sheets[static_cast<size_t>(index)];
        const drawing::Box2 before = drawing::formatOf(m, s).area;
        dialog.apply(m, index);
        // On another size the views keep their place relative to the middle.
        const P2 by = drawing::formatOf(m, s).area.middle() - before.middle();
        for (View& v : s.views) {
            v.at = v.at + by;
        }
        for (Annotation& n : s.annotations) {
            if (n.type == AnnotationType::Table) { // in the corner it was in
                const drawing::Box2 now = drawing::formatOf(m, s).area;
                n.place.x += n.place.x > before.middle().x ? now.x1 - before.x1 : now.x0 - before.x0;
                n.place.y += n.place.y > before.middle().y ? now.y1 - before.y1 : now.y0 - before.y0;
            } else if (n.view.isNull()) {
                n.place = n.place + by;
            }
        }
        return true;
    });
}

void MainWindow::addSheet() {
    DrawingDocument* d = activeDrawing();
    if (!d) {
        return;
    }
    finishCommand(false);
    const bool added = d->transact(tr("Add Sheet"), [d](DrawingModel& m) {
        const Sheet& like = m.sheets[static_cast<size_t>(d->sheetIndex())];
        Sheet s;
        s.name = tr("Sheet%1").arg(++m.sheetCount);
        s.paper = like.paper;
        s.portrait = like.portrait;
        s.scale = like.scale;
        s.format = like.format;
        m.sheets.push_back(std::move(s));
        return true;
    });
    if (added) {
        d->setSheetIndex(static_cast<int>(d->model().sheets.size()) - 1);
        showStatus(tr("New sheet. Auto Drawing fills it; Model View places single views."), 6000);
    }
}

void MainWindow::deleteSheet(int sheet) {
    DrawingDocument* d = activeDrawing();
    if (!d || sheet < 0 || sheet >= static_cast<int>(d->model().sheets.size()) || d->model().sheets.size() < 2) {
        return;
    }
    finishCommand(false);
    const QString name = d->model().sheets[static_cast<size_t>(sheet)].name;
    if (d->sheetIndex() == sheet) {
        d->setSheetIndex(sheet > 0 ? sheet - 1 : 1);
    }
    const QUuid shown = d->sheet().id; // stays the one shown
    d->transact(tr("Delete Sheet"), [sheet](DrawingModel& m) {
        m.sheets.erase(m.sheets.begin() + sheet);
        return true;
    });
    const std::vector<Sheet>& left = d->model().sheets;
    const auto it = std::find_if(left.begin(), left.end(), [&shown](const Sheet& s) { return s.id == shown; });
    if (it != left.end()) {
        d->setSheetIndex(static_cast<int>(it - left.begin()));
    }
    showStatus(tr("Deleted %1. Undo brings it back.").arg(name));
}

void MainWindow::editTitleBlock() {
    DrawingDocument* d = activeDrawing();
    if (!d) {
        return;
    }
    finishCommand(false);
    TitleBlockDialog dialog(d->model(), d->sheet(), d->title(), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const std::vector<doc::CustomProperty> properties = dialog.properties();
    for (const doc::CustomProperty& p : properties) {
        if (p.name == QLatin1String("DrawnBy")) { // the next drawing starts with it
            Settings::global().set("drawing.drawnBy", p.value.toStdString());
        }
    }
    d->transact(tr("Edit Title Block"), [&](DrawingModel& m) {
        m.properties = properties;
        return true;
    });
    showProperties();
}

void MainWindow::showSheetTabMenu(const QPoint& global, int sheet) {
    DrawingDocument* d = activeDrawing();
    if (!d) {
        return;
    }
    QMenu menu(this);
    QAction* properties = menu.addAction(icon(QStringLiteral("sheet-properties")), tr("Sheet Properties…"));
    QAction* rename = menu.addAction(tr("Rename…"));
    properties->setEnabled(sheet >= 0);
    rename->setEnabled(sheet >= 0);
    menu.addSeparator();
    QAction* add = menu.addAction(icon(QStringLiteral("add-sheet")), tr("Add Sheet"));
    QAction* remove = menu.addAction(icon(QStringLiteral("delete")), tr("Delete Sheet"));
    remove->setEnabled(sheet >= 0 && d->model().sheets.size() > 1);
    const QAction* chosen = menu.exec(global);
    if (!chosen) {
        return;
    }
    if (chosen == properties) {
        editSheetProperties(sheet);
    } else if (chosen == rename) {
        bool ok = false;
        const QString name = QInputDialog::getText(this, tr("Rename Sheet"), tr("Name:"), QLineEdit::Normal,
                                                   d->model().sheets[static_cast<size_t>(sheet)].name, &ok);
        if (ok && !name.trimmed().isEmpty()) {
            d->transact(tr("Rename"), [&](DrawingModel& m) {
                m.sheets[static_cast<size_t>(sheet)].name = name.trimmed();
                return true;
            });
        }
    } else if (chosen == add) {
        addSheet();
    } else if (chosen == remove) {
        deleteSheet(sheet);
    }
}

void MainWindow::showSheetMenu(const QPoint& global, const SheetHit& hit) {
    DrawingDocument* d = activeDrawing();
    if (!d) {
        return;
    }
    SheetView* sheets = m_activeView->sheets();
    const QList<QUuid> ids = sheets->selection();
    const Sheet& sheet = d->sheet();
    const View* view = ids.size() == 1 ? sheet.view(ids.front()) : nullptr;
    const Annotation* note = ids.size() == 1 ? sheet.annotation(ids.front()) : nullptr;
    QMenu menu(this);
    const auto registered = [this, &menu](const char* id) { menu.addAction(m_registry->action(QString::fromLatin1(id))); };
    if (ids.isEmpty()) {
        registered("view.fit");
        registered("view.zoomArea");
        menu.addSeparator();
        for (const char* id : {"drawing.modelView", "annotate.dimension", "annotate.note"}) {
            registered(id);
        }
        menu.addSeparator();
        for (const char* id : {"annotate.arrange", "drawing.update"}) {
            registered(id);
        }
        menu.addSeparator();
        for (const char* id : {"sheet.titleBlock", "sheet.properties", "sheet.add"}) {
            registered(id);
        }
        menu.exec(global);
        return;
    }
    if (view || note) {
        connect(menu.addAction(view ? tr("View Properties") : tr("Edit")), &QAction::triggered, this,
                [this, id = ids.front()] { editSheetItem(id); });
    }
    if (view) {
        QAction* open = menu.addAction(icon(QStringLiteral("open")), tr("Open Model"));
        open->setEnabled(view->state != drawing::ViewState::Missing);
        connect(open, &QAction::triggered, this, [this, id = view->id] { openViewModel(id); });
        if (view->kind == ViewKind::Projected || view->kind == ViewKind::Section) {
            QAction* align = menu.addAction(tr("In Line With Its Parent"));
            align->setCheckable(true);
            align->setChecked(view->aligned);
            connect(align, &QAction::triggered, this, [this, id = view->id](bool on) {
                editSheet(on ? tr("Align View") : tr("Free View"), [&](DrawingModel&, Sheet& s) {
                    s.view(id)->aligned = on;
                    return true;
                });
            });
        }
        menu.addSeparator();
        for (const char* id : {"drawing.projected", "drawing.section", "drawing.detail"}) {
            registered(id);
        }
        menu.addSeparator();
        for (const char* id : {"annotate.modelDimensions", "annotate.holeTable", "annotate.autoBalloon"}) {
            registered(id);
        }
        if (isAnnotated(sheet, view->id)) {
            registered("annotate.arrange");
        }
    } else if (std::any_of(ids.begin(), ids.end(), [&sheet](const QUuid& id) { return sheet.annotation(id) != nullptr; })) {
        registered("annotate.arrange");
    }
    menu.addSeparator();
    connect(menu.addAction(icon(QStringLiteral("delete")), tr("Delete")), &QAction::triggered, this,
            [this, ids] { deleteSheetItems(ids); });
    menu.exec(global);
    Q_UNUSED(hit);
}

void MainWindow::showDrawingIssues() {
    const DrawingDocument* d = activeDrawing();
    if (!d) {
        return;
    }
    QStringList lines;
    std::vector<QUuid> gone;
    for (const Sheet& s : d->model().sheets) {
        for (const View& v : s.views) {
            if (v.state != drawing::ViewState::Ok) {
                lines << QStringLiteral("<p><b>%1, %2</b>: %3</p>").arg(s.name.toHtmlEscaped(), v.name.toHtmlEscaped(), v.message.toHtmlEscaped());
            }
        }
        for (const Annotation& n : s.annotations) {
            if (n.state != drawing::AnnotationState::Ok) {
                const View* v = s.view(n.view);
                const QString text = drawing::textOf(d->model(), s, n);
                lines << QStringLiteral("<p><b>%1, %2%3</b>: %4</p>")
                             .arg(s.name.toHtmlEscaped(), v ? v->name.toHtmlEscaped() + QStringLiteral(", ") : QString(),
                                  annotationName(n) + (text.isEmpty() ? QString() : QStringLiteral(" “%1”").arg(text.left(40).toHtmlEscaped())),
                                  n.message.toHtmlEscaped());
                if (n.state == drawing::AnnotationState::Dangling) {
                    gone.push_back(n.id);
                }
            }
        }
    }
    QMessageBox box(QMessageBox::Information, tr("Rebuild Issues"),
                    lines.isEmpty() ? tr("Every view shows its model, and every annotation is attached.")
                                    : lines.mid(0, 20).join(QString()) +
                                          (lines.size() > 20 ? tr("<p>… and %1 more.</p>").arg(lines.size() - 20) : QString()),
                    QMessageBox::Ok, this);
    QPushButton* remove = gone.empty() ? nullptr : box.addButton(tr("Delete What Is Dangling"), QMessageBox::ActionRole);
    box.exec();
    if (remove && box.clickedButton() == remove) {
        activeDrawing()->transact(tr("Delete"), [&gone](DrawingModel& m) { return drawing::removeItems(m, gone) > 0; });
        showStatus(tr("Deleted %n annotation(s). Auto Dimension adds what is missing now.", nullptr, static_cast<int>(gone.size())), 6000);
    }
}

// --- Demos -------------------------------------------------------------------------------------------------------

void MainWindow::runDrawingDemo(const QString& demo) {
    // Of the part or assembly given on the command line, else of the bracket the part demo makes.
    static const QTemporaryDir folder; // removed when the app closes
    if (doc::Document* part = activeDocument(); part && part->filePath().isEmpty()) {
        runDemo(QStringLiteral("part-hole"));
        const QString path = folder.filePath(QStringLiteral("bracket.blpart"));
        QString error;
        if (!doc::savePart(part->model(), path, &error)) {
            spdlog::error("demo drawing: {}", error.toStdString());
            return;
        }
        part->setFilePath(path);
        part->setTitle(QStringLiteral("bracket"));
        part->markSaved();
    }
    if (demo == QLatin1String("drawing-new")) {
        newDrawing(); // modal: the smoke test takes its picture
        return;
    }
    NewDrawingChoice choice;
    choice.model = m_activeView->base()->filePath();
    choice.standard = demo == QLatin1String("drawing-ansi") ? drawing::DraftingStandard::Ansi : drawing::DraftingStandard::Iso;
    DrawingDocument* d = createDrawing(choice);
    if (!d) {
        return;
    }
    spdlog::info("demo drawing: {} views, {} annotations", d->sheet().views.size(), d->sheet().annotations.size());
    if (demo == QLatin1String("drawing-title")) {
        QTimer::singleShot(0, this, [this] { editTitleBlock(); });
    } else if (demo == QLatin1String("drawing-properties")) {
        QTimer::singleShot(0, this, [this] { editSheetProperties(); });
    } else if (demo == QLatin1String("drawing-table")) {
        QTimer::singleShot(0, this, [this] { m_registry->trigger(QStringLiteral("annotate.table")); });
    } else if (demo == QLatin1String("drawing-export")) { // next to the picture
        for (const char* format : {"pdf", "dxf", "svg"}) {
            QString error;
            const QString to = QString(m_smokeOut).replace(QLatin1String(".png"), QLatin1Char('.') + QLatin1String(format));
            const QStringList files = drawing::exportSheets(d->model(), d->title(), to, &error);
            spdlog::info("demo drawing-export: {} {}", files.join(QLatin1String(", ")).toStdString(), error.toStdString());
        }
        d->setFilePath(QString(m_smokeOut).replace(QLatin1String(".png"), QLatin1String(".bldraw")));
        saveDocument(m_activeView, false);
    } else if (demo == QLatin1String("drawing-issues")) {
        runDrawingIssuesDemo(*d);
    } else if (demo != QLatin1String("drawing") && demo != QLatin1String("drawing-ansi") && demo != QLatin1String("drawing-assembly")) {
        QTimer::singleShot(100, this, [this, demo, d] { runSheetDemo(demo, *d); }); // once the sheet is shown
    }
}

// The part changes under the drawing: what a dimension held on to is gone.
void MainWindow::runDrawingIssuesDemo(DrawingDocument& d) {
    const QString file = d.sheet().views.front().file;
    openFile(file);
    doc::Document* part = activeDocument();
    if (!part) {
        return;
    }
    QUuid hole;
    for (const doc::Feature& f : part->model().features) {
        hole = f.type == doc::FeatureType::Hole ? f.id : hole;
    }
    part->transact("Delete hole", [&](doc::PartModel& m) {
        std::erase_if(m.features, [&](const doc::Feature& f) { return f.id == hole; });
        return true;
    });
    saveDocument(m_activeView, false);
    for (DocumentView* v : views()) {
        if (v->drawing() == &d) {
            m_documents->setCurrentWidget(v);
        }
    }
    int bad = 0;
    for (const Annotation& n : d.sheet().annotations) {
        bad += n.state != drawing::AnnotationState::Ok;
    }
    spdlog::info("demo drawing-issues: {} of {} annotations need a look", bad, d.sheet().annotations.size());
    showDrawingIssues();
}

// The commands on a sheet, clicked as a user would. The picture shows them before the last click.
void MainWindow::runSheetDemo(const QString& demo, DrawingDocument& d) {
    if (d.sheet().views.empty()) {
        spdlog::error("demo {}: there is no view to work on", demo.toStdString());
        return;
    }
    SheetView* sheets = m_activeView->sheets();
    const auto hitAt = [sheets](P2 p) { return sheets->hitAt(sheets->toPixel(p)); };
    const auto move = [&](P2 p) {
        if (SheetTool* tool = sheets->tool()) {
            tool->sheetMoved(hitAt(p));
        }
    };
    const auto click = [&](P2 p) {
        move(p);
        if (SheetTool* tool = sheets->tool()) {
            tool->sheetClicked(hitAt(p));
        }
    };
    const View front = d.sheet().views.front();
    const drawing::Box2 box = front.box();
    const drawing::Box2 area = drawing::formatOf(d.model(), d.sheet()).area;
    // The middle of the first line that fits, on the sheet.
    const auto middleOf = [](const View& v, const std::function<bool(const drawing::ViewLine&)>& fits) -> std::optional<P2> {
        for (const drawing::ViewLine& l : v.projection->lines) {
            if (l.kind == drawing::LineKind::Visible && fits(l)) {
                return v.toSheet(l.curve.at(0.5));
            }
        }
        return std::nullopt;
    };
    const P2 free{area.x0 + 0.6 * area.width(), area.y0 + 0.3 * area.height()};
    if (demo == QLatin1String("drawing-dimension") || demo == QLatin1String("drawing-dimension-edit")) {
        d.transact(QStringLiteral("Delete"), [](DrawingModel& m) {
            m.sheets.front().annotations.clear();
            return true;
        });
        m_registry->trigger(QStringLiteral("annotate.dimension"));
        const auto left = middleOf(front, [&](const drawing::ViewLine& l) { return std::abs(l.curve.a.x - l.curve.b.x) < 1e-6 && l.curve.box().x0 < front.projection->box.x0 + 1e-6; });
        const auto right = middleOf(front, [&](const drawing::ViewLine& l) { return std::abs(l.curve.a.x - l.curve.b.x) < 1e-6 && l.curve.box().x1 > front.projection->box.x1 - 1e-6; });
        if (left && right) {
            click(*left);
            click(*right);
            move({0.5 * (box.x0 + box.x1), box.y0 - 12.0});
            if (demo.endsWith(QLatin1String("-edit"))) {
                click({0.5 * (box.x0 + box.x1), box.y0 - 12.0});
                finishCommand(true);
                if (!d.sheet().annotations.empty()) {
                    editSheetItem(d.sheet().annotations.back().id);
                }
            }
        }
    } else if (demo == QLatin1String("drawing-section")) {
        m_registry->trigger(QStringLiteral("drawing.section"));
        click({0.5 * (box.x0 + box.x1), box.y1 + 4.0});
        click({0.5 * (box.x0 + box.x1), box.y0 - 4.0});
        move(free);
    } else if (demo == QLatin1String("drawing-detail")) {
        m_registry->trigger(QStringLiteral("drawing.detail"));
        click({box.x0 + 2.0, box.y0 + 2.0});
        click({box.x0 + 12.0, box.y0 + 2.0});
        move(free);
    } else if (demo == QLatin1String("drawing-projected")) {
        sheets->setSelection({front.id});
        m_registry->trigger(QStringLiteral("drawing.projected"));
        move({box.x1 + 60.0, 0.5 * (box.y0 + box.y1)});
    } else if (demo == QLatin1String("drawing-model-view")) {
        m_registry->trigger(QStringLiteral("drawing.modelView"));
        move(free);
    } else if (demo == QLatin1String("drawing-palette")) { // a view dragged in from the View Palette
        m_resources->setCurrentIndex(2);
        auto mime = std::make_unique<QMimeData>();
        mime->setData(QString::fromLatin1(SheetView::kViewMime), QByteArray::number(static_cast<int>(drawing::Orientation::Isometric)));
        QDragEnterEvent enter(sheets->toPixel(front.at).toPoint(), Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(sheets, &enter);
        QDragMoveEvent over(sheets->toPixel(free).toPoint(), Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(sheets, &over);
        QDropEvent drop(sheets->toPixel(free), Qt::CopyAction, mime.get(), Qt::LeftButton, Qt::NoModifier);
        QApplication::sendEvent(sheets, &drop);
    } else if (demo == QLatin1String("drawing-drag")) { // the front view, then a dimension of it
        const auto mouse = [sheets](QEvent::Type type, P2 p) {
            const QPointF at = sheets->toPixel(p);
            QMouseEvent e(type, at, sheets->mapToGlobal(at), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton, Qt::NoModifier);
            QApplication::sendEvent(sheets, &e);
        };
        const auto drag = [&](P2 from, P2 by) {
            mouse(QEvent::MouseButtonPress, from);
            for (int i = 1; i <= 10; ++i) {
                mouse(QEvent::MouseMove, from + by * (0.1 * i));
            }
            mouse(QEvent::MouseButtonRelease, from + by);
        };
        if (const auto line = middleOf(front, [](const drawing::ViewLine&) { return true; })) {
            drag(*line, {-25.0, 15.0});
        }
        for (const Annotation& n : d.sheet().annotations) {
            if (n.type == AnnotationType::Dimension && n.view == front.id) {
                drag(drawing::originOf(d.sheet(), n) + n.place, {0.0, -10.0});
                break;
            }
        }
    } else if (demo == QLatin1String("drawing-view")) {
        editSheetItem(front.id);
    } else if (demo == QLatin1String("drawing-note")) {
        m_registry->trigger(QStringLiteral("annotate.note"));
        if (auto* text = m_panel->findChild<QPlainTextEdit*>()) {
            text->setPlainText(tr("BREAK SHARP EDGES\n{Material}"));
        }
        if (const auto line = middleOf(front, [](const drawing::ViewLine&) { return true; })) {
            click(*line);
        }
        move(free);
    } else if (demo == QLatin1String("drawing-callout") || demo == QLatin1String("drawing-assembly-balloon")) {
        m_registry->trigger(demo.endsWith(QLatin1String("balloon")) ? QStringLiteral("annotate.balloon") : QStringLiteral("annotate.holeCallout"));
        for (const View& v : d.committed().sheets.front().views) {
            if (const auto line = middleOf(v, [](const drawing::ViewLine& l) { return l.curve.isCircle(); })) {
                click(*line);
                break;
            }
        }
        move(free);
    } else if (demo == QLatin1String("drawing-sketch")) {
        m_registry->trigger(QStringLiteral("sheet.rectangle"));
        click(free);
        click({free.x + 40.0, free.y + 20.0});
        m_registry->trigger(QStringLiteral("sheet.circle"));
        click({free.x + 20.0, free.y + 10.0});
        move({free.x + 28.0, free.y + 10.0});
    } else if (demo == QLatin1String("drawing-sheets")) { // three, then the first goes: the last stays shown
        addSheet();
        m_registry->trigger(QStringLiteral("drawing.threeViews"));
        addSheet();
        m_registry->trigger(QStringLiteral("drawing.auto"));
        const QUuid shown = d.sheet().id;
        deleteSheet(0);
        if (d.model().sheets.size() != 2 || d.sheet().id != shown) {
            spdlog::error("demo drawing-sheets: another sheet is shown");
        }
    } else if (demo == QLatin1String("drawing-centres")) {
        d.transact(QStringLiteral("Delete"), [](DrawingModel& m) {
            m.sheets.front().annotations.clear();
            return true;
        });
        m_registry->trigger(QStringLiteral("annotate.centreMark"));
        const std::vector<View> views = d.sheet().views;
        for (const View& v : views) {
            click({v.box().x1 - 2.5, v.box().y1 - 2.5}); // beside the lines
        }
    } else {
        spdlog::error("demo drawing: there is no {}", demo.toStdString());
    }
    spdlog::info("demo {}: {} views, {} annotations", demo.toStdString(), d.sheet().views.size(), d.sheet().annotations.size());
}

} // namespace bl::ui
