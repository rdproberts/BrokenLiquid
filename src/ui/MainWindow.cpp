#include "ui/MainWindow.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/Context.h"
#include "assembly/AssemblyExchange.h"
#include "assembly/AssemblyFile.h"
#include "assembly/Bom.h"
#include "assembly/Urdf.h"
#include "assistant/DemoServer.h"
#include "python/Host.h"
#include "ui/AnalysisCommand.h"
#include "ui/AssemblyTreePanel.h"
#include "ui/board/BoardPage.h"
#include "ui/board/FinishDialogs.h"
#include "ui/electrical/SheetCanvas.h"
#include "ui/board/BoardTreePanel.h"
#include "ui/board/FootprintDialog.h"
#include "ui/board/PinPicker.h"
#include "ui/board/LibraryDialog.h"
#include "board/AssemblyForm.h"
#include "board/BoardDocument.h"
#include "board/GerberView.h"
#include "board/read/Parts.h"
#include "ui/board/ImportParts.h"
#include "ui/AssistantLink.h"
#include "ui/AssistantPanel.h"

#include "bl/Version.h"
#include "core/CrashHandler.h"
#include "core/Log.h"
#include "core/Paths.h"
#include "core/ProcessInfo.h"
#include "core/Settings.h"
#include "doc/Autosave.h"
#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/Thumbnail.h"
#include "doc/Rebuild.h"
#include "drawing/Package.h"
#include "drawing/DrawingDocument.h"
#include "drawing/DrawingFile.h"
#include "kernel/Naming.h"
#include "kernel/Measure.h"
#include "kernel/ShapeInfo.h"
#include "ui/CommandBar.h"
#include "ui/Callout.h"
#include "ui/CommandRegistry.h"
#include "ui/ConfirmCorner.h"
#include "ui/DocumentView.h"
#include "ui/Manufacturing.h"
#include "ui/Share.h"
#include "ui/DrawingTreePanel.h"
#include "ui/DraftCommand.h"
#include "ui/EdgeFeatureCommand.h"
#include "ui/ExtrudeCommand.h"
#include "ui/RevolveCommand.h"
#include "ui/FeatureTreePanel.h"
#include "ui/HomePage.h"
#include "ui/LengthHandle.h"
#include "ui/LongOperations.h"
#include "ui/Icons.h"
#include "ui/MeasureCommand.h"
#include "ui/MirrorCommand.h"
#include "ui/PatternCommand.h"
#include "ui/HoleCommand.h"
#include "ui/MaterialDialog.h"
#include "ui/RenderingDialog.h"
#include "ui/RebuildIssuesDialog.h"
#include "ui/AxisPointCommand.h"
#include "ui/BodyCommand.h"
#include "ui/SplitScaleCommand.h"
#include "ui/FaceEditCommand.h"
#include "ui/CsysCommand.h"
#include "ui/electrical/ConnectionCommand.h"
#include "ui/electrical/ConnectionMarker.h"
#include "ui/electrical/ConnectorTools.h"
#include "ui/EquationsDialog.h"
#include "ui/ConfigurationsDialog.h"
#include "ui/SweepLoftCommand.h"
#include "ui/SurfaceCommand.h"
#include "ui/OptionsDialog.h"
#include "ui/Controller.h"
#include "ui/PlaneCommand.h"
#include "ui/PropertyPanel.h"
#include "ui/ResourcePane.h"
#include "ui/SectionCommand.h"
#include "ui/SheetView.h"
#include "ui/PrimitiveCommand.h"
#include "ui/SheetMetalCommand.h"
#include "ui/PlasticCommand.h"
#include "ui/PythonConsole.h"
#include "ui/WeldCommand.h"
#include "ui/CurveCommand.h"
#include "ui/RibDomeCommand.h"
#include "ui/JointCommand.h"
#include "ui/ThreadCommand.h"
#include "ui/EmbossCommand.h"
#include "ui/ShellCommand.h"
#include "ui/SketchEditor.h"
#include "ui/ViewHud.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRep_Tool.hxx>
#include <gp_Lin.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <BRep_Builder.hxx>
#include <Quantity_Color.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Face.hxx>
#include <gp_Trsf.hxx>

#include <spdlog/spdlog.h>

#include <QAbstractSpinBox>
#include <QActionGroup>
#include <QApplication>
#include <QCloseEvent>
#include <QColorDialog>
#include <QComboBox>
#include <QCompleter>
#include <QDateTime>
#include <QDesktopServices>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QInputDialog>
#include <QKeyEvent>
#include <QFileInfo>
#include <QFileSystemWatcher>
#include <QFutureWatcher>
#include <QLabel>
#include <QLineEdit>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMimeData>
#include <QMouseEvent>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QScopedValueRollback>
#include <QShortcut>
#include <QStackedWidget>
#include <QStatusBar>
#include <QStringListModel>
#include <QTabBar>
#include <QTabWidget>
#include <QTemporaryDir>
#include <QTimer>
#include <QTreeWidget>
#include <QToolBar>
#include <QToolButton>
#include <QUrl>
#include <QVBoxLayout>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <cstring>
#include <cmath>
#include <cstdlib>
#include <numbers>
#include <string>

namespace bl::ui {

namespace {

// Hands the events of the whole application to a function first.
class KeyFilter : public QObject {
public:
    KeyFilter(std::function<bool(QObject*, QEvent*)> filter, QObject* parent) : QObject(parent), m_filter(std::move(filter)) {}

protected:
    bool eventFilter(QObject* watched, QEvent* event) override { return m_filter(watched, event); }

private:
    std::function<bool(QObject*, QEvent*)> m_filter;
};

// Windows does not tell B.blpart from b.blpart.
bool isSameFile(const QString& a, const QString& b) {
    return !a.isEmpty() && !b.isEmpty() &&
           QFileInfo(a).absoluteFilePath().compare(QFileInfo(b).absoluteFilePath(), Qt::CaseInsensitive) == 0;
}

// Symbols and footprints, once circuit boards are turned on.
bool isPartFile(const QString& path) {
    return Settings::global().get<bool>("ui.previewBoards", false) && board::read::libraryFile(path);
}

// Gerber and drill files, likewise.
bool isArtwork(const QString& path) {
    return Settings::global().get<bool>("ui.previewBoards", false) && board::gerberFile(path);
}

bool isOpenable(const QString& path) {
    return python::documentTypes().forFile(path) || doc::isImportFile(path) || doc::isOutlineFile(path) || isArtwork(path) || isPartFile(path);
}

QString q(const std::string& s) { return QString::fromStdString(s); }

// Commands that act on an open document; disabled on the Home screen.
const char* const kDocumentCommands[] = {
    "file.share", "file.slicer", "file.scan", "file.board",
    "file.close", "insert.body", "view.fit", "view.zoomArea", "view.previous", "view.section", "view.front",
    "view.turnLeft", "view.turnRight", "view.turnUp", "view.turnDown", "view.turnLeftQuarter", "view.turnRightQuarter",
    "view.turnUpQuarter", "view.turnDownQuarter", "view.zoomIn", "view.zoomOut", "view.orientation", "view.quickBar",
    "edit.feature", "edit.featureSketch", "edit.hide", "edit.showAll", "edit.appearance",
    "view.back", "view.left", "view.right", "view.top", "view.bottom", "view.isometric", "view.dimetric",
    "view.trimetric", "view.normalTo", "view.style.shadedEdges", "view.style.shaded", "view.style.hlr",
    "view.style.hlv", "view.style.wireframe", "evaluate.measure", "evaluate.massProps", "evaluate.check",
    "evaluate.analysis",
    "part.material", "features.equations", "evaluate.issues", "features.axis", "features.point", "features.combine", "features.moveCopy", "features.csys", "features.connection-point", "features.clip-point", "view.pinNumbers", "window.next", "sketch.sketch", "file.save", "file.saveAs", "file.export", "file.exportFace", "features.extrude", "features.extrudeCut", "edit.rebuild",
    "features.revolve", "features.revolveCut", "features.fillet", "features.chamfer", "features.shell", "features.draft", "features.plane",
    "features.mirror", "features.linearPattern", "features.circularPattern", "features.curvePattern",
    "features.planar-surface", "features.extruded-surface", "features.revolved-surface", "features.swept-surface",
    "features.lofted-surface", "features.offset-surface", "features.ruled-surface",
    "features.boundary-surface", "features.patch-surface", "features.knit-surface",
    "features.trim-surface", "features.untrim-surface", "features.extend-surface", "features.thicken-surface",
    "features.fillPattern", "features.hole", "features.sweep",
    "features.sweepCut", "features.loft", "features.loftCut", "features.box", "features.cylinder",
    "features.sphere", "features.cone", "features.torus", "features.spring", "features.pipe",
    "features.base-flange", "features.edge-flange", "features.mitre-flange", "features.tab",
    "features.sketched-bend", "features.hem", "features.jog", "features.sheet-corner",
    "features.flat-pattern", "features.unfold", "features.fold", "features.convert-sheet",
    "features.lip-groove", "features.snap-hook", "features.snap-groove", "features.mounting-boss",
    "features.structural-member", "features.trim-extend", "features.end-cap", "features.gusset",
    "features.rib", "features.web", "features.dome", "features.helix", "features.spiral", "features.projected-curve",
    "features.intersection-curve", "features.thread", "features.emboss", "features.engrave", "features.joint",
    "features.dogbone", "features.split-body", "features.split-face", "features.scale-body",
    "features.push-pull", "features.offset-faces", "features.move-faces",
    "features.replace-face", "features.delete-faces"};

// Of those, the ones that work on any document (assemblies too).
const char* const kAnyDocumentCommands[] = {
    "file.share", "file.slicer",
    "file.close", "file.export", "evaluate.measure", "evaluate.massProps", "view.fit", "view.zoomArea",
    "view.turnLeft", "view.turnRight", "view.turnUp", "view.turnDown", "view.turnLeftQuarter", "view.turnRightQuarter",
    "view.turnUpQuarter", "view.turnDownQuarter", "view.zoomIn", "view.zoomOut", "view.orientation", "view.quickBar",
    "edit.hide", "edit.showAll",
    "view.previous", "view.section", "view.front", "view.back",
    "view.left", "view.right", "view.top", "view.bottom", "view.isometric", "view.dimetric", "view.trimetric",
    "view.normalTo", "view.style.shadedEdges", "view.style.shaded", "view.style.hlr", "view.style.hlv",
    "view.style.wireframe", "window.next", "file.save", "file.saveAs", "edit.rebuild", "evaluate.issues"};

// Commands of assembly documents.
const char* const kAssemblyCommands[] = {"assembly.insert", "assembly.standard", "assembly.mate", "assembly.pattern", "assembly.mirror", "assembly.explode", "assembly.collapse", "assembly.move", "assembly.rotate",
                                         "assembly.interference", "assembly.motion", "assembly.bom"};

// Commands of drawings ...
const char* const kDrawingCommands[] = {
    "drawing.auto", "drawing.threeViews", "drawing.modelView", "drawing.projected", "drawing.section", "drawing.detail",
    "drawing.update", "annotate.dimension", "annotate.modelDimensions", "annotate.auto", "annotate.note",
    "annotate.balloon", "annotate.autoBalloon", "annotate.arrange", "annotate.centreMark", "annotate.centreline", "annotate.holeCallout",
    "annotate.bom", "annotate.holeTable", "annotate.table", "sheet.line", "sheet.rectangle", "sheet.circle", "sheet.properties",
    "sheet.titleBlock", "sheet.add", "sheet.exportPdf", "sheet.exportDxf", "sheet.exportSvg", "sheet.saveTemplate",
    "file.print"};
// ... and those of any document that make sense on a sheet.
const char* const kSheetDocumentCommands[] = {"file.close", "file.save", "file.saveAs", "file.export", "view.fit",
                                              "view.zoomArea", "view.previous", "window.next", "edit.rebuild",
                                              "evaluate.issues", "view.zoomIn", "view.zoomOut", "view.quickBar"};

// Sketch tools: command id -> tool (enabled while a sketch is open).
struct SketchToolDef {
    const char* id;
    SketchEditor::Tool tool;
};
const SketchToolDef kSketchTools[] = {
    {"sketch.dimension", SketchEditor::Tool::Dimension},   {"sketch.line", SketchEditor::Tool::Line},
    {"sketch.centerline", SketchEditor::Tool::Centerline}, {"sketch.rectangle", SketchEditor::Tool::Rectangle},
    {"sketch.centerRectangle", SketchEditor::Tool::CenterRectangle}, {"sketch.circle", SketchEditor::Tool::Circle},
    {"sketch.arc", SketchEditor::Tool::Arc},               {"sketch.tangentArc", SketchEditor::Tool::TangentArc},
    {"sketch.point", SketchEditor::Tool::Point},           {"sketch.slot", SketchEditor::Tool::Slot},
    {"sketch.polygon", SketchEditor::Tool::Polygon},       {"sketch.fillet", SketchEditor::Tool::Fillet},
    {"sketch.spline", SketchEditor::Tool::Spline},         {"sketch.ellipse", SketchEditor::Tool::Ellipse},
    {"sketch.partialEllipse", SketchEditor::Tool::PartialEllipse}, {"sketch.conic", SketchEditor::Tool::Conic},
    {"sketch.text", SketchEditor::Tool::Text},
    {"sketch.trim", SketchEditor::Tool::Trim},             {"sketch.extend", SketchEditor::Tool::Extend},
    {"sketch.offset", SketchEditor::Tool::Offset},         {"sketch.mirror", SketchEditor::Tool::Mirror},
    {"sketch.linearPattern", SketchEditor::Tool::LinearPattern}, {"sketch.circularPattern", SketchEditor::Tool::CircularPattern},
    {"sketch.convert", SketchEditor::Tool::Convert},       {"sketch.doctor", SketchEditor::Tool::Doctor},
    {"sketch.findRelations", SketchEditor::Tool::FindRelations},
};

Units defaultUnits() {
    const Settings& s = Settings::global();
    Units u;
    u.system = units::systemFromName(s.get<std::string>("units.default", "mm")).value_or(UnitSystem::Millimetre);
    u.decimals = std::clamp(s.get<int>("units.decimals", 2), 0, 8);
    return u;
}

kernel::ExportOptions meshSettings() {
    const Settings& s = Settings::global();
    const std::string q = s.get<std::string>("export.meshQuality", "normal");
    kernel::ExportOptions options;
    options.quality = q == "coarse" ? kernel::MeshQuality::Coarse
                                    : q == "fine" ? kernel::MeshQuality::Fine : kernel::MeshQuality::Normal;
    options.tolerance = std::max(s.get<double>("export.meshTolerance", 0.0), 0.0);
    return options;
}

} // namespace

MainWindow::MainWindow(QWidget* parent)
    : QMainWindow(parent), m_registry(std::make_unique<CommandRegistry>(this)),
      m_partCache(std::make_unique<assembly::PartCache>()) {
    setObjectName(QStringLiteral("MainWindow"));
    setWindowTitle(QStringLiteral("BrokenLiquid"));
    setAcceptDrops(true);
    setDockOptions(QMainWindow::AnimatedDocks | QMainWindow::AllowTabbedDocks);
    resize(1500, 920);

    const auto modelView = [](doc::DocumentBase*, QWidget* parent) -> QWidget* {
        return new render::OcctViewer(parent);
    };
    registerDocumentView(doc::DocumentType::Part,
                         {modelView, [this](auto* v, const auto& p) { partOpened(v, p); }, {}, {}});
    registerDocumentView(doc::DocumentType::Assembly,
                         {modelView, [this](auto* v, const auto& p) { assemblyOpened(v, p); },
                          [this](auto* v, const auto& p) { assemblySaved(v, p); }, {}});
    registerDocumentView(doc::DocumentType::Drawing,
                         {[](doc::DocumentBase* d, QWidget* parent) -> QWidget* {
                              return new SheetView(static_cast<drawing::DrawingDocument*>(d), parent);
                          },
                          [this](auto* v, const auto& p) { drawingOpened(v, p); },
                          [this](auto*, const auto& p) {
                              showStatus(tr("Saved %1. The models it shows are in their own files.")
                                             .arg(QDir::toNativeSeparators(p)));
                          },
                          drawingFolder});
    registerDocumentView(board::kBoardType, {boardPage, {}, {}, {}});
    registerElectrical();
    registerCommands();
    registerBoardImport();
    registerRouteBranches();
    loadShortcuts();
    watchLongOperations(this);
    m_contextTimer = new QTimer(this);
    m_contextTimer->setSingleShot(true);
    m_contextTimer->setInterval(0); // once the click is over
    connect(m_contextTimer, &QTimer::timeout, this, &MainWindow::updateContextToolbar);
    m_watcher = new QFileSystemWatcher(this);
    m_diskTimer = new QTimer(this);
    m_diskTimer->setSingleShot(true);
    m_diskTimer->setInterval(300);
    connect(m_diskTimer, &QTimer::timeout, this, [this] { checkFilesOnDisk(); });
    connect(m_watcher, &QFileSystemWatcher::fileChanged, m_diskTimer, qOverload<>(&QTimer::start));
    connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state == Qt::ApplicationActive) {
            m_diskTimer->start();
        }
    });
    buildDocks();
    buildCentral();
    buildMenus();
    buildQuickAccess();
    buildCommandBar();
    buildStatusBar();
    offerPreviews();
    restoreLayout();

    const QString theme = q(Settings::global().get<std::string>("ui.theme", "light"));
    setTheme(theme == QLatin1String("dark") ? ThemeKind::Dark : ThemeKind::Light);

    // Enter / Esc / D drive the running command (PLAN.md 7.3); off while no command runs. While a
    // box of a panel is being typed in, Enter confirms what was typed and Esc puts back what the box
    // had: the command goes on. With nothing new typed Enter is OK again; Ctrl+Enter is OK anyway.
    auto key = [this](const QKeySequence& seq, std::function<void()> fn) {
        auto* shortcut = new QShortcut(seq, this);
        shortcut->setEnabled(false);
        connect(shortcut, &QShortcut::activated, this, std::move(fn));
        m_commandKeys.push_back(shortcut);
    };
    auto enter = [this] {
        if (!(m_command && m_command->enterPressed())) {
            finishCommand(true);
        }
    };
    key(QKeySequence(Qt::Key_Return), enter);
    key(QKeySequence(Qt::Key_Enter), enter);
    for (const QKeySequence& ok : {QKeySequence(Qt::CTRL | Qt::Key_Return), QKeySequence(Qt::CTRL | Qt::Key_Enter)}) {
        key(ok, [this] {
            if (QWidget* box = typingIn()) {
                box->clearFocus(); // what was typed counts
            }
            finishCommand(true);
        });
    }
    // The box takes the key before the shortcut sees it (Qt asks the focus widget first).
    qApp->installEventFilter(new KeyFilter([this](QObject* to, QEvent* event) { return typingKey(to, event); }, this));
    key(QKeySequence(Qt::Key_Escape), [this] {
        if (!(m_command && m_command->escapePressed())) {
            finishCommand(false);
        }
    });
    key(QKeySequence(Qt::Key_D), [this] {
        if (SketchEditor* editor = sketchEditor()) {
            editor->setTool(SketchEditor::Tool::Dimension); // D is Dimension while sketching
        } else if (m_activeView) {
            m_activeView->corner()->moveToCursor();
        }
    });
    key(QKeySequence(QKeySequence::Delete), [this] {
        if (m_command) {
            m_command->deletePressed();
        }
    });

    setActiveView(nullptr);
}

MainWindow::~MainWindow() {
    if (m_assistantDemo.joinable()) {
        delete m_assistants; // its connections close, and the client stops waiting
        m_assistants = nullptr;
        m_assistantDemo.join();
    }
    python::Interpreter::instance().shutdown(); // while what scripts held is still there
    python::Interpreter::instance().setHost(nullptr);
    m_command.reset();
    m_activeConnections.clear();
    // Assemblies detach open parts and release their cache entries on destruction.
    // Once the window's members go, it is too late for its child tabs to do that.
    disconnect(m_documents, nullptr, this, nullptr);
    for (auto* view : views()) {
        view->base()->blockSignals(true);
    }
    delete m_documents;
}

doc::Document* MainWindow::activeDocument() { return m_activeView ? m_activeView->document() : nullptr; }

Units MainWindow::newDocumentUnits() { return defaultUnits(); }

assembly::AssemblyDocument* MainWindow::activeAssembly() { return m_activeView ? m_activeView->assembly() : nullptr; }

Units MainWindow::units() const { return m_activeView ? m_activeView->base()->units() : defaultUnits(); }

void MainWindow::showStatus(const QString& text, int ms) {
    m_said.setRemainingTime(text.isEmpty() ? 0 : ms);
    statusBar()->showMessage(text, ms);
}

void MainWindow::refuse(const QString& text, int ms) {
    showStatus(text, ms);
    // The button of the command being run: the one under the mouse, else one that can be seen.
    const QToolButton* pressed = nullptr;
    if (const QAction* running = m_registry->running()) {
        for (const QToolButton* button : findChildren<QToolButton*>()) {
            if (button->defaultAction() == running && button->isVisible() && (!pressed || button->underMouse())) {
                pressed = button;
            }
        }
    }
    if (!m_callout) {
        m_callout = new Callout(this);
    }
    m_callout->say(text, pressed, m_activeView, ms);
}

bool MainWindow::event(QEvent* event) {
    // The pointer is on a command, or has left one: its description (or nothing) would replace what the
    // user was just told, most often why that very command did not start.
    if (event->type() == QEvent::StatusTip && !m_said.hasExpired()) {
        return true;
    }
    return QMainWindow::event(event);
}

std::vector<DocumentView*> MainWindow::views() const {
    std::vector<DocumentView*> result;
    for (int i = 0; i < m_documents->count(); ++i) {
        if (auto* view = qobject_cast<DocumentView*>(m_documents->widget(i))) {
            result.push_back(view);
        }
    }
    return result;
}

// --- Commands --------------------------------------------------------------------------------------

void MainWindow::registerCommands() {
    CommandRegistry& r = *m_registry;
    using render::DisplayStyle;
    using render::StandardView;

    auto command = [&r](const char* id, const QString& label, const char* iconName, const QKeySequence& key,
                        const QString& tip, std::function<void()> fn) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QString::fromLatin1(iconName);
        s.shortcut = key;
        s.tooltip = tip;
        return r.add(s, std::move(fn));
    };
    // Runs `fn` on the active viewer, if any.
    auto onViewer = [this](std::function<void(render::OcctViewer&)> fn) {
        return [this, fn = std::move(fn)] {
            if (m_activeView && m_activeView->viewer()) {
                fn(*m_activeView->viewer());
            }
        };
    };
    // Zoom commands work on sheets too.
    auto onEither = [this](std::function<void(render::OcctViewer&)> viewer, std::function<void(SheetCanvas&)> sheets) {
        return [this, viewer = std::move(viewer), sheets = std::move(sheets)] {
            if (m_activeView && m_activeView->viewer()) {
                viewer(*m_activeView->viewer());
            } else if (m_activeView && m_activeView->canvas()) {
                sheets(*m_activeView->canvas());
            }
        };
    };

    // File
    command("file.new.part", tr("New Part"), "new-part", QKeySequence::New, tr("Start a new, empty part"),
            [this] { newPart(); });
    command("file.new.assembly", tr("New Assembly"), "new-assembly", QKeySequence(),
            tr("Start a new assembly of parts"), [this] { newAssembly(); });
    command("file.new.drawing", tr("New Drawing"), "new-drawing", QKeySequence(),
            tr("Start a drawing of a part or an assembly"), [this] { newDrawing(); });
    command("file.new.board", tr("New Circuit Board (Preview)"), "new-board", QKeySequence(),
            tr("Start a circuit board. Not finished yet: its files may not open in later versions"), [this] { newBoard(); });
    registerSchematic();
    registerSymbolEditor();
    command("file.makeDrawing", tr("Make Drawing"), "make-drawing", QKeySequence(),
            tr("Make a drawing of this part or assembly"), [this] { makeDrawing(); });
    command("file.open", tr("Open…"), "open", QKeySequence::Open,
            tr("Open a part, an assembly or a drawing, a STEP, IGES, BREP, STL, OBJ or 3MF file as a new part, or a DXF or SVG "
               "file as a sketch"), [this] {
        const QString startDir = q(Settings::global().get<std::string>("files.lastDir", ""));
        const auto& types = python::documentTypes();
        QStringList filters;
        QStringList patterns;
        for (const auto& kind : types.all()) {
            const auto* create = m_registry->action(QStringLiteral("file.new.") + kind.type.key);
            if (!kind.preview || (create && create->isVisible())) {
                filters << kind.filter();
                patterns << kind.pattern();
            }
        }
        if (m_registry->action("file.new.board")->isVisible()) {
            filters << tr("Gerber and drill files (%1)").arg(board::gerberPatterns());
            patterns << board::gerberPatterns();
        }
        const QStringList paths = QFileDialog::getOpenFileNames(
            this, tr("Open"), startDir,
            tr("All supported (%1 %2 *.dxf *.svg);;%3;;STEP, IGES, BREP and mesh files (%2);;"
               "DXF and SVG files (*.dxf *.svg);;All files (*)")
                .arg(patterns.join(QLatin1Char(' ')), doc::importPatterns(), filters.join(QStringLiteral(";;"))));
        openFiles(paths);
    });
    command("file.gerberFolder", tr("Open Gerber Folder…"), "open", QKeySequence(),
            tr("View Gerber and drill layers together"), [this] {
        const auto dir = QFileDialog::getExistingDirectory(this, tr("Open Gerber Folder"));
        if (!dir.isEmpty()) openGerberFiles({dir});
    });
    command("file.close", tr("Close"), "exit", QKeySequence(Qt::CTRL | Qt::Key_W), tr("Close the active document"),
            [this] { closeDocument(m_documents->currentIndex()); });
    command("file.save", tr("Save"), "save", QKeySequence::Save, tr("Save the active document"),
            [this] { saveDocument(m_activeView, false); });
    command("file.saveAs", tr("Save As…"), "save", QKeySequence::SaveAs, tr("Save the active document under a new name"),
            [this] { saveDocument(m_activeView, true); });
    command("file.package", tr("Save Copy with All Files…"), "save", QKeySequence(),
            tr("Copy an assembly or a drawing with every file it uses into one .zip file or a new folder, to pass on"), [this] {
                DocumentView* const view = m_activeView;
                doc::DocumentBase* d = view ? view->base() : nullptr;
                if (!d || ((d->isModified() || d->filePath().isEmpty()) && !saveDocument(view, false))) {
                    return;
                }
                std::vector<DocumentView*> changed; // the copy has files: what is only on the screen would be missing
                QStringList names;
                const auto used = drawing::usedFiles(*d);
                for (DocumentView* other : views()) {
                    const doc::DocumentBase* o = other->base();
                    if (o != d && o->isModified() && !o->filePath().isEmpty() &&
                        std::ranges::any_of(used, [o](const drawing::UsedFile& u) { return QFileInfo(u.path) == QFileInfo(o->filePath()); })) {
                        changed.push_back(other);
                        names << o->title();
                    }
                }
                if (!changed.empty()) {
                    const auto answer = QMessageBox::question(
                        this, tr("Save Copy with All Files"),
                        tr("%1 has changes that are not saved. Save them first, so that they are in the copy?").arg(names.join(QStringLiteral(", "))),
                        QMessageBox::Save | QMessageBox::Ignore | QMessageBox::Cancel, QMessageBox::Save);
                    if (answer == QMessageBox::Cancel ||
                        (answer == QMessageBox::Save && !std::ranges::all_of(changed, [this](DocumentView* v) { return saveDocument(v, false); }))) {
                        return;
                    }
                }
                packageFiles(view);
            });
    command("file.export", tr("Export…"), "export", QKeySequence(),
            tr("Save the visible bodies as STEP, IGES, BREP, STL, OBJ, glTF or 3MF, or a drawing as PDF, DXF, SVG or PNG"),
            [this] { exportDocument(); });
    command("file.share", tr("Share for the Browser…"), "export", QKeySequence(),
            tr("Save the visible bodies in a read-only .blview file on this computer"),
            [this] { shareForBrowser(activeView()); });
    command("file.slicer", tr("Send to Slicer…"), "print", QKeySequence(),
            tr("Open a 3MF of the visible bodies in a registered program"), [this] { sendModel(activeView()); });
    command("file.scan", tr("Point Cloud…"), "scan", QKeySequence(),
            tr("Insert, align or compare a measured scan"), [this] { editScan(activeView()); });
    command("file.board", tr("Import Board…"), "sketch", QKeySequence(),
            tr("Read a Gerber outline and drill holes into a sketch"), [this] { importBoard(activeView()); });
    command("file.print", tr("Print…"), "print", QKeySequence::Print, tr("Print the drawing at its true scale"),
            [this] { activeBoard() ? printPages() : printDrawing(); });
    command("file.exit", tr("Exit"), "exit", QKeySequence(), tr("Close BrokenLiquid"), [this] { close(); });
    command("assembly.insert", tr("Insert Component"), "insert-component", QKeySequence(),
            tr("Add a part to the assembly"), [this] { insertComponent(); });
    command("assembly.standard", tr("Insert Standard Part"), "standard-part", QKeySequence(),
            tr("A screw, nut, washer, pin or bearing of a standard, sized for a hole and mated into it"),
            [this] { startStandardPart(); });
    command("assembly.explode", tr("Exploded View"), "exploded-view", QKeySequence(),
            tr("Move the components apart, step by step, to show how they go together"), [this] { startExplode(); });
    command("assembly.collapse", tr("Explode or Collapse"), "exploded-view", QKeySequence(),
            tr("Show the assembly exploded, or put everything back where its mates hold it"), [this] { toggleExploded(); });
    command("assembly.mate", tr("Mate"), "mate", QKeySequence(),
            tr("Put two components together by a face, edge or plane of each"), [this] { startMate(); });
    command("assembly.pattern", tr("Component Pattern"), "linear-pattern", QKeySequence(),
            tr("Copies of components in a row or round an axis, that follow the ones they copy"),
            [this] { startComponentPattern(static_cast<int>(assembly::ComponentPattern::Kind::Linear)); });
    command("assembly.mirror", tr("Mirror Components"), "mirror", QKeySequence(),
            tr("Copies of components on the other side of a plane"),
            [this] { startComponentPattern(static_cast<int>(assembly::ComponentPattern::Kind::Mirror)); });
    command("assembly.move", tr("Move Component"), "move-component", QKeySequence(),
            tr("Drag components as far as their mates allow"), [this] { startMoveComponent(false); });
    command("assembly.rotate", tr("Rotate Component"), "rotate-component", QKeySequence(),
            tr("Turn components as far as their mates allow"), [this] { startMoveComponent(true); });
    command("assembly.interference", tr("Interference Detection"), "interference", QKeySequence(),
            tr("Find where components run into each other"), [this] { startInterference(); });
    command("assembly.motion", tr("Motion Studies"), "motion", QKeySequence(),
            tr("Drive mates, record motion and plot results"), [this] { startMotion(); });
    command("assembly.bom", tr("Bill of Materials"), "bom", QKeySequence(),
            tr("The parts the assembly is made of, how many of each, and their mass"), [this] { showBom(); });
    command("insert.body", tr("Imported Body…"), "open", QKeySequence(),
            tr("Add the solids of a STEP, IGES, BREP, STL, OBJ or 3MF file to the active part"), [this] {
                const QString startDir = q(Settings::global().get<std::string>("files.lastDir", ""));
                const QString path = QFileDialog::getOpenFileName(this, tr("Insert Imported Body"), startDir,
                                                                  tr("STEP, IGES, BREP and mesh files (%1)").arg(doc::importPatterns()));
                if (!path.isEmpty()) {
                    insertFile(path);
                }
            });

    // Edit / tools
    command("edit.undo", tr("Undo"), "undo", QKeySequence::Undo, tr("Undo the last change"), [this] {
        if (m_command && m_command->handlesUndo()) {
            m_command->undo();
            return;
        }
        finishCommand(false);
        if (doc::DocumentBase* d = m_activeView ? m_activeView->base() : nullptr; d && d->canUndo()) {
            const QString label = d->undoLabel();
            d->undo();
            showStatus(tr("Undo: %1").arg(label));
        }
    });
    command("edit.redo", tr("Redo"), "redo", QKeySequence(Qt::CTRL | Qt::Key_Y), tr("Redo the last undone change"),
            [this] {
                if (m_command && m_command->handlesUndo()) {
                    m_command->redo();
                    return;
                }
                finishCommand(false);
                if (doc::DocumentBase* d = m_activeView ? m_activeView->base() : nullptr; d && d->canRedo()) {
                    const QString label = d->redoLabel();
                    d->redo();
                    showStatus(tr("Redo: %1").arg(label));
                }
            });
    command("edit.rebuild", tr("Rebuild"), "rebuild", QKeySequence(Qt::CTRL | Qt::Key_B),
            tr("Rebuild every feature of the part, or every part of the assembly"), [this] {
                if (assembly::AssemblyDocument* a = activeAssembly()) {
                    a->regenerate();
                    showStatus(tr("Rebuilt: every part read again and the mates solved."));
                    return;
                }
                if (activeDrawing()) {
                    updateViews();
                    return;
                }
                if (doc::Document* d = activeDocument()) {
                    d->regenerate();
                    int errors = 0;
                    for (const doc::Feature& f : d->model().features) {
                        errors += f.state == doc::FeatureState::Error ? 1 : 0;
                    }
                    showStatus(errors ? tr("Rebuilt: %n feature(s) with errors (red in the Feature Tree).", nullptr, errors)
                                      : tr("Rebuilt."));
                }
            });
    command("tools.options", tr("Options…"), "options", QKeySequence(), tr("Application and document settings"),
            [this] { showOptions(); });
    command("window.next", tr("Next Document"), "pane-files", QKeySequence(Qt::CTRL | Qt::Key_Tab),
            tr("Switch to the next open document"), [this] {
                if (m_documents->count() > 1) {
                    m_documents->setCurrentIndex((m_documents->currentIndex() + 1) % m_documents->count());
                }
            });

    // View
    command("view.assistant", tr("Assistant"), "assistant-panel", QKeySequence(),
            tr("Open a conversation in the Assistant panel"), [this] { showAssistantPanel(); });
    command("view.fit", tr("Zoom to Fit"), "view-fit", QKeySequence(Qt::Key_F), tr("Fit the model in the window"),
            onEither([](render::OcctViewer& v) { v.fitAll(); }, [](SheetCanvas& s) { s.fit(); }));
    command("view.zoomArea", tr("Zoom to Area"), "view-zoom-area", QKeySequence(),
            tr("Drag a rectangle to zoom into"),
            onEither(
                [this](render::OcctViewer& v) {
                    v.armZoomArea();
                    showStatus(tr("Drag a rectangle around the area to zoom into."));
                },
                [this](SheetCanvas& s) {
                    s.armZoomArea();
                    showStatus(tr("Drag a rectangle around the area to zoom into."));
                }));
    command("view.previous", tr("Previous View"), "view-previous", QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Z),
            tr("Go back to the previous view orientation and zoom"),
            onEither(
                [this](render::OcctViewer& v) {
                    if (!v.previousView()) {
                        showStatus(tr("No previous view."));
                    }
                },
                [this](SheetCanvas& s) {
                    if (!s.previousView()) {
                        showStatus(tr("No previous view."));
                    }
                }));
    command("view.render", tr("Rendering"), "render", QKeySequence(),
            tr("Appearances, lighting, cameras and path-traced images"), [this] { editRendering(m_activeView); });
    QAction* section = command("view.section", tr("Section View"), "view-section", QKeySequence(),
                               tr("Cut the model open with a plane to see inside"), [this] { toggleSection(); });
    section->setCheckable(true);
    QAction* numbers = command("view.pinNumbers", tr("Pin Numbers"), "", QKeySequence(),
                               tr("Show the numbers of the pins at connection points"), [this] {
                                   showPinNumbers(!pinNumbersShown());
                                   for (DocumentView* view : views()) {
                                       if (view->viewer()) {
                                           view->refreshSketches();
                                       }
                                   }
                               });
    numbers->setCheckable(true);
    numbers->setChecked(pinNumbersShown());

    struct ViewDef {
        const char* id;
        QString label;
        const char* icon;
        int key;
        StandardView view;
    };
    const ViewDef views[] = {
        {"view.front", tr("Front"), "view-front", Qt::Key_1, StandardView::Front},
        {"view.back", tr("Back"), "view-back", Qt::Key_2, StandardView::Back},
        {"view.left", tr("Left"), "view-left", Qt::Key_3, StandardView::Left},
        {"view.right", tr("Right"), "view-right", Qt::Key_4, StandardView::Right},
        {"view.top", tr("Top"), "view-top", Qt::Key_5, StandardView::Top},
        {"view.bottom", tr("Bottom"), "view-bottom", Qt::Key_6, StandardView::Bottom},
        {"view.isometric", tr("Isometric"), "view-iso", Qt::Key_7, StandardView::Isometric},
    };
    for (const ViewDef& v : views) {
        const StandardView sv = v.view;
        command(v.id, v.label, v.icon, QKeySequence(Qt::CTRL | v.key), tr("%1 view").arg(v.label),
                onViewer([sv](render::OcctViewer& viewer) { viewer.setStandardView(sv); }));
    }
    command("view.dimetric", tr("Dimetric"), "view-iso", QKeySequence(), tr("Dimetric view"),
            onViewer([](render::OcctViewer& v) { v.setStandardView(StandardView::Dimetric); }));
    command("view.trimetric", tr("Trimetric"), "view-iso", QKeySequence(), tr("Trimetric view"),
            onViewer([](render::OcctViewer& v) { v.setStandardView(StandardView::Trimetric); }));
    command("view.normalTo", tr("Normal To"), "view-normal", QKeySequence(Qt::CTRL | Qt::Key_8),
            tr("Look straight at the selected planar face"), onViewer([this](render::OcctViewer& v) {
                for (const auto& pick : v.selection()) {
                    if (const auto plane = kernel::planeOfFace(pick.shape)) {
                        v.normalTo(plane->Axis().Direction());
                        return;
                    }
                }
                refuse(tr("Select a flat face first."));
            }));

    struct StyleDef {
        const char* id;
        QString label;
        const char* icon;
        DisplayStyle style;
    };
    const StyleDef styles[] = {
        {"view.style.shadedEdges", tr("Shaded With Edges"), "style-shaded-edges", DisplayStyle::ShadedWithEdges},
        {"view.style.shaded", tr("Shaded"), "style-shaded", DisplayStyle::Shaded},
        {"view.style.hlr", tr("Hidden Lines Removed"), "style-hlr", DisplayStyle::HiddenLinesRemoved},
        {"view.style.hlv", tr("Hidden Lines Visible"), "style-hlv", DisplayStyle::HiddenLinesVisible},
        {"view.style.wireframe", tr("Wireframe"), "style-wireframe", DisplayStyle::Wireframe},
    };
    auto* styleGroup = new QActionGroup(this);
    for (const StyleDef& s : styles) {
        const DisplayStyle ds = s.style;
        QAction* a = command(s.id, s.label, s.icon, QKeySequence(), s.label,
                             onViewer([ds](render::OcctViewer& v) { v.setDisplayStyle(ds); }));
        a->setCheckable(true);
        a->setChecked(ds == DisplayStyle::ShadedWithEdges);
        styleGroup->addAction(a);
    }

    auto* themeGroup = new QActionGroup(this);
    QAction* light = command("view.theme.light", tr("Light Theme"), "theme-light", QKeySequence(), tr("Light theme"),
                             [this] { setTheme(ThemeKind::Light); });
    QAction* dark = command("view.theme.dark", tr("Dark Theme"), "theme-dark", QKeySequence(), tr("Dark theme"),
                            [this] { setTheme(ThemeKind::Dark); });
    for (QAction* a : {light, dark}) {
        a->setCheckable(true);
        themeGroup->addAction(a);
    }

    // Features (Phase 3)
    command("features.extrude", tr("Extrude"), "extrude", QKeySequence(),
            tr("Extrude a sketch into a solid or a thin wall"),
            [this] { startExtrude(false); });
    command("features.extrudeCut", tr("Extrude Cut"), "extrude-cut", QKeySequence(),
            tr("Cut an extruded solid or thin wall out of the bodies"),
            [this] { startExtrude(true); });
    command("features.revolve", tr("Revolve"), "revolve", QKeySequence(),
            tr("Turn a sketch about an axis into a solid or a thin wall"), [this] { startRevolve(false); });
    command("features.revolveCut", tr("Revolve Cut"), "revolve-cut", QKeySequence(),
            tr("Cut a revolved solid or thin wall out of the bodies"),
            [this] { startRevolve(true); });
    command("features.fillet", tr("Fillet"), "fillet", QKeySequence(), tr("Round model edges with a radius"),
            [this] { startEdgeFeature(doc::FeatureType::Fillet); });
    command("features.chamfer", tr("Chamfer"), "chamfer", QKeySequence(), tr("Bevel model edges"),
            [this] { startEdgeFeature(doc::FeatureType::Chamfer); });
    for (size_t i = 0; i < doc::sheetNames.size(); ++i) {
        const auto kind = static_cast<doc::SheetKind>(i);
        const auto icon = SheetMetalCommand::icon(kind).toLatin1();
        command(("features." + icon).constData(), SheetMetalCommand::label(kind), icon.constData(), {},
                tr("Form the sheet using the base flange rules"), [this, kind] {
                    if (sketchEditor()) {
                        finishCommand(true);
                    }
                    if (activeDocument()) {
                        startCommand(std::make_unique<SheetMetalCommand>(*this, kind, m_tree->selectedFeature()));
                    }
                });
    }
    for (size_t i = 0; i < doc::weldNames.size(); ++i) {
        const auto kind = static_cast<doc::WeldKind>(i);
        const auto icon = WeldCommand::icon(kind).toLatin1();
        command(("features." + icon).constData(), WeldCommand::label(kind), icon.constData(), {},
                tr("Build a frame from structural sections"), [this, kind] {
                    if (sketchEditor()) {
                        finishCommand(true);
                    }
                    if (activeDocument()) {
                        startCommand(std::make_unique<WeldCommand>(*this, kind));
                    }
                });
    }
    for (size_t i = 0; i < doc::plasticNames.size(); ++i) {
        const auto kind = static_cast<doc::PlasticKind>(i);
        const auto icon = PlasticCommand::icon(kind).toLatin1();
        command(("features." + icon).constData(), PlasticCommand::label(kind), icon.constData(), {},
                tr("Add a housing feature to the part"), [this, kind] {
                    if (sketchEditor()) {
                        finishCommand(true);
                    }
                    if (activeDocument()) {
                        startCommand(std::make_unique<PlasticCommand>(*this, kind));
                    }
                });
    }
    for (size_t i = 0; i < doc::primitiveNames.size(); ++i) {
        const auto kind = static_cast<doc::PrimitiveKind>(i);
        const QByteArray icon = PrimitiveCommand::icon(kind).toLatin1();
        command(("features." + icon).constData(), PrimitiveCommand::label(kind), icon.constData(), {},
                tr("Make a solid, add it to the bodies it touches or cut it from them"), [this, kind] {
                    if (sketchEditor()) {
                        finishCommand(true);
                    }
                    if (activeDocument()) {
                        startCommand(std::make_unique<PrimitiveCommand>(*this, kind, m_tree->selectedFeature()));
                    }
                });
    }
    using Kind = RibDomeCommand::Kind;
    const auto startWall = [this](Kind kind) {
        if (sketchEditor()) {
            finishCommand(true);
        }
        if (activeDocument()) {
            startCommand(std::make_unique<RibDomeCommand>(*this, kind, m_tree->selectedFeature()));
        }
    };
    command("features.rib", tr("Rib"), "rib", {}, tr("Grow a wall from an open sketch to the body"),
            [startWall] { startWall(Kind::Rib); });
    command("features.web", tr("Web"), "web", {}, tr("Bridge a gap between two walls"),
            [startWall] { startWall(Kind::Web); });
    command("features.dome", tr("Dome"), "dome", {}, tr("Raise or dent flat faces"),
            [startWall] { startWall(Kind::Dome); });
    for (const auto kind : {doc::CurveKind::Helix, doc::CurveKind::Spiral, doc::CurveKind::Projected,
                            doc::CurveKind::Intersection}) {
        static const char* const tips[] = {
            QT_TR_NOOP("A helix rising from a sketch's circle: a path for springs and threads"),
            QT_TR_NOOP("A flat spiral from a sketch's circle"),
            QT_TR_NOOP("Project a sketch onto faces of the model"),
            QT_TR_NOOP("A curve where faces meet a plane or other faces")};
        const QByteArray icon = CurveCommand::icon(kind).toLatin1();
        command(("features." + icon).constData(), CurveCommand::label(kind), icon.constData(), {},
                tr(tips[static_cast<int>(kind)]), [this, kind] {
                    if (sketchEditor()) {
                        finishCommand(true);
                    }
                    if (activeDocument()) {
                        startCommand(std::make_unique<CurveCommand>(*this, kind, m_tree->selectedFeature()));
                    }
                });
    }
    for (const bool engrave : {false, true}) {
        command(engrave ? "features.engrave" : "features.emboss", engrave ? tr("Engrave") : tr("Emboss"),
                engrave ? "engrave" : "emboss", {},
                engrave ? tr("Cut a sketch's shapes or text into a face, or round a cylinder")
                        : tr("Raise a sketch's shapes or text from a face, or round a cylinder"),
                [this, engrave] {
                    if (sketchEditor()) {
                        finishCommand(true);
                    }
                    if (activeDocument()) {
                        startCommand(std::make_unique<EmbossCommand>(*this, engrave, m_tree->selectedFeature()));
                    }
                });
    }
    command("features.thread", tr("Thread"), "thread", {}, tr("Cut a real screw thread on a shaft or in a hole"), [this] {
        if (sketchEditor()) {
            finishCommand(true);
        }
        if (activeDocument()) {
            startCommand(std::make_unique<ThreadCommand>(*this));
        }
    });
    for (const auto kind : {JointCommand::Kind::Joint, JointCommand::Kind::Dogbone}) {
        const bool joint = kind == JointCommand::Kind::Joint;
        command(joint ? "features.joint" : "features.dogbone", joint ? tr("Plate Joint") : tr("Dogbones"),
                joint ? "joint" : "dogbone", {},
                joint ? tr("Cut fingers, or tabs and slots, where two plates run into each other")
                      : tr("Relieve inside corners so square parts fit a milled pocket"),
                [this, kind] {
                    if (readyForBodyFeature()) {
                        startCommand(std::make_unique<JointCommand>(*this, kind));
                    }
                });
    }
    command("features.shell", tr("Shell"), "shell", QKeySequence(),
            tr("Hollow a body out, leaving the picked faces open"), [this] { startShell(); });
    command("features.draft", tr("Draft"), "draft", QKeySequence(),
            tr("Tilt faces by an angle so the part comes out of a mould"), [this] { startDraft(); });
    command("features.plane", tr("Plane"), "plane", QKeySequence(),
            tr("Add a reference plane at a distance from another plane or a flat face"), [this] { startPlane(); });
    command("features.axis", tr("Axis"), "axis", QKeySequence(),
            tr("Add a reference axis along an edge or face, where two planes cross, or through two points"),
            [this] { startCommand(std::make_unique<AxisPointCommand>(*this, doc::FeatureType::Axis)); });
    command("features.point", tr("Point"), "point", QKeySequence(),
            tr("Add a reference point on a corner, edge or face, or at typed coordinates"),
            [this] { startCommand(std::make_unique<AxisPointCommand>(*this, doc::FeatureType::Point)); });
    const auto splitScale = [this](doc::FeatureType type) {
        if (readyForBodyFeature()) {
            startCommand(std::make_unique<SplitScaleCommand>(*this, type));
        }
    };
    command("features.split-body", tr("Split Body"), "split-body", QKeySequence(),
            tr("Divide bodies with a plane, flat face or sketch and choose the pieces to keep"),
            [splitScale] { splitScale(doc::FeatureType::SplitBody); });
    command("features.split-face", tr("Split Face"), "split-face", QKeySequence(),
            tr("Divide selected faces with a plane or projected sketch"),
            [splitScale] { splitScale(doc::FeatureType::SplitFace); });
    command("features.scale-body", tr("Scale Body"), "scale-body", QKeySequence(),
            tr("Scale bodies uniformly or along X, Y and Z"),
            [splitScale] { splitScale(doc::FeatureType::Scale); });
    for (size_t i = 0; i < doc::faceEditKeys.size(); ++i) {
        const auto kind = static_cast<doc::FaceEditKind>(i);
        const auto icon = FaceEditCommand::icon(kind).toLatin1();
        command(("features." + icon).constData(), FaceEditCommand::label(kind), icon.constData(), {},
                tr("Change selected faces on a modelled or imported body"), [this, kind] {
                    if (readyForBodyFeature()) {
                        startCommand(std::make_unique<FaceEditCommand>(*this, kind));
                    }
                });
    }
    command("features.combine", tr("Combine"), "combine", QKeySequence(),
            tr("Join bodies, cut bodies out of another, or keep only what they share"),
            [this] { startBodyFeature(doc::FeatureType::Combine); });
    command("features.moveCopy", tr("Move/Copy Body"), "move-copy", QKeySequence(),
            tr("Move or turn bodies, or put copies of them somewhere else"),
            [this] { startBodyFeature(doc::FeatureType::Move); });
    command("features.csys", tr("Coordinate System"), "csys", QKeySequence(),
            tr("Add a coordinate system: an origin with X and Z directions, for mass properties and exports"),
            [this] { startCommand(std::make_unique<CsysCommand>(*this)); });
    command("features.connection-point", tr("Connection Point"), "connection-point", QKeySequence(),
            tr("Say where wires go into a connector: one pin, or rows of them from two clicks and a count"),
            [this] { startCommand(std::make_unique<ConnectionCommand>(*this, doc::ConnectionKind::Pins)); });
    command("features.clip-point", tr("Clip Point"), "clip-point", QKeySequence(),
            tr("Say where wires pass through a clip, and how thick a bundle it holds"),
            [this] { startCommand(std::make_unique<ConnectionCommand>(*this, doc::ConnectionKind::Clip)); });
    command("features.mirror", tr("Mirror"), "mirror", QKeySequence(),
            tr("Mirror bodies about a plane or a flat face"), [this] { startMirror(); });
    command("features.linearPattern", tr("Linear Pattern"), "linear-pattern", QKeySequence(),
            tr("Copy features or bodies in rows along one or two directions"),
            [this] { startPattern(doc::PatternType::Linear); });
    command("features.circularPattern", tr("Circular Pattern"), "circular-pattern", QKeySequence(),
            tr("Copy features or bodies round an axis"), [this] { startPattern(doc::PatternType::Circular); });
    command("features.curvePattern", tr("Curve Pattern"), "curve-pattern", QKeySequence(),
            tr("Copy features or bodies along a sketch or joined edges"),
            [this] { startPattern(doc::PatternType::Curve); });
    command("features.fillPattern", tr("Fill Pattern"), "fill-pattern", QKeySequence(),
            tr("Fill a flat face or closed sketch with copies of features"),
            [this] { startPattern(doc::PatternType::Fill); });
    for (size_t i = 0; i < doc::surfaceNames.size(); ++i) {
        const auto kind = static_cast<doc::SurfaceKind>(i);
        const auto icon = SurfaceCommand::icon(kind).toLatin1();
        const auto label = SurfaceCommand::label(kind);
        command(("features." + icon).constData(), label, icon.constData(), {}, label, [this, kind] {
            if (activeDocument()) {
                startCommand(std::make_unique<SurfaceCommand>(*this, kind, m_tree->selectedSketch()));
            }
        });
    }
    command("features.sweep", tr("Sweep"), "sweep", QKeySequence(),
            tr("Sweep a sketch's closed contours along the lines and arcs of another sketch"),
            [this] { startSweepLoft(doc::FeatureType::Sweep, false); });
    command("features.sweepCut", tr("Sweep Cut"), "sweep-cut", QKeySequence(),
            tr("Cut away what a sketch's closed contours sweep along another sketch"),
            [this] { startSweepLoft(doc::FeatureType::Sweep, true); });
    command("features.loft", tr("Loft"), "loft", QKeySequence(),
            tr("Make a solid through the closed contours of several sketches"),
            [this] { startSweepLoft(doc::FeatureType::Loft, false); });
    command("features.loftCut", tr("Loft Cut"), "loft-cut", QKeySequence(),
            tr("Cut away the solid through the closed contours of several sketches"),
            [this] { startSweepLoft(doc::FeatureType::Loft, true); });
    command("features.hole", tr("Hole"), "hole", QKeySequence(),
            tr("Drill plain, counterbored or countersunk holes at a sketch's points (sketch the points on a face first)"),
            [this] { startHole(); });

    // Sketch (Phase 2)
    QAction* sketchAction = command("sketch.sketch", tr("Sketch"), "sketch", QKeySequence(),
                                    tr("Sketch on a plane or flat face (or a selected sketch); exits the open sketch"),
                                    [this] { startSketch(); });
    sketchAction->setCheckable(true);
    const struct {
        const char* id;
        QString label;
        const char* icon;
        QKeySequence key;
        QString tip;
    } tools[] = {
        {"sketch.dimension", tr("Dimension"), "dimension", QKeySequence(),
         tr("Dimension one or two entities; the type follows what you pick (D)")},
        {"sketch.line", tr("Line"), "line", QKeySequence(Qt::Key_L), tr("Draw lines, click by click")},
        {"sketch.centerline", tr("Centreline"), "centerline", QKeySequence(), tr("Draw construction lines")},
        {"sketch.rectangle", tr("Corner Rectangle"), "rectangle", QKeySequence(Qt::Key_R),
         tr("Rectangle from two opposite corners")},
        {"sketch.centerRectangle", tr("Centre Rectangle"), "center-rectangle", QKeySequence(),
         tr("Rectangle from its centre and a corner")},
        {"sketch.circle", tr("Circle"), "circle", QKeySequence(Qt::Key_C), tr("Circle from its centre and radius")},
        {"sketch.arc", tr("Centre-Point Arc"), "arc", QKeySequence(Qt::Key_A), tr("Arc from centre, start and end")},
        {"sketch.tangentArc", tr("Tangent Arc"), "tangent-arc", QKeySequence(),
         tr("Arc tangent to the end of a line or arc")},
        {"sketch.point", tr("Point"), "sketch-point", QKeySequence(Qt::Key_P), tr("Sketch point")},
        {"sketch.slot", tr("Straight Slot"), "slot", QKeySequence(),
         tr("Slot from the centres of its two ends and its width")},
        {"sketch.polygon", tr("Polygon"), "polygon", QKeySequence(), tr("Regular polygon from its centre and a corner")},
        {"sketch.spline", tr("Spline"), "spline", QKeySequence(),
         tr("Smooth curve through points, or drawn by control points")},
        {"sketch.ellipse", tr("Ellipse"), "ellipse", QKeySequence(), tr("Ellipse from its centre and its two axes")},
        {"sketch.partialEllipse", tr("Partial Ellipse"), "partial-ellipse", QKeySequence(),
         tr("Part of an ellipse, from its centre, major axis, start and end")},
        {"sketch.conic", tr("Conic"), "conic", QKeySequence(),
         tr("Curve from a start to an end, tangent to the lines through an apex, swelling by rho")},
        {"sketch.text", tr("Text"), "sketch-text", QKeySequence(),
         tr("Words in an installed font, as closed curves to extrude or cut: straight, or along a line or an arc")},
        {"sketch.fillet", tr("Sketch Fillet"), "sketch-fillet", QKeySequence(),
         tr("Round the corner between two lines; the corner's dimensions are kept")},
        {"sketch.trim", tr("Trim"), "trim", QKeySequence(Qt::Key_T),
         tr("Remove the piece of a curve up to where other curves cross it")},
        {"sketch.extend", tr("Extend"), "extend", QKeySequence(), tr("Extend a line or arc to the next curve")},
        {"sketch.offset", tr("Offset"), "offset", QKeySequence(Qt::Key_O),
         tr("Copy curves or a whole contour at a distance, dimensioned")},
        {"sketch.mirror", tr("Sketch Mirror"), "sketch-mirror", QKeySequence(),
         tr("Mirror entities about a line; the copies stay symmetric")},
        {"sketch.linearPattern", tr("Linear Sketch Pattern"), "sketch-linear-pattern", QKeySequence(),
         tr("Copies in a row, or rows and columns, along lines or at angles; each copy follows its seed")},
        {"sketch.circularPattern", tr("Circular Sketch Pattern"), "sketch-circular-pattern", QKeySequence(),
         tr("Copies round a centre, a whole turn or part of one; each copy follows its seed")},
        {"sketch.convert", tr("Project Edges"), "convert", QKeySequence(),
         tr("Copy model edges, or all edges of a face, into the sketch")},
        {"sketch.findRelations", tr("Add Relations to Sketch"), "relation-all", QKeySequence(),
         tr("Add the relations the whole sketch's geometry already has, as for a drawing brought in without any")},
        {"sketch.doctor", tr("Sketch Doctor"), "issues", QKeySequence(),
         tr("Find gaps, open ends, overlaps and duplicates that stop a sketch making a clean profile")},
    };
    for (const auto& t : tools) {
        SketchEditor::Tool tool = SketchEditor::Tool::Select;
        for (const SketchToolDef& def : kSketchTools) {
            if (qstrcmp(def.id, t.id) == 0) {
                tool = def.tool;
            }
        }
        QAction* a = command(t.id, t.label, t.icon, t.key, t.tip, [this, tool] {
            if (SketchEditor* editor = sketchEditor()) {
                editor->setTool(editor->tool() == tool ? SketchEditor::Tool::Select : tool);
            }
        });
        a->setCheckable(true);
    }
    command("sketch.relation", tr("Add Relation"), "relation", QKeySequence(),
            tr("Select sketch entities to see their relations and add new ones"), [this] {
                if (SketchEditor* editor = sketchEditor()) {
                    editor->setTool(SketchEditor::Tool::Select);
                    showStatus(tr("Select the entities to relate; the Property Panel lists the relations that fit."));
                }
            });
    command("sketch.importDxf", tr("Insert DXF or SVG…"), "open", QKeySequence(),
            tr("Add the curves of a DXF or SVG file to the sketch"), [this] {
                SketchEditor* editor = sketchEditor();
                if (!editor) {
                    return;
                }
                const QString startDir = q(Settings::global().get<std::string>("files.lastDir", ""));
                const QString path = QFileDialog::getOpenFileName(this, tr("Insert DXF or SVG"), startDir,
                                                                  tr("DXF and SVG files (*.dxf *.svg)"));
                if (!path.isEmpty()) {
                    rememberFolder(path);
                    editor->insertOutline(path);
                }
            });
    command("sketch.export", tr("Export Sketch…"), "export", QKeySequence(),
            tr("Save the curves of the sketch as a DXF or SVG file, in millimetres"), [this] {
                SketchEditor* editor = sketchEditor();
                if (!editor) {
                    return;
                }
                const QDir dir(q(Settings::global().get<std::string>("files.lastDir", "")));
                QString selected = tr("DXF (*.dxf)");
                const QString path = QFileDialog::getSaveFileName(this, tr("Export Sketch"), dir.filePath(editor->sketchName() + ".dxf"),
                                                                  tr("DXF (*.dxf);;SVG (*.svg)"), &selected);
                if (!path.isEmpty()) {
                    rememberFolder(path);
                    editor->exportTo(path);
                }
            });
    command("sketch.construction", tr("Construction Geometry"), "construction", QKeySequence(Qt::Key_X),
            tr("Turn the selected sketch curves into construction geometry, or back"), [this] {
                if (SketchEditor* editor = sketchEditor()) {
                    editor->toggleConstruction();
                }
            });

    // Evaluate
    command("evaluate.measure", tr("Measure"), "measure", QKeySequence(),
            tr("Distances, angles, lengths and areas of picked entities"),
            [this] { startCommand(std::make_unique<MeasureCommand>(*this)); });
    command("evaluate.analysis", tr("Analysis Displays"), "analysis", QKeySequence(),
            tr("Inspect reflections, curvature, draft, distance and deviation"),
            [this] {
                if (activeDocument()) {
                    startCommand(std::make_unique<AnalysisCommand>(*this));
                }
            });
    command("evaluate.massProps", tr("Mass Properties"), "mass-properties", QKeySequence(),
            tr("Mass, volume, centre of mass and moments of inertia of the visible bodies"),
            [this] { showMassProperties(); });
    command("part.material", tr("Edit Material…"), "tree-material", QKeySequence(),
            tr("Pick what the part is made of, for its mass"), [this] { editMaterial(); });
    command("features.references", tr("External References"), "tree-assembly", QKeySequence(),
            tr("List, freeze or break links to other components"), [this] { externalReferences(); });
    command("features.equations", tr("Equations"), "equations", QKeySequence(),
            tr("Global variables and equations that drive dimensions and feature values"),
            [this] { editEquations(); });
    command("features.configurations", tr("Configurations"), "configurations", QKeySequence(),
            tr("Choose or edit part configurations and exchange the table as CSV"), [this] {
                if (m_command) {
                    finishCommand(m_command->keepOnInterrupt());
                }
                if (auto* d = activeDocument()) {
                    editConfigurations(*d, this);
                }
            });
    command("evaluate.check", tr("Check Geometry"), "check", QKeySequence(),
            tr("Check the visible bodies for geometry errors"), [this] { checkGeometry(); });
    command("evaluate.issues", tr("Rebuild Issues"), "issues", QKeySequence(),
            tr("The features and equations with errors or warnings, and why"), [this] { showRebuildIssues(); });

    registerDrawingCommands();
    registerScriptCommands();
    registerContextCommands();
    registerLearnCommands();

    // Help
    registerHelpCommands();
    command("help.graphics", tr("Graphics Information"), "graphics", QKeySequence(),
            tr("OpenGL driver details"), [this] { showGlInfo(); });
    command("help.logs", tr("Open Log Folder"), "logs", QKeySequence(), tr("Show BrokenLiquid's log files"), [] {
        QDesktopServices::openUrl(
            QUrl::fromLocalFile(QString::fromStdWString(paths::ensure(paths::logDir()).wstring())));
    });
}

// --- Layout ------------------------------------------------------------------------------------------

void MainWindow::buildMenus() {
    CommandRegistry& r = *m_registry;
    auto addAll = [&r](QMenu* menu, std::initializer_list<const char*> ids) {
        for (const char* id : ids) {
            if (id == nullptr) {
                menu->addSeparator();
            } else if (QAction* a = r.action(QString::fromLatin1(id))) {
                menu->addAction(a);
            }
        }
    };

    QMenu* file = menuBar()->addMenu(tr("&File"));
    for (const auto& kind : python::documentTypes().all()) {
        if (QAction* action = r.action(QStringLiteral("file.new.") + kind.type.key)) {
            file->addAction(action);
        }
    }
    addAll(file, {"file.makeDrawing", nullptr, "file.open", "file.gerberFolder",
                  "file.close", "file.save", "file.saveAs", "file.package", "sheet.saveTemplate", nullptr, "file.export", "file.exportFace", nullptr,
                  "file.share", "file.slicer", "file.scan", "file.board", nullptr,
                  "file.print", nullptr, "file.exit"});

    QMenu* edit = menuBar()->addMenu(tr("&Edit"));
    addAll(edit, {"edit.undo", "edit.redo", "edit.repeat", nullptr, "board.cut", "board.copy", "board.paste", "board.delete", "board.selectAll", "board.parts", "board.numbers", nullptr, "edit.feature", "edit.featureSketch", nullptr, "edit.hide",
                  "edit.showAll", "edit.appearance", nullptr, "edit.rebuild"});

    QMenu* view = menuBar()->addMenu(tr("&View"));
    addAll(view, {"view.assistant", nullptr});
    addAll(view, {"view.fit", "view.zoomArea", "view.zoomIn", "view.zoomOut", "view.previous", nullptr});
    QMenu* orient = view->addMenu(icon(QStringLiteral("view-orientation"), tr("Orientation")), tr("Orientation"));
    addAll(orient, {"view.front", "view.back", "view.left", "view.right", "view.top", "view.bottom", nullptr,
                    "view.isometric", "view.dimetric", "view.trimetric", nullptr, "view.normalTo"});
    QMenu* turn = view->addMenu(icon(QStringLiteral("turn-right"), tr("Turn")), tr("Turn"));
    addAll(turn, {"view.turnLeft", "view.turnRight", "view.turnUp", "view.turnDown", nullptr, "view.turnLeftQuarter",
                  "view.turnRightQuarter", "view.turnUpQuarter", "view.turnDownQuarter"});
    QMenu* style = view->addMenu(icon(QStringLiteral("view-style"), tr("Display Style")), tr("Display Style"));
    addAll(style, {"view.style.shadedEdges", "view.style.shaded", "view.style.hlr", "view.style.hlv",
                   "view.style.wireframe"});
    addAll(view, {"view.section", "view.render", "view.pinNumbers", "assembly.collapse", nullptr});
    QMenu* theme = view->addMenu(tr("Theme"));
    addAll(theme, {"view.theme.light", "view.theme.dark"});
    addAll(view, {nullptr, "view.quickBar", nullptr, "window.next"});

    QMenu* insert = menuBar()->addMenu(tr("&Insert"));
    QMenu* add = insert->addMenu(tr("Add Material"));
    addAll(add, {"features.extrude", "features.revolve", "features.sweep", "features.loft"});
    QMenu* cut = insert->addMenu(tr("Cut"));
    addAll(cut, {"features.extrudeCut", "features.revolveCut", "features.sweepCut", "features.loftCut"});
    addAll(insert->addMenu(tr("Primitives")), {"features.box", "features.cylinder", "features.sphere",
                                              "features.cone", "features.torus", "features.spring", "features.pipe"});
    addAll(insert->addMenu(tr("Surfaces")), {"features.planar-surface", "features.extruded-surface", "features.revolved-surface",
                                "features.swept-surface", "features.lofted-surface", "features.offset-surface", "features.ruled-surface",
                                "features.boundary-surface", "features.patch-surface", "features.knit-surface",
                                "features.trim-surface", "features.untrim-surface", "features.extend-surface", "features.thicken-surface"});
    addAll(insert->addMenu(tr("Sheet Metal")), {"features.base-flange", "features.edge-flange",
        "features.mitre-flange", "features.tab", "features.sketched-bend", "features.hem",
        "features.jog", "features.sheet-corner", "features.flat-pattern", "features.unfold",
        "features.fold", "features.convert-sheet"});
    addAll(insert->addMenu(tr("Plastic Parts")), {"features.lip-groove", "features.snap-hook",
                                                  "features.snap-groove", "features.mounting-boss"});
    addAll(insert->addMenu(tr("Weldments")), {"features.structural-member", "features.trim-extend",
                                               "features.end-cap", "features.gusset"});
    QMenu* feats = insert->addMenu(tr("Features"));
    addAll(feats, {"features.fillet", "features.chamfer", "features.hole", "features.thread", "features.shell", "features.draft",
                   "features.rib", "features.web", "features.dome", "features.emboss", "features.engrave", nullptr,
                   "features.joint", "features.dogbone", nullptr, "features.combine", "features.moveCopy",
                   "features.split-body", "features.split-face", "features.scale-body"});
    addAll(insert->addMenu(tr("Edit Faces")), {"features.push-pull", "features.offset-faces",
           "features.move-faces", "features.replace-face", "features.delete-faces"});
    QMenu* pattern = insert->addMenu(tr("Pattern/Mirror"));
    addAll(pattern, {"features.linearPattern", "features.circularPattern", "features.curvePattern",
                     "features.fillPattern", "features.mirror"});
    QMenu* ref = insert->addMenu(tr("Reference Geometry"));
    addAll(ref, {"features.plane", "features.axis", "features.point", "features.csys", nullptr, "features.connection-point",
                 "features.clip-point"});
    addAll(insert->addMenu(tr("Curves")), {"features.helix", "features.spiral", "features.projected-curve",
                                          "features.intersection-curve"});
    addAll(insert, {nullptr, "insert.body", "electrical.route", "route.branches", "route.along", "electrical.harness", nullptr, "board.fromFile", "board.insert", "board.reload", "board.connectors",
                    "board.openings", "board.bosses", "board.areas", "board.outline", "board.idf", nullptr, "assembly.insert", "assembly.standard", "assembly.mate", "assembly.pattern", "assembly.mirror", "assembly.explode", nullptr, "sketch.sketch",
                    "features.equations", "features.references", nullptr});
    addAll(insert, {"drawing.harness"});
    QMenu* sheetViews = insert->addMenu(tr("Drawing View"));
    addAll(sheetViews, {"drawing.auto", "drawing.threeViews", nullptr, "drawing.modelView", "drawing.projected",
                        "drawing.section", "drawing.detail"});
    QMenu* annotations = insert->addMenu(tr("Annotations"));
    addAll(annotations, {"annotate.dimension", "annotate.modelDimensions", "annotate.auto", nullptr, "annotate.note",
                         "annotate.holeCallout", "annotate.balloon", "annotate.autoBalloon", "annotate.arrange", nullptr,
                         "annotate.centreMark", "annotate.centreline", nullptr, "annotate.bom", "annotate.holeTable", "annotate.table"});
    addAll(insert, {"sheet.add"});

    QMenu* tools = menuBar()->addMenu(tr("&Tools"));
    addAll(tools, {"evaluate.measure", "evaluate.analysis", "evaluate.massProps", "evaluate.check", nullptr,
                   "part.material", nullptr,
                   "assembly.move", "assembly.rotate", "assembly.interference", "assembly.motion", "assembly.bom", nullptr,
                   "tools.console", "tools.runScript", "tools.runAgain"});
    m_pluginMenu = tools->addMenu(icon(QStringLiteral("addon"), tr("Plugins")), tr("Plugins"));
    addAll(m_pluginMenu, {"tools.pluginFolder", "tools.pluginsAgain"});
    addAll(tools, {"electrical.symbol", "board.check", "board.files.check", "board.importParts", "board.libraryReview", "route.cuts", nullptr, "tools.options"});

    QMenu* help = menuBar()->addMenu(tr("&Help"));
    QMenu* tutorials = new QMenu(tr("Tutorials"), help);
    tutorials->setIcon(icon(QStringLiteral("learn")));
    addAll(tutorials, {"learn.part", "learn.assembly", "learn.drawing", "learn.controller"});
    addAll(help, {"help.basics"});
    help->addMenu(tutorials);
    addAll(help, {"help.keys", "help.python", "help.assistant", nullptr, "help.graphics", "help.logs", "help.report", nullptr, "help.updates",
                  "help.about"});
}

void MainWindow::buildQuickAccess() {
    auto* bar = new QToolBar(tr("Quick Access"), this);
    bar->setObjectName(QStringLiteral("QuickAccess"));
    bar->setMovable(false);
    bar->setIconSize(QSize(18, 18));
    for (const char* id : {"file.new.part", "file.open", "file.save", "file.print"}) {
        bar->addAction(m_registry->action(QString::fromLatin1(id)));
    }
    bar->addSeparator();
    for (const char* id : {"edit.undo", "edit.redo", "edit.rebuild", "tools.options"}) {
        bar->addAction(m_registry->action(QString::fromLatin1(id)));
    }

    auto* spacer = new QWidget(bar);
    spacer->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Preferred);
    bar->addWidget(spacer);

    // Command search (PLAN.md 7.6: Ctrl+K)
    m_search = new QLineEdit(bar);
    m_search->setObjectName(QStringLiteral("CommandSearch"));
    m_search->setPlaceholderText(tr("Search commands  (Ctrl+K)"));
    m_search->setAccessibleName(tr("Search commands"));
    m_search->setClearButtonEnabled(true);
    m_search->setFixedWidth(260);
    auto* completer = new QCompleter(QStringList(), m_search);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setFilterMode(Qt::MatchContains);
    m_search->setCompleter(completer);
    refreshCommandSearch();
    connect(completer, qOverload<const QString&>(&QCompleter::activated), this, [this](const QString& text) {
        // Sketches and drawings have commands of the same name: the one that can run now is meant.
        QAction* found = nullptr;
        for (QAction* a : m_registry->actions()) {
            if (a->isVisible() && a->text() == text && (!found || (a->isEnabled() && !found->isEnabled()))) {
                found = a;
            }
        }
        if (found && found->isEnabled()) {
            found->trigger();
        } else if (found) {
            statusBar()->showMessage(found->toolTip().section(QLatin1Char('\n'), -1), 5000);
        }
        QTimer::singleShot(0, m_search, &QLineEdit::clear);
    });
    bar->addWidget(m_search);
    auto* focusSearch = new QAction(this);
    focusSearch->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_K));
    connect(focusSearch, &QAction::triggered, this, [this] {
        refreshCommandSearch();
        m_search->setFocus();
        m_search->selectAll();
        if (m_search->text().isEmpty()) {
            m_search->completer()->setCompletionPrefix(QString());
            m_search->completer()->complete(); // everything, the last used first
        }
    });
    addAction(focusSearch);
    startController(this, *m_registry, focusSearch, [this] { return activeView(); });

    addToolBar(Qt::TopToolBarArea, bar);
    addToolBarBreak(Qt::TopToolBarArea);
}

void MainWindow::refreshCommandSearch() {
    QStringList labels;
    for (const QString& id : m_registry->recent()) {
        if (const auto* a = m_registry->action(id); a && a->isVisible()) labels << a->text();
    }
    for (const QAction* a : m_registry->actions()) {
        if (a->isVisible()) labels << a->text();
    }
    labels.removeDuplicates();
    static_cast<QStringListModel*>(m_search->completer()->model())->setStringList(labels);
}

void MainWindow::buildCommandBar() {
    m_commandBar = new CommandBar(*m_registry, this);
    const int features = m_commandBar->addTab(tr("Features"));
    m_featuresTab = features;
    m_commandBar->addGroup(features, {"features.extrude", "features.revolve", "features.sweep", "features.loft"});
    m_commandBar->addGroup(features, {"features.extrudeCut", "features.revolveCut", "features.hole", "features.thread"});
    m_commandBar->addFlyout(features, tr("Primitives"), {"features.box", "features.cylinder", "features.sphere",
                                                         "features.cone", "features.torus", "features.spring", "features.pipe"});
    m_commandBar->addFlyout(features, tr("Surfaces"),
                            {"features.planar-surface", "features.extruded-surface", "features.revolved-surface",
                                "features.swept-surface", "features.lofted-surface", "features.offset-surface", "features.ruled-surface",
                                "features.boundary-surface", "features.patch-surface", "features.knit-surface",
                                "features.trim-surface", "features.untrim-surface", "features.extend-surface", "features.thicken-surface"});
    m_commandBar->addFlyout(features, tr("Sheet Metal"), {"features.base-flange", "features.edge-flange",
        "features.mitre-flange", "features.tab", "features.sketched-bend", "features.hem",
        "features.jog", "features.sheet-corner", "features.flat-pattern", "features.unfold",
        "features.fold", "features.convert-sheet"});
    m_commandBar->addFlyout(features, tr("Plastic Parts"), {"features.lip-groove", "features.snap-hook",
                                                           "features.snap-groove", "features.mounting-boss"});
    m_commandBar->addFlyout(features, tr("Weldments"), {"features.structural-member", "features.trim-extend",
                                                       "features.end-cap", "features.gusset"});
    m_commandBar->addFlyout(features, tr("Fillet"), {"features.fillet", "features.chamfer"});
    m_commandBar->addFlyout(features, tr("Pattern"),
                            {"features.linearPattern", "features.circularPattern", "features.curvePattern",
                             "features.fillPattern", "features.mirror"});
    m_commandBar->addGroup(features, {"features.shell", "features.draft"});
    m_commandBar->addFlyout(features, tr("Rib"), {"features.rib", "features.web", "features.dome", "features.emboss",
                                                  "features.engrave"});
    m_commandBar->addFlyout(features, tr("Plate Joint"), {"features.joint", "features.dogbone"});
    m_commandBar->addFlyout(features, tr("Reference"),
                            {"features.plane", "features.axis", "features.point", "features.csys",
                             "features.connection-point", "features.clip-point"});
    m_commandBar->addFlyout(features, tr("Curves"), {"features.helix", "features.spiral", "features.projected-curve",
                                                     "features.intersection-curve"});
    m_commandBar->addFlyout(features, tr("Split"), {"features.split-body", "features.split-face", "features.scale-body"});
    m_commandBar->addFlyout(features, tr("Edit Faces"), {"features.push-pull", "features.offset-faces",
                            "features.move-faces", "features.replace-face", "features.delete-faces"});
    m_commandBar->addGroup(features, {"features.combine", "features.equations", "features.configurations", "insert.body"});

    m_commandBar->prefer(features, {"features.extrude", "features.revolve", "features.sweep", "features.loft",
                                    "features.extrudeCut", "features.revolveCut", "features.hole", "features.thread",
                                    "features.box", "features.fillet", "features.linearPattern", "features.shell",
                                    "features.draft"});

    const int sketch = m_commandBar->addTab(tr("Sketch"));
    m_sketchTab = sketch;
    m_commandBar->addGroup(sketch, {"sketch.sketch", "sketch.dimension"});
    m_commandBar->addFlyout(sketch, tr("Line"), {"sketch.line", "sketch.centerline"});
    m_commandBar->addFlyout(sketch, tr("Rectangle"), {"sketch.rectangle", "sketch.centerRectangle"});
    m_commandBar->addGroup(sketch, {"sketch.slot", "sketch.circle"});
    m_commandBar->addFlyout(sketch, tr("Arc"), {"sketch.arc", "sketch.tangentArc"});
    m_commandBar->addFlyout(sketch, tr("Spline"), {"sketch.spline", "sketch.conic"});
    m_commandBar->addFlyout(sketch, tr("Ellipse"), {"sketch.ellipse", "sketch.partialEllipse"});
    m_commandBar->addGroup(sketch, {"sketch.polygon", "sketch.text", "sketch.point"});
    m_commandBar->addGroup(sketch, {"sketch.fillet", "sketch.offset", "sketch.convert", "sketch.mirror"});
    m_commandBar->addFlyout(sketch, tr("Sketch Pattern"), {"sketch.linearPattern", "sketch.circularPattern"});
    m_commandBar->addFlyout(sketch, tr("Trim"), {"sketch.trim", "sketch.extend"});
    m_commandBar->addFlyout(sketch, tr("Relations"), {"sketch.relation", "sketch.findRelations"});
    m_commandBar->addGroup(sketch, {"sketch.construction", "sketch.doctor", "sketch.importDxf", "sketch.export"});

    m_commandBar->prefer(sketch, {"sketch.sketch", "sketch.dimension", "sketch.line", "sketch.rectangle",
                                  "sketch.slot", "sketch.circle", "sketch.arc", "sketch.spline", "sketch.ellipse",
                                  "sketch.fillet", "sketch.offset", "sketch.trim", "sketch.relation"});

    const int assemblyTab = m_commandBar->addTab(tr("Assembly"));
    m_assemblyTab = assemblyTab;
    m_commandBar->addGroup(assemblyTab, {"assembly.insert", "assembly.standard", "assembly.mate"});
    m_commandBar->addGroup(assemblyTab, {"assembly.pattern", "assembly.mirror"});
    m_commandBar->addGroup(assemblyTab, {"assembly.explode", "assembly.collapse"});
    m_commandBar->addGroup(assemblyTab, {"assembly.move", "assembly.rotate"});
    m_commandBar->addGroup(assemblyTab, {"assembly.interference", "assembly.motion", "assembly.bom"});
    m_commandBar->addGroup(assemblyTab, {"file.makeDrawing"});
    m_commandBar->setTabVisible(assemblyTab, false);

    const int layoutTab = m_commandBar->addTab(tr("View Layout"));
    m_commandBar->addGroup(layoutTab, {"drawing.auto", "drawing.threeViews"});
    m_commandBar->addGroup(layoutTab, {"drawing.modelView", "drawing.projected", "drawing.section", "drawing.detail"});
    m_commandBar->addGroup(layoutTab, {"drawing.update"});
    const int annotationTab = m_commandBar->addTab(tr("Annotation"));
    m_commandBar->addGroup(annotationTab, {"annotate.dimension", "annotate.modelDimensions", "annotate.auto"});
    m_commandBar->addGroup(annotationTab, {"annotate.note", "annotate.holeCallout"});
    m_commandBar->addGroup(annotationTab, {"annotate.balloon", "annotate.autoBalloon", "annotate.arrange"});
    m_commandBar->addGroup(annotationTab, {"annotate.centreMark", "annotate.centreline"});
    m_commandBar->addGroup(annotationTab, {"annotate.bom", "annotate.holeTable", "annotate.table"});
    const int sheetSketchTab = m_commandBar->addTab(tr("Sketch"));
    m_commandBar->addGroup(sheetSketchTab, {"sheet.line", "sheet.rectangle", "sheet.circle"});
    const int sheetTab = m_commandBar->addTab(tr("Sheet"));
    m_commandBar->addGroup(sheetTab, {"sheet.properties", "sheet.titleBlock", "sheet.add"});
    m_commandBar->addGroup(sheetTab, {"sheet.exportPdf", "sheet.exportDxf", "sheet.exportSvg", "file.print"});
    m_commandBar->addGroup(sheetTab, {"sheet.saveTemplate"});
    m_drawingTabs = {layoutTab, annotationTab, sheetSketchTab, sheetTab};
    for (int tab : m_drawingTabs) {
        m_commandBar->setTabVisible(tab, false);
    }

    m_boardTab = m_commandBar->addTab(tr("Circuit (Preview)"));
    m_commandBar->addGroup(m_boardTab, {"board.layout", "board.update", "board.compare", "board.libraryReview"});
    m_commandBar->addGroup(m_boardTab, {"board.place", "board.wire", "board.splitWire", "board.joinWires", "electrical.symbol", "board.footprint", "board.importParts"});
    m_commandBar->addGroup(m_boardTab, {"board.label", "board.supply", "board.ground", "board.noConnect", "board.renameNet", "board.supplies", "board.check"});
    m_commandBar->addGroup(m_boardTab, {"board.find", "board.follow", "board.follow.bring"});
    m_commandBar->addGroup(m_boardTab, {"board.bus", "board.joinBus"});
    m_commandBar->addGroup(m_boardTab, {"board.turn", "board.mirror", "board.edit"});
    m_commandBar->addGroup(m_boardTab, {"board.parts", "board.numbers", "board.unit.next", "board.unit.swap", "board.parts.place"});
    m_commandBar->addGroup(m_boardTab, {"board.copy", "board.cut", "board.paste", "board.delete"});
    m_commandBar->addGroup(m_boardTab, {"board.page.add", "board.page.properties", "board.titleBlock", "board.ansi"});
    m_commandBar->addGroup(m_boardTab, {"file.export", "file.print"});
    m_commandBar->setTabVisible(m_boardTab, false);
    m_layoutTab = m_commandBar->addTab(tr("Layout (Preview)"));
    m_commandBar->addGroup(m_layoutTab, {"board.layout", "board.solid"});
    m_commandBar->addGroup(m_layoutTab, {"board.fit", "board.files.check", "board.export"});
    m_commandBar->addGroup(m_layoutTab, {"board.update", "board.compare", "board.footprint", "board.libraryReview"});
    m_commandBar->addGroup(m_layoutTab, {"board.outline.edit", "board.outline.new", "board.outline.links", "board.keepOut", "board.heightLimit", "board.equations"});
    m_commandBar->addGroup(m_layoutTab, {"board.find", "board.follow", "board.follow.bring"});
    m_commandBar->addGroup(m_layoutTab, {"board.layer.next", "board.layer.previous"});
    m_commandBar->addGroup(m_layoutTab, {"board.layers.all", "board.layers.top", "board.layers.bottom", "board.layers.copper", "board.below"});
    m_commandBar->addGroup(m_layoutTab, {"board.copper", "board.copper.edit", "board.copper.cut", "board.copper.copy", "board.copper.fill", "board.copper.auto"});
    m_commandBar->addGroup(m_layoutTab, {"board.track", "board.track.drag", "board.track.trim", "board.track.remove"});
    m_commandBar->addGroup(m_layoutTab, {"board.text", "board.logo", "board.marks", "board.labels"});
    m_commandBar->addGroup(m_layoutTab, {"board.measure", "board.origin", "board.units"});
    m_commandBar->addGroup(m_layoutTab, {"board.edit", "board.delete"});
    m_commandBar->setTabVisible(m_layoutTab, false);
    m_solidTab = m_commandBar->addTab(tr("Board in 3D (Preview)"));
    m_commandBar->addGroup(m_solidTab, {"board.layout", "board.solid.reveal"});
    m_commandBar->addGroup(m_solidTab, {"board.find", "board.follow", "board.follow.bring"});
    m_commandBar->addGroup(m_solidTab, {"board.fit", "board.connectors", "board.export"});
    m_commandBar->addGroup(m_solidTab, {"board.solid.copper", "board.solid.print", "board.solid.areas", "board.colors"});
    m_commandBar->addGroup(m_solidTab, {"view.section", "evaluate.measure"});
    m_commandBar->addGroup(m_solidTab, {"file.makeDrawing"});
    m_commandBar->setTabVisible(m_solidTab, false);

    const int evaluate = m_commandBar->addTab(tr("Evaluate"));
    m_evaluateTab = evaluate;
    m_commandBar->addGroup(evaluate, {"evaluate.measure", "evaluate.analysis", "evaluate.massProps", "view.section"});
    m_commandBar->addGroup(evaluate, {"view.render"});
    m_commandBar->addGroup(evaluate, {"evaluate.check", "evaluate.issues"});
    m_commandBar->addGroup(evaluate, {"file.makeDrawing"});

    auto* bar = new QToolBar(tr("Command Bar"), this);
    bar->setObjectName(QStringLiteral("CommandBarToolBar"));
    bar->setMovable(false);
    bar->setFloatable(false);
    bar->addWidget(m_commandBar);
    addToolBar(Qt::TopToolBarArea, bar);
}

void MainWindow::buildCentral() {
    m_central = new QStackedWidget(this);
    m_central->setObjectName(QStringLiteral("CentralStack"));

    m_home = new HomePage(*m_registry, m_central);
    connect(m_home, &HomePage::openRecentRequested, this, &MainWindow::openFile);
    connect(m_home, &HomePage::settingsChanged, this, [this] {
        const QString theme = q(Settings::global().get<std::string>("ui.theme", "light"));
        setTheme(theme == QLatin1String("dark") ? ThemeKind::Dark : ThemeKind::Light);
    });

    m_documents = new QTabWidget(m_central);
    m_documents->setObjectName(QStringLiteral("DocumentTabs"));
    m_documents->setDocumentMode(true);
    m_documents->setTabsClosable(true);
    m_documents->setMovable(true);
    m_documents->tabBar()->setExpanding(false);
    connect(m_documents, &QTabWidget::tabCloseRequested, this, [this](int index) { closeDocument(index); });
    connect(m_documents, &QTabWidget::currentChanged, this,
            [this](int index) { setActiveView(qobject_cast<DocumentView*>(m_documents->widget(index))); });

    connect(m_home, &HomePage::aiPrompt, this, [this](const QString& text) {
        showAssistantPanel();
        m_assistantPanel->ask(text);
    });
    connect(m_home, &HomePage::aiSetupRequested, this, [this] { showOptions(false, true); });
    m_central->addWidget(m_home);
    m_central->addWidget(m_documents);
    setCentralWidget(m_central);
}

void MainWindow::buildDocks() {
    // Left: Feature Tree / Property Panel (tabs, like the familiar manager pane)
    m_tree = new FeatureTreePanel(this);
    m_assemblyTree = new AssemblyTreePanel(this);
    m_drawingTree = new DrawingTreePanel(this);
    m_treeStack = new QStackedWidget(this);
    m_treeStack->addWidget(m_tree);
    m_treeStack->addWidget(m_assemblyTree);
    m_treeStack->addWidget(m_drawingTree);
    makeBoardTree();
    m_treeStack->addWidget(m_boardTree);
    m_panel = new PropertyPanel(this);
    m_managerTabs = new QTabWidget(this);
    m_managerTabs->setObjectName(QStringLiteral("ManagerTabs"));
    m_managerTabs->setDocumentMode(true);
    m_managerTabs->setIconSize(QSize(18, 18));
    m_managerTabs->addTab(m_treeStack, icon(QStringLiteral("tab-tree"), tr("Feature Tree")), QString());
    m_managerTabs->setTabToolTip(0, tr("Feature Tree"));
    m_managerTabs->addTab(m_panel, icon(QStringLiteral("tab-property"), tr("Property Panel")), QString());
    m_managerTabs->setTabToolTip(1, tr("Property Panel"));
    for (int i = 0; i < m_managerTabs->count(); ++i) { // they have pictures only
        m_managerTabs->tabBar()->setAccessibleTabName(i, m_managerTabs->tabToolTip(i));
    }

    connect(m_panel, &PropertyPanel::okClicked, this, [this] { finishCommand(true); });
    connect(m_panel, &PropertyPanel::cancelClicked, this, [this] { finishCommand(false); });

    connect(m_tree, &FeatureTreePanel::bodySelectionChanged, this, [this](const QList<QUuid>& ids) {
        if (m_activeView && !m_command) {
            m_activeView->selectBodies(ids);
            updateSelectionStatus();
        }
    });
    connect(m_tree, &FeatureTreePanel::renameRequested, this, &MainWindow::renameBody);
    connect(m_tree, &FeatureTreePanel::visibilityRequested, this, &MainWindow::setBodiesVisible);
    connect(m_tree, &FeatureTreePanel::colorRequested, this, &MainWindow::recolorBodies);
    connect(m_tree, &FeatureTreePanel::deleteRequested, this, &MainWindow::deleteBodies);
    connect(m_tree, &FeatureTreePanel::sketchEditRequested, this, &MainWindow::editSketch);
    connect(m_tree, &FeatureTreePanel::sketchRenameRequested, this, &MainWindow::renameSketch);
    connect(m_tree, &FeatureTreePanel::sketchVisibilityRequested, this, &MainWindow::setSketchVisible);
    connect(m_tree, &FeatureTreePanel::sketchDeleteRequested, this, &MainWindow::deleteSketch);
    connect(m_tree, &FeatureTreePanel::featureEditRequested, this, &MainWindow::editFeature);
    connect(m_tree, &FeatureTreePanel::flatPatternRequested, this, [this](const QUuid& id) {
        if (m_activeView && !m_command) {
            m_activeView->toggleFlatPattern(id);
        }
    });
    connect(m_tree, &FeatureTreePanel::featureRenameRequested, this, &MainWindow::renameFeature);
    connect(m_tree, &FeatureTreePanel::featureSuppressRequested, this, &MainWindow::suppressFeature);
    connect(m_tree, &FeatureTreePanel::featureDeleteRequested, this, &MainWindow::deleteFeature);
    connect(m_tree, &FeatureTreePanel::rollbackRequested, this, &MainWindow::setRollback);
    connect(m_tree, &FeatureTreePanel::materialEditRequested, this, &MainWindow::editMaterial);
    connect(m_tree, &FeatureTreePanel::materialRemoveRequested, this, [this] { setMaterial({}); });
    connect(m_tree, &FeatureTreePanel::equationsEditRequested, this, &MainWindow::editEquations);
    connectAssemblyTree();
    connectDrawingTree();

    auto* left = new QDockWidget(tr("Feature Tree"), this);
    left->setObjectName(QStringLiteral("ManagerDock"));
    left->setWidget(m_managerTabs);
    left->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable);
    left->setTitleBarWidget(new QWidget(left)); // no title bar, like the familiar layout
    addDockWidget(Qt::LeftDockWidgetArea, left);
    resizeDocks({left}, {280}, Qt::Horizontal);

    // Right: Resource Pane
    m_resources = new ResourcePane(*m_registry, this);
    connect(m_resources, &ResourcePane::openFileRequested, this, &MainWindow::openFile);
    connect(m_resources, &ResourcePane::appearanceRequested, this, &MainWindow::applyAppearance);
    connect(m_resources, &ResourcePane::viewRequested, this,
            [this](int orientation) { placeModelView(static_cast<drawing::Orientation>(orientation)); });
    connect(m_resources, &ResourcePane::propertiesEdited, this, [this](const QList<QPair<QString, QString>>& rows) {
        std::vector<doc::CustomProperty> properties;
        for (const auto& [name, value] : rows) {
            properties.push_back({name, value});
        }
        if (assembly::AssemblyDocument* a = activeAssembly()) {
            a->transact(tr("Edit Properties"), [&properties](assembly::AssemblyModel& m) {
                m.properties = properties;
                return true;
            });
            showProperties();
            return;
        }
        if (drawing::DrawingDocument* s = activeDrawing()) {
            s->transact(tr("Edit Properties"), [&properties](drawing::DrawingModel& m) {
                m.properties = properties;
                return true;
            });
            showProperties();
            return;
        }
        doc::Document* d = activeDocument();
        if (!d) {
            return;
        }
        if (const auto why = assembly::lengthPropertyError(properties, d->units()); !why.isEmpty()) {
            QMessageBox::warning(this, tr("Edit Properties"), why);
            showProperties();
            return;
        }
        d->transact(tr("Edit Properties"), [&properties](doc::PartModel& m) {
            m.properties = properties;
            return true;
        });
        showProperties(); // rows without a name are dropped
    });
    auto* right = new QDockWidget(tr("Resources"), this);
    right->setObjectName(QStringLiteral("ResourceDock"));
    right->setWidget(m_resources);
    right->setFeatures(QDockWidget::DockWidgetMovable | QDockWidget::DockWidgetFloatable |
                       QDockWidget::DockWidgetClosable);
    right->setTitleBarWidget(new QWidget(right));
    addDockWidget(Qt::RightDockWidgetArea, right);
    resizeDocks({right}, {250}, Qt::Horizontal);
    buildConsoleDock();
}

void MainWindow::buildStatusBar() {
    QStatusBar* bar = statusBar();
    m_statusSelection = new QLabel(bar);
    m_statusSelection->setObjectName(QStringLiteral("StatusMeasure"));
    m_statusState = new QLabel(bar);
    m_statusState->setObjectName(QStringLiteral("StatusState"));
    m_statusIssues = new QToolButton(bar);
    m_statusIssues->setObjectName(QStringLiteral("StatusIssues"));
    m_statusIssues->setAutoRaise(true);
    m_statusIssues->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_statusIssues->setIcon(icon(QStringLiteral("issues")));
    m_statusIssues->setToolTip(tr("Rebuild Issues: features or equations with errors or warnings"));
    m_statusIssues->hide();
    connect(m_statusIssues, &QToolButton::clicked, this, [this] { showRebuildIssues(); });
    m_statusUnits = new QToolButton(bar);
    m_statusUnits->setObjectName(QStringLiteral("StatusUnits"));
    m_statusUnits->setPopupMode(QToolButton::InstantPopup);
    m_statusUnits->setAutoRaise(true);
    auto* menu = new QMenu(m_statusUnits);
    for (UnitSystem s : {UnitSystem::Millimetre, UnitSystem::Centimetre, UnitSystem::Metre, UnitSystem::Inch}) {
        QAction* a = menu->addAction(QStringLiteral("%1  (%2)").arg(QString::fromLatin1(units::systemName(s)),
                                                                   QString::fromLatin1(units::systemDescription(s))));
        a->setData(static_cast<int>(s));
        connect(a, &QAction::triggered, this, [this, s] {
            if (m_activeView) {
                Units u = units();
                u.system = s;
                setDocumentUnits(u);
            }
        });
    }
    menu->addSeparator();
    connect(menu->addAction(tr("Edit Document Units…")), &QAction::triggered, this, [this] { showOptions(true); });
    m_statusUnits->setMenu(menu);

    bar->addPermanentWidget(m_statusSelection);
    bar->addPermanentWidget(m_statusIssues);
    bar->addPermanentWidget(m_statusState);
    bar->addPermanentWidget(m_statusUnits);
    bar->showMessage(tr("Ready."));
}

void MainWindow::setTheme(ThemeKind kind) {
    applyTheme(kind);
    const ThemeColors c = themeColors(kind);
    for (DocumentView* view : views()) {
        view->hud()->update();
        for (SheetCanvas* canvas : view->canvases()) {
            canvas->setBackground(c.viewportBottom);
        }
        if (view->viewer()) {
            view->viewer()->setBackgroundGradient(c.viewportTop, c.viewportBottom);
            view->refreshSketches();
        }
    }
    if (m_command) {
        m_command->unitsChanged(); // redraws sketch graphics in the new colours
    }
    if (QAction* a = m_registry->action(kind == ThemeKind::Dark ? QStringLiteral("view.theme.dark")
                                                                : QStringLiteral("view.theme.light"))) {
        a->setChecked(true);
    }
    Settings::global().set("ui.theme", std::string(kind == ThemeKind::Dark ? "dark" : "light"));
}

void MainWindow::applyViewerSettings(DocumentView* view) {
    const ThemeColors c = themeColors(currentTheme());
    const bool reverse = Settings::global().get<bool>("view.mouse.reverseZoom", false);
    for (SheetCanvas* canvas : view->canvases()) {
        canvas->setBackground(c.viewportBottom);
        canvas->setReverseWheelZoom(reverse);
    }
    render::OcctViewer* viewer = view->viewer();
    if (!viewer) {
        return;
    }
    viewer->setBackgroundGradient(c.viewportTop, c.viewportBottom);
    viewer->setReverseWheelZoom(reverse);
    viewer->setNavigation(render::schemeFromKey(Settings::global().get<std::string>("view.mouse.navigation", "middle")));
}

// --- Documents -------------------------------------------------------------------------------------

void MainWindow::registerDocumentView(const doc::DocumentType& type, DocumentUi ui) {
    m_documentUi[type.key] = std::move(ui);
}

QString MainWindow::nextTitle(const doc::DocumentType& type) {
    return python::documentTypes().find(type)->name + QString::number(++m_documentCounts[type.key]);
}

doc::Document* MainWindow::newPart() {
    const auto type = doc::DocumentType::Part;
    auto document = python::newDocument(type, nextTitle(type), defaultUnits(), *m_partCache);
    DocumentView* view = addDocument(std::move(document));
    showStatus(tr("New part. Sketch on a plane to begin, or Insert > Imported Body for a STEP, IGES, BREP or mesh file."));
    return view->document();
}

DocumentView* MainWindow::addDocument(std::unique_ptr<doc::DocumentBase> document) {
    doc::DocumentBase* d = document.release();
    auto* view = new DocumentView(d, *m_registry, m_documentUi.at(d->type().key).view, m_documents);
    d->setParent(view); // the document lives as long as its tab
    applyViewerSettings(view);

    const auto shown = [this] {
        if (!m_firstFrame) {
            m_firstFrame = true;
            emit ready();
        }
    };
    if (view->sheets()) {
        connect(view->sheets(), &SheetView::firstPaint, this, shown);
        connectSheets(view);
    } else if (view->board()) {
        connect(view->canvas(), &SheetCanvas::firstPaint, this, shown);
        connectBoard(view);
    } else if (view->viewer()) {
        connect(view->viewer(), &render::OcctViewer::firstFrame, this, shown);
        connect(view->viewer(), &render::OcctViewer::glFailed, this, [this](const QString& error) {
            QMessageBox::critical(this, tr("Graphics problem"),
                                  tr("The 3D view could not start.\n\n%1\n\n"
                                     "Updating the graphics driver usually fixes this.")
                                      .arg(error));
        });
        connect(view->viewer(), &render::OcctViewer::contextMenuRequested, this, &MainWindow::showViewMenu);
        connect(view->viewer(), &render::OcctViewer::turnsAbout, this, [this](bool picked) {
            showStatus(picked ? tr("The view turns about the point you clicked. Click beside the model the same way to undo that.")
                              : tr("The view turns about the middle of the model."));
        });
        m_registry->attachGraphics(view->viewer());
    } else {
        QTimer::singleShot(0, this, shown);
    }
    connect(view->corner(), &ConfirmCorner::accepted, this, [this] { finishCommand(true); });
    connect(view->corner(), &ConfirmCorner::cancelled, this, [this] { finishCommand(false); });
    connect(d, &doc::DocumentBase::historyChanged, this, [this, view] { updateTabText(view); });
    if (auto* part = qobject_cast<doc::Document*>(d)) {
        connect(part, &doc::Document::editRefused, this, [this](const QString& why) { showStatus(why); });
    }
    connect(d, &doc::DocumentBase::titleChanged, this, [this, view] { updateTabText(view); });

    const QString iconName = python::documentTypes().find(d->type())->icon;
    const int index = m_documents->addTab(view, icon(iconName, d->title()), d->title());
    for (auto* other : views()) {
        board::watchDesign(d, other->base());
    }
    updateTabText(view);
    m_central->setCurrentWidget(m_documents);
    m_documents->setCurrentIndex(index);
    setActiveView(view);
    watchFiles();
    return view;
}

void MainWindow::updateTabText(DocumentView* view) {
    const int index = m_documents->indexOf(view);
    if (index < 0) {
        return;
    }
    doc::DocumentBase* d = view->base();
    m_documents->setTabText(index, d->isModified() ? d->title() + QStringLiteral(" *") : d->title());
    m_documents->setTabToolTip(index, d->filePath().isEmpty() ? d->title() : d->filePath());
    if (view == m_activeView) {
        updateDocumentState();
    }
}

bool MainWindow::closeDocument(int index) {
    if (auto* tab = m_documents->widget(index); tab && tab->property("gerberView").toBool()) {
        m_documents->removeTab(index);
        tab->deleteLater();
        return true;
    }
    auto* view = qobject_cast<DocumentView*>(m_documents->widget(index));
    if (!view) {
        return false;
    }
    if (!confirmClose(view)) {
        return false;
    }
    removeDocument(view);
    return true;
}

void MainWindow::removeDocument(DocumentView* view) {
    if (view == m_activeView) {
        finishCommand(false, true);
    }
    if (m_autosave) {
        m_autosave->remove(view->base()->id());
    }
    m_documents->removeTab(m_documents->indexOf(view));
    m_diskAsked.erase(view->base()->id());
    view->deleteLater();
    if (m_documents->count() == 0) {
        setActiveView(nullptr);
    }
    watchFiles();
}

void MainWindow::setActiveView(DocumentView* view) {
    if (m_command && view != m_activeView) {
        finishCommand(m_command->keepOnInterrupt(), true);
    }
    for (const QMetaObject::Connection& c : m_activeConnections) {
        disconnect(c);
    }
    m_activeConnections.clear();
    m_activeView = view;

    if (view) {
        doc::DocumentBase* d = view->base();
        if (view->viewer()) {
            m_activeConnections.push_back(connect(view->viewer(), &render::OcctViewer::selectionChanged, this,
                                                  &MainWindow::onViewerSelection));
        }
        for (SheetCanvas* canvas : view->canvases()) {
            m_activeConnections.push_back(connect(canvas, &SheetCanvas::selectionChanged, this, &MainWindow::onViewerSelection));
        }
        m_activeConnections.push_back(connect(d, &doc::DocumentBase::historyChanged, this, &MainWindow::updateDocumentState));
        m_activeConnections.push_back(connect(d, &doc::DocumentBase::modelChanged, this, [this] {
            if (m_command && !m_finishingCommand) {
                m_command->unitsChanged();
            }
            if (const assembly::AssemblyDocument* a = activeAssembly(); a && a->dragging()) {
                return; // only where the components are changed
            }
            if (const drawing::DrawingDocument* s = activeDrawing(); s && s->previewing()) {
                return;
            }
            updateBoardCommands(); // what is selected may be gone
            if (offersConnectors() != m_registry->action("electrical.plug")->isVisible()) {
                showElectrical(); // the first connector, or the last one gone
            }
            updateUnitsStatus();
            updateSelectionStatus();
            showProperties();
        }));
        m_activeConnections.push_back(connect(d, &doc::DocumentBase::titleChanged, this, &MainWindow::updateDocumentState));
        m_central->setCurrentWidget(m_documents);
    } else if (m_documents->currentWidget() && m_documents->currentWidget()->property("gerberView").toBool()) {
        m_central->setCurrentWidget(m_documents);
    } else {
        m_central->setCurrentWidget(m_home);
        m_home->refresh();
    }
    m_tree->setDocument(view ? view->document() : nullptr);
    m_assemblyTree->setDocument(view ? view->assembly() : nullptr);
    m_drawingTree->setDocument(view ? view->drawing() : nullptr);
    m_boardTree->setDocument(activeBoard());
    const bool assemblyActive = view && view->assembly();
    const bool drawingActive = view && view->drawing();
    const bool boardActive = activeBoard() != nullptr;
    m_treeStack->setCurrentWidget(assemblyActive  ? static_cast<QWidget*>(m_assemblyTree)
                                  : drawingActive ? static_cast<QWidget*>(m_drawingTree)
                                  : boardActive   ? static_cast<QWidget*>(m_boardTree)
                                                  : m_tree);
    m_managerTabs->setTabToolTip(0, assemblyActive  ? tr("Assembly Tree")
                                    : drawingActive ? tr("Drawing Tree")
                                    : boardActive   ? tr("Circuit Board Tree")
                                                    : tr("Feature Tree"));
    // The tabs to show come first: there is always one to switch to.
    m_commandBar->setTabVisible(m_assemblyTab, assemblyActive);
    m_commandBar->setTabVisible(m_boardTab, boardActive);
    m_commandBar->setTabVisible(m_layoutTab, boardActive);
    const bool solidActive = boardActive && view->board()->showsSolid();
    m_commandBar->setTabVisible(m_solidTab, solidActive);
    for (int tab : m_drawingTabs) {
        m_commandBar->setTabVisible(tab, drawingActive);
    }
    m_commandBar->setTabVisible(m_featuresTab, !assemblyActive && !drawingActive && !boardActive);
    m_commandBar->setTabVisible(m_sketchTab, !assemblyActive && !drawingActive && !boardActive);
    m_commandBar->setTabVisible(m_evaluateTab, !drawingActive && !boardActive);
    if (assemblyActive) {
        m_commandBar->setCurrentTab(m_assemblyTab);
    } else if (drawingActive) {
        m_commandBar->setCurrentTab(m_drawingTabs.front());
    } else if (boardActive) {
        m_commandBar->setCurrentTab(solidActive ? m_solidTab : activeLayout() ? m_layoutTab : m_boardTab);
    }
    showElectrical();
    m_managerTabs->setCurrentWidget(m_treeStack);
    showProperties();
    updateDocumentState();
    updateUnitsStatus();
    updateSelectionStatus();
}

void MainWindow::updateDocumentState() {
    doc::DocumentBase* d = m_activeView ? m_activeView->base() : nullptr;
    const bool part = activeDocument() != nullptr;
    setWindowTitle(d ? QStringLiteral("%1%2 - BrokenLiquid").arg(d->title(), d->isModified() ? QStringLiteral(" *") : QString())
                     : QStringLiteral("BrokenLiquid"));

    for (const char* id : kDocumentCommands) {
        if (QAction* a = m_registry->action(QString::fromLatin1(id))) {
            const bool any = std::any_of(std::begin(kAnyDocumentCommands), std::end(kAnyDocumentCommands),
                                         [id](const char* other) { return std::strcmp(id, other) == 0; });
            a->setEnabled(part || (activeAssembly() && any));
        }
    }
    for (const char* id : kDrawingCommands) {
        if (QAction* a = m_registry->action(QString::fromLatin1(id))) {
            a->setEnabled(activeDrawing() != nullptr);
        }
    }
    if (activeDrawing() || activeBoard()) {
        for (const char* id : kSheetDocumentCommands) {
            if (QAction* a = m_registry->action(QString::fromLatin1(id))) {
                a->setEnabled(true);
            }
        }
    }
    updateBoardCommands();
    updateBoardImport();
    if (!d && m_documents->currentWidget() && m_documents->currentWidget()->property("gerberView").toBool()) {
        m_registry->action("file.close")->setEnabled(true);
        m_registry->action("window.next")->setEnabled(true);
    }
    updateRouteBranches();
    updateRouteCuts();
    if (d && !part && !activeAssembly() && !activeDrawing()) {
        for (const char* id : {"file.close", "file.save", "file.saveAs", "window.next", "edit.rebuild"}) {
            m_registry->action(QString::fromLatin1(id))->setEnabled(true);
        }
    }
    if (auto* a = m_registry->action(QStringLiteral("view.render"))) {
        a->setEnabled((part || activeAssembly()) && !m_command);
    }
    if (QAction* a = m_registry->action(QStringLiteral("file.package"))) {
        a->setEnabled(activeAssembly() || activeDrawing());
    }
    if (QAction* a = m_registry->action(QStringLiteral("file.makeDrawing"))) {
        a->setEnabled(part || activeAssembly() || activeBoard());
    }
    for (const char* id : kAssemblyCommands) {
        if (QAction* a = m_registry->action(QString::fromLatin1(id))) {
            a->setEnabled(activeAssembly() != nullptr);
        }
    }
    QAction* undo = m_registry->action(QStringLiteral("edit.undo"));
    QAction* redo = m_registry->action(QStringLiteral("edit.redo"));
    if (m_command && m_command->handlesUndo()) {
        undo->setEnabled(m_command->canUndo());
        redo->setEnabled(m_command->canRedo());
        undo->setText(tr("Undo (%1)").arg(m_command->title()));
        redo->setText(tr("Redo (%1)").arg(m_command->title()));
    } else {
        undo->setEnabled(d && d->canUndo());
        redo->setEnabled(d && d->canRedo());
        undo->setText(d && d->canUndo() ? tr("Undo %1").arg(d->undoLabel()) : tr("Undo"));
        redo->setText(d && d->canRedo() ? tr("Redo %1").arg(d->redoLabel()) : tr("Redo"));
    }
    for (QAction* a : {undo, redo}) {
        const QString keys = a->shortcut().toString(QKeySequence::NativeText);
        a->setToolTip(keys.isEmpty() ? a->text() : QStringLiteral("%1 (%2)").arg(a->text(), keys));
    }
    m_registry->action(QStringLiteral("edit.repeat"))->setEnabled(d && !m_command); // Enter is the command's while one runs

    if (m_activeView) {
        m_registry->action(QStringLiteral("view.section"))->setChecked(activeView()->section().has_value());
        static const std::pair<render::DisplayStyle, const char*> styles[] = {
            {render::DisplayStyle::ShadedWithEdges, "view.style.shadedEdges"},
            {render::DisplayStyle::Shaded, "view.style.shaded"},
            {render::DisplayStyle::HiddenLinesRemoved, "view.style.hlr"},
            {render::DisplayStyle::HiddenLinesVisible, "view.style.hlv"},
            {render::DisplayStyle::Wireframe, "view.style.wireframe"},
        };
        for (const auto& [style, id] : styles) {
            if (m_activeView->viewer() && style == m_activeView->viewer()->displayStyle()) {
                m_registry->action(QString::fromLatin1(id))->setChecked(true);
            }
        }
        long errors = 0;
        long warnings = 0;
        if (const assembly::AssemblyDocument* a = m_activeView->assembly()) {
            const assembly::AssemblyModel& m = a->model();
            const int components = static_cast<int>(m.components.size());
            const int free = static_cast<int>(std::count_if(m.components.begin(), m.components.end(), [](const assembly::Component& c) {
                return c.part && !c.suppressed && c.freedom > 0;
            }));
            m_statusState->setText(!m_stateText.isEmpty() ? m_stateText
                                   : free > 0 ? tr("%n component(s), %1 not fully defined", nullptr, components).arg(free)
                                              : tr("%n component(s)", nullptr, components));
            for (const assembly::Component& c : m.components) {
                errors += c.state != assembly::ComponentState::Ok ? 1 : 0;
            }
            for (const assembly::Mate& mate : m.mates) {
                const bool bad = mate.state == assembly::MateState::Broken || mate.state == assembly::MateState::Conflicting ||
                                 mate.state == assembly::MateState::Unsupported;
                errors += bad ? 1 : 0;
                warnings += !bad && (mate.state == assembly::MateState::Redundant || mate.warning) ? 1 : 0;
            }
        } else if (const drawing::DrawingDocument* s = m_activeView->drawing()) {
            const drawing::Sheet& sheet = s->sheet();
            m_statusState->setText(!m_stateText.isEmpty()
                                       ? m_stateText
                                       : tr("%1   %2   Scale %3")
                                             .arg(sheet.name, QString::fromLatin1(drawing::sizeOf(sheet.paper).name),
                                                  drawing::scaleText(sheet.scale)));
            for (const drawing::Sheet& each : s->model().sheets) {
                for (const drawing::View& v : each.views) {
                    const bool bad = v.state == drawing::ViewState::Missing || v.state == drawing::ViewState::Failed;
                    errors += bad ? 1 : 0;
                    warnings += v.state == drawing::ViewState::Warning ? 1 : 0;
                }
                for (const drawing::Annotation& n : each.annotations) {
                    errors += n.state == drawing::AnnotationState::Dangling ? 1 : 0;
                    warnings += n.state == drawing::AnnotationState::Warning ? 1 : 0;
                }
            }
        } else if (m_activeView->document()) {
            const int bodies = static_cast<int>(m_activeView->document()->model().bodies.size());
            m_statusState->setText(m_stateText.isEmpty() ? tr("%n body(s)", nullptr, bodies) : m_stateText);
            const std::vector<RebuildIssue> issues = rebuildIssues(m_activeView->document()->model());
            errors = std::count_if(issues.begin(), issues.end(), [](const RebuildIssue& i) { return i.error; });
            warnings = static_cast<long>(issues.size()) - errors;
        } else {
            m_statusState->setText(m_stateText.isEmpty() ? python::documentTypes().find(d->type())->name : m_stateText);
            warnings = activeBoard() ? static_cast<long>(activeBoard()->problems().size()) : 0;
        }
        m_statusIssues->setText(errors > 0 ? tr("%n error(s)", nullptr, static_cast<int>(errors))
                                           : tr("%n warning(s)", nullptr, static_cast<int>(warnings)));
        m_statusIssues->setStyleSheet(errors > 0 ? QStringLiteral("color: #d03030;") : QStringLiteral("color: #b07408;"));
        m_statusIssues->setVisible(errors + warnings > 0);
    } else {
        m_registry->action(QStringLiteral("view.section"))->setChecked(false);
        m_statusState->setText(tr("No document"));
        m_statusIssues->hide();
    }
    updateSketchActions();
}

void MainWindow::openFiles(const QStringList& paths) {
    if (Settings::global().get<bool>("ui.previewBoards", false) && partFiles(paths)) {
        importParts(this, paths);
        return;
    }
    QStringList artwork;
    for (const QString& path : paths) {
        if (isArtwork(path)) artwork << path;
        else openFile(path);
    }
    if (!artwork.isEmpty()) openGerberFiles(artwork);
}

void MainWindow::openFile(const QString& path) {
    if (isPartFile(path)) {
        importParts(this, {path});
        return;
    }
    if (isArtwork(path)) {
        openGerberFiles({path});
        return;
    }
    if (path.isEmpty()) {
        return;
    }
    if (python::documentTypes().forFile(path)) {
        openNative(path);
        return;
    }
    if (doc::isOutlineFile(path)) {
        openOutline(path);
        return;
    }
    if (!doc::isImportFile(path)) {
        QMessageBox::information(
            this, tr("Open"),
            doc::DocumentTypes::unknownFile(path) + QStringLiteral("\n\n") +
                tr("It opens its own files (%1), STEP, IGES and BREP files (.step, .stp, .iges, .igs, .brep, .brp), meshes "
                   "(.stl, .obj, .3mf) and DXF or SVG files.")
                    .arg(python::documentTypes().suffixes().join(QStringLiteral(", "))));
        return;
    }
    importAsync(path, false);
}

void MainWindow::openOutline(const QString& path) {
    QString error, notes;
    int curves = 0;
    std::optional<doc::PartModel> model = doc::partOfOutline(path, defaultUnits(), &error, &curves, &notes);
    if (!model) {
        QMessageBox::warning(this, tr("Open"), error + QStringLiteral("\n\n") + path);
        return;
    }
    addDocument(std::make_unique<doc::Document>(doc::DocumentType::Part, QFileInfo(path).completeBaseName(), std::move(*model)));
    if (m_activeView) { // the drawing as it was drawn
        m_activeView->viewer()->setStandardView(render::StandardView::Front);
        m_activeView->viewer()->fitAll();
    }
    addRecentFile(path);
    const QString said = tr("%n curve(s) of the file are in Sketch1 on the Front plane: extrude it to make a body.", nullptr, curves);
    showStatus(notes.isEmpty() ? said : said + QLatin1Char(' ') + notes, notes.isEmpty() ? 10000 : 15000);
}

void MainWindow::insertFile(const QString& path) {
    if (!activeDocument()) {
        openFile(path);
        return;
    }
    importAsync(path, true);
}

void MainWindow::importAsync(const QString& path, bool insert) {
    if (m_importsBusy > 0) {
        showStatus(tr("Still importing the previous file…"), 3000);
        return;
    }
    if (m_autosave) {
        autosaveNow(); // files from elsewhere can be damaged in ways no reader expects
    }
    ++m_importsBusy;
    rememberFolder(path);
    statusBar()->showMessage(tr("Importing %1…").arg(QFileInfo(path).fileName()));
    QApplication::setOverrideCursor(Qt::BusyCursor);

    QPointer<DocumentView> target = insert ? m_activeView : nullptr;
    auto* watcher = new QFutureWatcher<kernel::ImportResult>(this);
    connect(watcher, &QFutureWatcher<kernel::ImportResult>::finished, this, [this, watcher, path, insert, target] {
        QApplication::restoreOverrideCursor();
        --m_importsBusy;
        if (insert && target) {
            setActiveView(target);
            m_documents->setCurrentWidget(target);
        }
        finishImport(watcher->result(), path, insert && target);
        watcher->deleteLater();
    });
    const std::filesystem::path file = path.toStdWString();
    watcher->setFuture(QtConcurrent::run([file] { return kernel::importFile(file); }));
}

void MainWindow::finishImport(const kernel::ImportResult& result, const QString& path, bool insert) {
    if (!result.ok || result.roots.empty()) {
        statusBar()->showMessage(tr("Import failed."), 5000);
        QMessageBox::warning(this, tr("Import failed"),
                             tr("%1\n\n%2").arg(QFileInfo(path).fileName(),
                                                result.ok ? tr("The file has no shapes.") : q(result.error)));
        emit importFinished(false);
        return;
    }
    if (!insert && offerStepAssembly(result, path)) {
        return;
    }
    const int count = static_cast<int>(result.roots.size());

    if (insert) {
        doc::Document* d = activeDocument();
        d->transact(tr("Import Body"), [&](doc::PartModel& m) { return doc::addImported(m, result, path) > 0; });
        m_activeView->viewer()->fitAll();
    } else {
        // An untouched new part (e.g. Part1 at start-up) is replaced rather than kept beside it.
        closePristine();
        doc::PartModel model;
        model.units = defaultUnits();
        doc::addImported(model, result, path);
        auto document = std::make_unique<doc::Document>(doc::DocumentType::Part, QFileInfo(path).completeBaseName(),
                                                        std::move(model));
        document->setFilePath(path);
        addDocument(std::move(document));
        addRecentFile(path);
    }

    statusBar()->showMessage(tr("%1 %2: %n body(s) in %3 s", nullptr, count)
                                 .arg(insert ? tr("Inserted") : tr("Opened"), QFileInfo(path).fileName(),
                                      QString::number(result.seconds, 'f', 2)),
                             8000);
    emit importFinished(true);
}

void MainWindow::rememberFolder(const QString& file) {
    if (!m_testing) { // test runs leave the user's settings as they were
        Settings::global().set("files.lastDir", QFileInfo(file).absolutePath().toStdString());
    }
}

void MainWindow::addRecentFile(const QString& path) {
    if (m_testing) {
        return;
    }
    Settings& s = Settings::global();
    auto recent = s.get<std::vector<std::string>>("files.recent", {});
    const std::string entry = QFileInfo(path).absoluteFilePath().toStdString();
    recent.erase(std::remove(recent.begin(), recent.end(), entry), recent.end());
    recent.insert(recent.begin(), entry);
    const auto max = static_cast<size_t>(std::max(0, s.get<int>("files.recentMax", 10)));
    if (recent.size() > max) {
        recent.resize(max);
    }
    s.set("files.recent", recent);
}

// --- Interactive commands ------------------------------------------------------------------------------

void MainWindow::startCommand(std::unique_ptr<InteractiveCommand> command) {
    if (!m_activeView) {
        refuse(tr("Open or create a part first."));
        return;
    }
    if (m_command) {
        finishCommand(m_command->keepOnInterrupt());
        if (m_command) {
            return; // the running command could not finish (needs more input)
        }
    }
    m_activeView->toggleFlatPattern();
    m_command = std::move(command);
    InteractiveCommand* cmd = m_command.get();
    connect(cmd, &InteractiveCommand::finishRequested, this, [this] { finishCommand(true); }, Qt::QueuedConnection);
    connect(cmd, &InteractiveCommand::stateChanged, this, &MainWindow::updateDocumentState);
    if (sketchEditor() && m_sketchTab >= 0) {
        m_commandBar->setCurrentTab(m_sketchTab);
    }

    m_panel->begin(cmd->title(), cmd->iconName(), cmd->confirms());
    m_managerTabs->setCurrentWidget(m_panel);
    m_activeView->corner()->showFor(cmd->confirms());
    for (QShortcut* key : m_commandKeys) {
        key->setEnabled(true);
    }
    m_registry->action(QStringLiteral("edit.repeat"))->setEnabled(false); // Enter is the command's now
    cmd->start();
    spdlog::info("command started: {}", cmd->id().toStdString());
}

void MainWindow::finishCommand(bool accept, bool force) {
    if (!m_command) {
        return;
    }
    if (!accept && !force && !m_command->confirmCancel()) {
        return;
    }
    // Commit a value still being typed (fields apply on focus-out).
    if (QWidget* focus = QApplication::focusWidget(); focus && m_panel->isAncestorOf(focus)) {
        focus->clearFocus();
    }
    // Not with the value from before in place of one that cannot be used.
    if (LengthField* field = accept && m_command->confirms() ? m_panel->unusable() : nullptr) {
        showStatus(field->problem(), 8000);
        field->setFocus();
        return;
    }
    {
        const QScopedValueRollback finishing(m_finishingCommand, true);
        if (accept && m_command->confirms()) {
            if (!m_command->accept()) {
                return; // the command wants more input
            }
        } else {
            m_command->cancel();
        }
    }
    spdlog::info("command {}: {}", accept ? "ok" : "cancelled", m_command->id().toStdString());

    InteractiveCommand* done = m_command.release();
    done->deleteLater(); // may be in one of its own signals
    m_panel->clear();
    m_managerTabs->setCurrentWidget(m_treeStack);
    for (QShortcut* key : m_commandKeys) {
        key->setEnabled(false);
    }
    for (DocumentView* view : views()) {
        view->corner()->hide();
        for (SheetCanvas* canvas : view->canvases()) {
            canvas->setTool(nullptr);
        }
        if (view->viewer()) {
            view->viewer()->clearTemporary();
            view->viewer()->setSelectionFilter(true, true, true);
        }
    }
    updateDocumentState();
    updateSelectionStatus();
}

// --- Sketches ----------------------------------------------------------------------------------------------

SketchEditor* MainWindow::sketchEditor() const { return dynamic_cast<SketchEditor*>(m_command.get()); }

void MainWindow::setStateText(const QString& text) {
    m_stateText = text;
    updateDocumentState();
}

void MainWindow::updateSketchActions() {
    SketchEditor* editor = sketchEditor();
    for (const SketchToolDef& def : kSketchTools) {
        if (QAction* a = m_registry->action(QString::fromLatin1(def.id))) {
            a->setEnabled(editor != nullptr);
            a->setChecked(editor && editor->tool() == def.tool);
        }
    }
    for (const char* id : {"sketch.relation", "sketch.construction", "sketch.importDxf", "sketch.export"}) {
        if (QAction* a = m_registry->action(QString::fromLatin1(id))) {
            a->setEnabled(editor != nullptr);
        }
    }
    if (QAction* a = m_registry->action(QStringLiteral("sketch.sketch"))) {
        a->setChecked(editor != nullptr);
        a->setText(editor ? tr("Exit Sketch") : tr("Sketch"));
    }
}

void MainWindow::startSketch() {
    if (sketchEditor()) {
        finishCommand(true); // the Sketch button doubles as Exit Sketch
        return;
    }
    if (!activeDocument() || !m_activeView) {
        refuse(tr("Open or create a part first."));
        return;
    }
    if (!m_command) {
        if (const QUuid id = m_tree->selectedSketch(); !id.isNull()) {
            editSketch(id);
            return;
        }
        // A plane picked in the Feature Tree: a default plane or a reference plane that built.
        if (const int which = m_tree->selectedDefaultPlane(); which >= 0) {
            startSketchOn(referencePlane(which), referencePlaneName(which));
            return;
        }
        if (const QUuid id = m_tree->selectedFeature(); !id.isNull()) {
            const doc::PartModel& m = activeDocument()->model();
            for (const doc::BuiltPlane& p : m.planes) {
                if (p.id == id) {
                    startSketchOn(p.axes, m.feature(id)->name, std::nullopt, id);
                    return;
                }
            }
        }
        for (const auto& pick : m_activeView->viewer()->selection()) {
            if (const auto plane = kernel::planeOfFace(pick.shape)) {
                const doc::Body* body = activeDocument()->model().body(m_activeView->bodyOf(pick.object));
                std::optional<kernel::FaceRef> ref;
                if (body) {
                    ref = kernel::referenceTo(body->named, TopoDS::Face(pick.shape));
                }
                startSketchOn(facePlane(*plane), body ? tr("Face of %1").arg(body->name) : tr("Face"), ref);
                return;
            }
        }
    }
    startCommand(std::make_unique<SketchPlaneCommand>(
        *this, [this](const gp_Ax3& plane, const QString& name, std::optional<kernel::FaceRef> face, const QUuid& onPlane) {
            startSketchOn(plane, name, face, onPlane);
        }));
}

void MainWindow::startSketchOn(const gp_Ax3& plane, const QString& planeName, const std::optional<kernel::FaceRef>& face,
                               const QUuid& onPlane) {
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    doc::SketchFeature feature;
    feature.name = tr("Sketch%1").arg(d->model().sketchCount + 1);
    feature.planeName = planeName;
    feature.plane = plane;
    feature.face = face;
    feature.onPlane = onPlane;
    startCommand(std::make_unique<SketchEditor>(*this, std::move(feature), true));
}

void MainWindow::editSketch(const QUuid& id) {
    doc::Document* d = activeDocument();
    const doc::SketchFeature* feature = d ? d->model().sketch(id) : nullptr;
    if (!feature) {
        return;
    }
    if (SketchEditor* editor = sketchEditor(); editor && editor->sketchId() == id) {
        return;
    }
    startCommand(std::make_unique<SketchEditor>(*this, *feature, false));
}

// Whether `name` can be given to a sketch or feature; says why not, and puts the tree right again.
bool MainWindow::nameIsFree(const QUuid& id, const QString& name) {
    const doc::Document* d = activeDocument();
    if (!d || !doc::featureNameTaken(d->model(), name, id)) {
        return true;
    }
    m_tree->refresh();
    showStatus(tr("There already is a feature called %1. Equations find features by their names, so each needs its own.").arg(name),
               8000);
    return false;
}

void MainWindow::renameSketch(const QUuid& id, const QString& name) {
    if (doc::Document* d = activeDocument(); d && nameIsFree(id, name)) {
        d->transact(tr("Rename Sketch"), [&](doc::PartModel& m) {
            doc::SketchFeature* s = m.sketch(id);
            if (!s) {
                return false;
            }
            doc::renameInEquations(m, s->name, name);
            s->name = name;
            return true;
        });
    }
}

void MainWindow::setSketchVisible(const QUuid& id, bool visible) {
    if (doc::Document* d = activeDocument()) {
        d->transact(visible ? tr("Show Sketch") : tr("Hide Sketch"), [&](doc::PartModel& m) {
            doc::SketchFeature* s = m.sketch(id);
            if (!s) {
                return false;
            }
            s->visible = visible;
            return true;
        });
    }
}

void MainWindow::deleteSketch(const QUuid& id) {
    if (SketchEditor* editor = sketchEditor(); editor && editor->sketchId() == id) {
        showStatus(tr("Exit the sketch before deleting it."));
        return;
    }
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    QUuid consumer;
    if (const doc::Feature* f = d->model().consumerOf(id)) {
        const doc::SketchFeature* s = d->model().sketch(id);
        if (QMessageBox::question(this, tr("Delete Sketch"),
                                  tr("%1 is used by %2. Delete both?").arg(s ? s->name : QString(), f->name)) !=
            QMessageBox::Yes) {
            return;
        }
        consumer = f->id;
    }
    d->transact(tr("Delete Sketch"), [&](doc::PartModel& m) {
        std::erase_if(m.features, [&consumer](const doc::Feature& f) { return !consumer.isNull() && f.id == consumer; });
        return std::erase_if(m.sketches, [&id](const doc::SketchFeature& s) { return s.id == id; }) > 0;
    });
}

// --- Part features ------------------------------------------------------------------------------------

void MainWindow::startExtrude(bool cut) {
    const QUuid sketch = sketchForFeature();
    if (!sketch.isNull()) {
        startCommand(std::make_unique<ExtrudeCommand>(*this, sketch, cut));
    }
}

void MainWindow::startRevolve(bool cut) {
    const QUuid sketch = sketchForFeature();
    if (!sketch.isNull()) {
        startCommand(std::make_unique<RevolveCommand>(*this, sketch, cut));
    }
}

bool MainWindow::readyForBodyFeature() {
    doc::Document* d = activeDocument();
    if (!d || !m_activeView) {
        refuse(tr("Open or create a part first."));
        return false;
    }
    if (sketchEditor()) {
        finishCommand(true); // leave the sketch; the picks are on the model
    }
    if (d->model().bodies.empty()) {
        refuse(tr("There is no body to work on yet: extrude or revolve a sketch first."), 6000);
        return false;
    }
    return true;
}

void MainWindow::startEdgeFeature(doc::FeatureType type) {
    if (readyForBodyFeature()) {
        startCommand(std::make_unique<EdgeFeatureCommand>(*this, type, QUuid(), m_tree->selectedFeature()));
    }
}

void MainWindow::startShell() {
    if (readyForBodyFeature()) {
        startCommand(std::make_unique<ShellCommand>(*this));
    }
}

void MainWindow::startPlane() {
    if (!activeDocument() || !m_activeView) {
        refuse(tr("Open or create a part first."));
        return;
    }
    if (sketchEditor()) {
        finishCommand(true);
    }
    startCommand(std::make_unique<PlaneCommand>(*this));
}

void MainWindow::startMirror() {
    if (readyForBodyFeature()) {
        startCommand(std::make_unique<MirrorCommand>(*this, QUuid(), m_tree->selectedFeature()));
    }
}

void MainWindow::startBodyFeature(doc::FeatureType type) {
    if (readyForBodyFeature()) {
        startCommand(std::make_unique<BodyCommand>(*this, type));
    }
}

void MainWindow::startSweepLoft(doc::FeatureType type, bool cut) {
    const QUuid sketch = sketchForFeature();
    if (!sketch.isNull()) {
        startCommand(std::make_unique<SweepLoftCommand>(*this, type, cut, sketch));
    }
}

void MainWindow::startHole() {
    const QUuid sketch = sketchForFeature();
    if (!sketch.isNull()) {
        startCommand(std::make_unique<HoleCommand>(*this, sketch));
    }
}

void MainWindow::startPattern(doc::PatternType type) {
    if (readyForBodyFeature()) {
        startCommand(std::make_unique<PatternCommand>(*this, type, QUuid(), m_tree->selectedFeature()));
    }
}

void MainWindow::startDraft() {
    if (readyForBodyFeature()) {
        startCommand(std::make_unique<DraftCommand>(*this));
    }
}

QUuid MainWindow::sketchForFeature() {
    doc::Document* d = activeDocument();
    if (!d || !m_activeView) {
        refuse(tr("Open or create a part first."));
        return {};
    }
    QUuid sketch;
    if (SketchEditor* editor = sketchEditor()) {
        sketch = editor->sketchId(); // exit the sketch and extrude it, as the familiar workflow does
        finishCommand(true);
    } else if (m_command) {
        finishCommand(m_command->keepOnInterrupt());
    }
    const doc::PartModel& m = d->model();
    if (sketch.isNull() || !m.sketch(sketch)) {
        sketch = m_tree->selectedSketch();
    }
    if (sketch.isNull()) { // the newest sketch no feature uses yet
        for (auto it = m.features.rbegin(); it != m.features.rend(); ++it) {
            if (it->type == doc::FeatureType::Sketch && !m.consumerOf(it->id)) {
                sketch = it->id;
                break;
            }
        }
    }
    if (sketch.isNull() || !m.sketch(sketch)) {
        refuse(tr("Draw a sketch first (Sketch tab), or select one in the Feature Tree."), 6000);
        return {};
    }
    if (const doc::Feature* f = m.consumerOf(sketch)) {
        refuse(tr("%1 is already used by %2: edit that feature instead.").arg(m.sketch(sketch)->name, f->name), 6000);
        return {};
    }
    return sketch;
}

void MainWindow::editFeature(const QUuid& id) {
    const doc::Document* d = activeDocument();
    const doc::Feature* f = d ? d->model().feature(id) : nullptr;
    if (!f) {
        return;
    }
    if (f->type != doc::FeatureType::Sketch) {
        // Values an equation sets are put back on every rebuild: say which before the user types.
        QStringList driven;
        for (const doc::Equation* eq : doc::equationsSetting(d->model(), id)) {
            driven << QStringLiteral("%1 = %2").arg(eq->target.trimmed(), eq->expression.trimmed());
        }
        if (!driven.isEmpty()) {
            QTimer::singleShot(0, this, [this, text = driven.join(QStringLiteral("; "))] {
                showStatus(tr("Set by equations (change them in Tools > Equations): %1").arg(text), 10000);
            });
        }
    }
    if (f->type == doc::FeatureType::Extrude) {
        startCommand(std::make_unique<ExtrudeCommand>(*this, f->extrude.sketch, f->extrude.cut, id));
    } else if (f->type == doc::FeatureType::Revolve) {
        startCommand(std::make_unique<RevolveCommand>(*this, f->revolve.sketch, f->revolve.cut, id));
    } else if (f->type == doc::FeatureType::Fillet || f->type == doc::FeatureType::Chamfer) {
        startCommand(std::make_unique<EdgeFeatureCommand>(*this, f->type, id));
    } else if (f->type == doc::FeatureType::Rib || f->type == doc::FeatureType::Dome) {
        using Kind = RibDomeCommand::Kind;
        const auto kind = f->type == doc::FeatureType::Dome ? Kind::Dome : f->rib.web ? Kind::Web : Kind::Rib;
        startCommand(std::make_unique<RibDomeCommand>(*this, kind, QUuid(), id));
    } else if (f->type == doc::FeatureType::Thread) {
        startCommand(std::make_unique<ThreadCommand>(*this, id));
    } else if (f->type == doc::FeatureType::Joint || f->type == doc::FeatureType::Dogbone) {
        startCommand(std::make_unique<JointCommand>(
            *this, f->type == doc::FeatureType::Joint ? JointCommand::Kind::Joint : JointCommand::Kind::Dogbone, id));
    } else if (f->type == doc::FeatureType::Emboss) {
        startCommand(std::make_unique<EmbossCommand>(*this, f->emboss.engrave, QUuid(), id));
    } else if (f->type == doc::FeatureType::Curve) {
        startCommand(std::make_unique<CurveCommand>(*this, f->curve.kind, QUuid(), id));
    } else if (f->type == doc::FeatureType::SheetMetal) {
        startCommand(std::make_unique<SheetMetalCommand>(*this, f->sheet.kind, QUuid(), id));
    } else if (f->boardFit) {
        housingFeature(f->type == doc::FeatureType::Plastic, id);
    } else if (f->type == doc::FeatureType::Plastic) {
        startCommand(std::make_unique<PlasticCommand>(*this, f->plastic.kind, id));
    } else if (f->type == doc::FeatureType::Weld) {
        startCommand(std::make_unique<WeldCommand>(*this, f->weld.kind, id));
    } else if (f->type == doc::FeatureType::Primitive) {
        startCommand(std::make_unique<PrimitiveCommand>(*this, f->primitive.kind, QUuid(), id));
    } else if (f->type == doc::FeatureType::Shell) {
        startCommand(std::make_unique<ShellCommand>(*this, id));
    } else if (f->type == doc::FeatureType::Draft) {
        startCommand(std::make_unique<DraftCommand>(*this, id));
    } else if (f->type == doc::FeatureType::Plane) {
        startCommand(std::make_unique<PlaneCommand>(*this, id));
    } else if (f->type == doc::FeatureType::Axis || f->type == doc::FeatureType::Point) {
        startCommand(std::make_unique<AxisPointCommand>(*this, f->type, id));
    } else if (f->type == doc::FeatureType::Mirror) {
        startCommand(std::make_unique<MirrorCommand>(*this, id));
    } else if (f->type == doc::FeatureType::Csys) {
        startCommand(std::make_unique<CsysCommand>(*this, id));
    } else if (f->type == doc::FeatureType::Connection) {
        startCommand(std::make_unique<ConnectionCommand>(*this, f->connection.kind, id));
    } else if (f->type == doc::FeatureType::Route) {
        startRouteCable(id);
    } else if (f->type == doc::FeatureType::SplitBody || f->type == doc::FeatureType::SplitFace ||
               f->type == doc::FeatureType::Scale) {
        startCommand(std::make_unique<SplitScaleCommand>(*this, f->type, id));
    } else if (f->type == doc::FeatureType::FaceEdit) {
        startCommand(std::make_unique<FaceEditCommand>(*this, f->faceEdit.kind, id));
    } else if (f->type == doc::FeatureType::Combine || f->type == doc::FeatureType::Move) {
        startCommand(std::make_unique<BodyCommand>(*this, f->type, id));
    } else if (f->type == doc::FeatureType::Pattern) {
        startCommand(std::make_unique<PatternCommand>(*this, f->pattern.type, id));
    } else if (f->type == doc::FeatureType::Hole) {
        startCommand(std::make_unique<HoleCommand>(*this, f->hole.sketch, id));
    } else if (f->type == doc::FeatureType::Surface) {
        startCommand(std::make_unique<SurfaceCommand>(*this, f->surface.kind, QUuid(), id));
    } else if (f->type == doc::FeatureType::Sweep || f->type == doc::FeatureType::Loft) {
        const bool cut = f->type == doc::FeatureType::Sweep ? f->sweep.cut : f->loft.cut;
        startCommand(std::make_unique<SweepLoftCommand>(*this, f->type, cut, QUuid(), id));
    } else if (f->type == doc::FeatureType::Sketch) {
        editSketch(id);
    } else if (f->type == doc::FeatureType::Fitting) {
        editEquations(); // where its sizes are
    } else if (f->type == doc::FeatureType::Unknown) {
        showStatus(f->message, 10000); // why it cannot be edited here
    }
}

void MainWindow::renameFeature(const QUuid& id, const QString& name) {
    if (doc::Document* d = activeDocument(); d && nameIsFree(id, name)) {
        d->transact(tr("Rename Feature"), [&](doc::PartModel& m) {
            doc::Feature* f = m.feature(id);
            if (!f || f->type == doc::FeatureType::Sketch) {
                return false;
            }
            doc::renameInEquations(m, f->name, name);
            f->name = name;
            return true;
        });
    }
}

void MainWindow::suppressFeature(const QUuid& id, bool suppressed) {
    if (doc::Document* d = activeDocument()) {
        d->transact(suppressed ? tr("Suppress") : tr("Unsuppress"), [&](doc::PartModel& m) {
            doc::Feature* f = m.feature(id);
            if (!f) {
                return false;
            }
            f->suppressed = suppressed;
            return true;
        });
    }
}

void MainWindow::deleteFeature(const QUuid& id) {
    doc::Document* d = activeDocument();
    const doc::Feature* f = d ? d->model().feature(id) : nullptr;
    if (!f) {
        return;
    }
    if (f->type == doc::FeatureType::Sketch) {
        deleteSketch(id);
        return;
    }
    if (m_command) {
        finishCommand(false, true);
    }
    const QString name = f->name;
    d->transact(tr("Delete %1").arg(name), [&](doc::PartModel& m) {
        const doc::Feature* x = m.feature(id);
        if (!x) {
            return false;
        }
        for (const QUuid& used : x->sketchesUsed()) {
            if (doc::SketchFeature* s = m.sketch(used)) {
                s->visible = true; // its sketches stay, shown again
            }
        }
        std::erase_if(m.features, [&id](const doc::Feature& g) { return g.id == id; });
        return true;
    });
    showStatus(tr("Deleted %1. Ctrl+Z brings it back.").arg(name));
}

void MainWindow::setRollback(int index) {
    if (doc::Document* d = activeDocument()) {
        d->transact(index < 0 ? tr("Roll to End") : tr("Roll Back"), [&](doc::PartModel& m) {
            m.rollback = index;
            return true;
        });
    }
}

// --- Native files -------------------------------------------------------------------------------------

bool MainWindow::saveDocument(DocumentView* view, bool saveAs) {
    if (!view) {
        return false;
    }
    if (m_command && view == m_activeView) {
        finishCommand(m_command->keepOnInterrupt()); // an open sketch is kept and saved
    }
    auto* d = view->base();
    const auto& types = python::documentTypes();
    const auto* kind = types.find(d->type());
    const auto& ui = m_documentUi.at(d->type().key);
    QString path = d->filePath();
    if (saveAs || types.forFile(path) != kind) {
        QString dir = path.isEmpty() ? QString() : QFileInfo(path).absolutePath();
        if (dir.isEmpty() && ui.suggestedFolder) {
            dir = ui.suggestedFolder(view);
        }
        if (dir.isEmpty()) {
            dir = q(Settings::global().get<std::string>("files.lastDir", ""));
        }
        const QString suggestion = QDir(dir).filePath(d->title() + kind->suffix());
        QString filters = kind->filter();
        const QString text = tr("%1 as plain text, for version control (%2)").arg(kind->filterName, kind->pattern());
        QString chosen = filters;
        if (kind->text) {
            filters += QStringLiteral(";;") + text;
            if (d->plainText()) {
                chosen = text;
            }
        }
        path = QFileDialog::getSaveFileName(this, tr("Save As"), suggestion, filters, &chosen);
        if (path.isEmpty()) {
            return false;
        }
        if (kind->text) {
            d->setPlainText(chosen == text);
        }
        if (types.forFile(path) != kind) {
            path += kind->suffix();
        }
    }
    if (!mayWrite(view, path)) {
        return false;
    }
    QString error;
    if (!python::writeDocument(*d, path, &error)) {
        QMessageBox::warning(this, tr("Save"), error);
        return false;
    }
    if (m_autosave) {
        m_autosave->remove(d->id());
    }
    addRecentFile(path);
    rememberFolder(path);
    if (ui.saved) {
        ui.saved(view, path);
    } else {
        showStatus(tr("Saved %1.").arg(QDir::toNativeSeparators(path)));
    }
    updateTabText(view);
    if (!view->drawing()) {
        reloadAssembliesUsing(path);
    }
    watchFiles();
    return true;
}

bool MainWindow::typingKey(QObject* to, QEvent* event) {
    if (event->type() != QEvent::ShortcutOverride || !m_command || to != QApplication::focusWidget()) {
        return false;
    }
    auto* key = static_cast<QKeyEvent*>(event);
    const bool enter = (key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter) &&
                       (key->modifiers() & ~Qt::KeypadModifier) == Qt::NoModifier;
    const bool escape = key->key() == Qt::Key_Escape && key->modifiers() == Qt::NoModifier;
    QWidget* box = enter || escape ? typingIn() : nullptr;
    if (!box) {
        return false;
    }
    if (escape) {
        auto* field = qobject_cast<LengthField*>(box);
        if (!field) {
            return false; // Esc cancels as usual
        }
        field->revert();
    } else if (QLineEdit* line = qobject_cast<QLineEdit*>(box) ? qobject_cast<QLineEdit*>(box) : box->findChild<QLineEdit*>()) {
        // Once the box has taken Enter what it shows is confirmed (unless it could not be read), so
        // Enter again is OK.
        QTimer::singleShot(0, line, [line] {
            if (!line->property("invalid").toBool()) {
                line->setModified(false);
            }
        });
    }
    event->accept(); // the key goes to the box, not to the command
    return true;
}

QWidget* MainWindow::typingIn() const {
    QWidget* box = QApplication::focusWidget();
    if (!box || !box->isEnabled() || (m_activeView && m_activeView->isAncestorOf(box))) {
        return nullptr; // the graphics area's own boxes (a sketch's value box) go by the command
    }
    if (qobject_cast<QPlainTextEdit*>(box)) {
        return box; // the console: Enter runs what was typed
    }
    // A line (on its own, or the one in a spin box or a combo box) with text not yet confirmed.
    const QLineEdit* line = qobject_cast<QLineEdit*>(box);
    if (!line && (qobject_cast<QAbstractSpinBox*>(box) || qobject_cast<QComboBox*>(box))) {
        line = box->findChild<QLineEdit*>();
    }
    return line && !line->isReadOnly() && line->isModified() ? box : nullptr;
}

bool MainWindow::hasUnsavedWork(const DocumentView* view) const {
    return view->base()->isModified() || (view == m_activeView && m_command && m_command->hasChanges());
}

// A new, empty part makes room for the document that is opened. What an open sketch has in it counts.
void MainWindow::closePristine() {
    const doc::Document* d = activeDocument();
    if (d && d->isPristine() && d->filePath().isEmpty() && !hasUnsavedWork(m_activeView)) {
        closeDocument(m_documents->indexOf(m_activeView));
    }
}

DocumentView* MainWindow::viewOfFile(const QString& path, const DocumentView* except) const {
    for (DocumentView* view : views()) {
        if (view != except && isSameFile(view->base()->filePath(), path)) {
            return view;
        }
    }
    return nullptr;
}

bool MainWindow::mayWrite(const DocumentView* view, const QString& path) {
    const QFileInfo info(path);
    if (viewOfFile(path, view)) {
        QMessageBox::warning(this, tr("Save"),
                             tr("%1 is open in another tab. Choose another name, or close that tab first.").arg(info.fileName()));
        return false;
    }
    const doc::DocumentBase* d = view->base();
    return !isSameFile(d->filePath(), path) || !info.exists() || !d->fileTime().isValid() || info.lastModified() == d->fileTime() ||
           QMessageBox::question(this, tr("Save"),
                                 tr("%1 was changed outside this window since it was opened here. Replace it with what you have here?\n\n"
                                    "The version on the disk would be kept as %1.bak.")
                                     .arg(info.fileName()),
                                 QMessageBox::Yes | QMessageBox::No, QMessageBox::No) == QMessageBox::Yes;
}

bool MainWindow::confirmClose(DocumentView* view) {
    doc::DocumentBase* d = view->base();
    if (!hasUnsavedWork(view)) {
        return true;
    }
    m_documents->setCurrentWidget(view); // what is being asked about
    const auto answer =
        QMessageBox::question(this, tr("Close"), tr("Save changes to %1?").arg(d->title()),
                              QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel, QMessageBox::Save);
    if (answer == QMessageBox::Cancel) {
        return false;
    }
    return answer == QMessageBox::Discard || saveDocument(view, false);
}

void MainWindow::watchFiles() {
    QStringList files;
    for (DocumentView* view : views()) {
        if (const QString path = view->base()->filePath(); !path.isEmpty() && QFileInfo::exists(path)) {
            files << QFileInfo(path).absoluteFilePath();
        }
    }
    files.removeDuplicates();
    QStringList gone = m_watcher->files();
    for (const QString& f : files) {
        gone.removeAll(f);
    }
    if (!gone.isEmpty()) {
        m_watcher->removePaths(gone);
    }
    QStringList added;
    for (const QString& f : files) {
        if (!m_watcher->files().contains(f)) {
            added << f;
        }
    }
    if (!added.isEmpty()) {
        m_watcher->addPaths(added); // again after a file was replaced: the old one's watch ends with it
    }
}

bool MainWindow::reloadView(DocumentView* view, QString* error) {
    if (view == m_activeView && m_command) {
        finishCommand(false, true); // what it showed was of the model as it was
    }
    QApplication::setOverrideCursor(Qt::BusyCursor);
    const bool ok = python::reloadDocument(*view->base(), newDocumentUnits(), *m_partCache, error);
    QApplication::restoreOverrideCursor();
    if (!ok) {
        return false;
    }
    m_diskAsked.erase(view->base()->id());
    updateTabText(view);
    if (!view->drawing()) {
        reloadAssembliesUsing(view->base()->filePath());
    }
    showStatus(tr("%1 was changed outside this window and was read again (Undo goes back to what was here).")
                   .arg(QFileInfo(view->base()->filePath()).fileName()),
               10000);
    return true;
}

bool MainWindow::reopenView(DocumentView* view, QString* error) {
    doc::DocumentBase* d = view->base();
    if (!python::changedOnDisk(*d)) {
        return true;
    }
    if (hasUnsavedWork(view)) {
        *error = tr("%1 is open with changes that are not saved, and the file was changed since it was opened. "
                    "Save it under another name, or close it without saving, then open it again.")
                     .arg(QFileInfo(d->filePath()).fileName());
        return false;
    }
    return reloadView(view, error);
}

void MainWindow::checkFilesOnDisk(DocumentView* only) {
    if (m_checkingDisk) {
        return;
    }
    const QScopedValueRollback busy(m_checkingDisk, true);
    std::vector<QPointer<DocumentView>> all;
    for (DocumentView* view : views()) {
        all.emplace_back(view);
    }
    for (size_t i = 0; i < all.size(); ++i) {
        DocumentView* view = all[i];
        if (!view) {
            continue; // closed by a script while a question was open
        }
        doc::DocumentBase* d = view->base();
        if ((only && view != only) || !python::changedOnDisk(*d)) {
            continue;
        }
        const QDateTime written = QFileInfo(d->filePath()).lastModified();
        if (const auto asked = m_diskAsked.find(d->id()); !only && asked != m_diskAsked.end() && asked->second == written) {
            continue; // kept as it is here before
        }
        if (view == m_activeView && m_command && !only) {
            m_diskTimer->start(1000); // once the command is over
            continue;
        }
        const QString name = QFileInfo(d->filePath()).fileName();
        if (hasUnsavedWork(view)) {
            m_documents->setCurrentWidget(view); // what is being asked about
            const auto answer = QMessageBox::question(
                this, tr("Changed on disk"),
                tr("%1 was changed outside this window, and has changes here that are not saved.\n\n"
                   "Read the file again and lose the changes here?")
                    .arg(name),
                QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
            // Scripts go on while the question is open: the answer is for the file and the document as they were.
            if (!all[i] || !python::changedOnDisk(*d)) {
                continue;
            }
            if (QFileInfo(d->filePath()).lastModified() != written) {
                --i; // changed once more: asked again
                continue;
            }
            if (answer != QMessageBox::Yes) {
                m_diskAsked[d->id()] = written; // saving later still asks before writing over it
                continue;
            }
        }
        QString error;
        if (!reloadView(view, &error)) {
            m_diskAsked[d->id()] = written;
            QMessageBox::warning(this, tr("Changed on disk"), tr("%1 was changed outside this window and cannot be read again.\n\n%2").arg(name, error));
        }
    }
    watchFiles();
}

void MainWindow::openNative(const QString& path) {
    const QString absolute = QFileInfo(path).absoluteFilePath();
    if (DocumentView* view = viewOfFile(absolute)) {
        m_documents->setCurrentWidget(view); // already open
        checkFilesOnDisk(view);
        return;
    }
    QApplication::setOverrideCursor(Qt::BusyCursor);
    QString error;
    auto document = python::loadDocument(absolute, defaultUnits(), *m_partCache, &error);
    if (!document || !m_documentUi.contains(document->type().key)) {
        QApplication::restoreOverrideCursor();
        QMessageBox::warning(this, tr("Open"), document ? doc::DocumentTypes::unknownFile(path) : error);
        return;
    }
    closePristine();
    auto* view = addDocument(std::move(document));
    QApplication::restoreOverrideCursor();
    addRecentFile(absolute);
    rememberFolder(path);
    const auto& ui = m_documentUi.at(view->base()->type().key);
    if (ui.opened) {
        ui.opened(view, absolute);
    } else {
        showStatus(tr("Opened %1.").arg(QFileInfo(path).fileName()), 6000);
    }
}

void MainWindow::partOpened(DocumentView* view, const QString& path) {
    const auto* document = view->document();
    int errors = 0;
    for (const doc::Feature& f : document->model().features) {
        errors += f.state == doc::FeatureState::Error ? 1 : 0;
    }
    showStatus(errors ? tr("Opened %1: %n feature(s) did not rebuild (red in the Feature Tree).", nullptr, errors)
                            .arg(QFileInfo(path).fileName())
                      : tr("Opened %1.").arg(QFileInfo(path).fileName()),
               6000);
    spdlog::info("opened part {} ({} features, {} errors)", path.toStdString(), activeDocument()->model().features.size(), errors);
}

// --- Export ------------------------------------------------------------------------------------------

void MainWindow::exportDocument(bool finished) {
    if (activeDrawing()) {
        exportDrawing();
        return;
    }
    auto* board = activeBoard();
    if (board && !finished && !m_activeView->board()->showsSolid()) {
        exportPages();
        return;
    }
    doc::Document* d = board ? nullptr : activeDocument();
    assembly::AssemblyDocument* a = activeAssembly();
    if (!d && !a && !board) {
        return;
    }
    if (m_importsBusy > 0 || m_exportsBusy > 0) {
        showStatus(tr("Still busy with the previous file…"), 3000);
        return;
    }
    const QString title = m_activeView->base()->title();
    const auto isVisible = [](const doc::Body& b) { return b.visible && !b.shape.IsNull(); };
    const bool any = board || (d && std::ranges::any_of(d->model().bodies, isVisible)) ||
                     (a && std::ranges::any_of(a->model().components, [](const assembly::Component& c) {
                         return c.part && !c.suppressed && !c.hidden;
                     }));
    if (!any) {
        QMessageBox::information(this, tr("Export"), tr("%1 has nothing visible to export.").arg(title));
        return;
    }

    Settings& s = Settings::global();
    struct Filter {
        kernel::ExportFormat format;
        QString text;
    };
    const std::vector<Filter> filters{{kernel::ExportFormat::Step, tr("STEP (*.step *.stp)")},
                                      {kernel::ExportFormat::Iges, tr("IGES (*.iges *.igs)")},
                                      {kernel::ExportFormat::Brep, tr("BREP (*.brep *.brp)")},
                                      {kernel::ExportFormat::Stl, tr("STL mesh (*.stl)")},
                                      {kernel::ExportFormat::Obj, tr("OBJ mesh (*.obj)")},
                                      {kernel::ExportFormat::Glb, tr("glTF binary (*.glb)")},
                                      {kernel::ExportFormat::ThreeMf, tr("3MF for 3D printing (*.3mf)")}};
    const QString lastExtension = q(s.get<std::string>("export.lastFormat", "step"));
    QStringList texts;
    QString selected = filters.front().text;
    for (const Filter& f : filters) {
        texts << f.text;
        if (lastExtension == QLatin1String(kernel::exportExtension(f.format))) {
            selected = f.text;
        }
    }
    const QString urdf = tr("URDF for robot simulators (*.urdf)");
    if (a) {
        texts << urdf;
    }
    const QString dir = q(s.get<std::string>("files.exportDir", s.get<std::string>("files.lastDir", "")));
    const QString suggestion = QDir(dir).filePath(title + QLatin1Char('.') + lastExtension);
    QString path =
        QFileDialog::getSaveFileName(this, tr("Export"), suggestion, texts.join(QStringLiteral(";;")), &selected);
    if (path.isEmpty()) {
        return;
    }
    if (a && (selected == urdf || QFileInfo(path).suffix().compare(QLatin1String("urdf"), Qt::CaseInsensitive) == 0)) {
        if (QFileInfo(path).suffix().compare(QLatin1String("urdf"), Qt::CaseInsensitive) != 0) {
            path += QStringLiteral(".urdf");
        }
        s.set("files.exportDir", QFileInfo(path).absolutePath().toStdString());
        exportUrdf(*a, path);
        return;
    }
    std::optional<kernel::ExportFormat> format = kernel::exportFormatFor(path.toStdWString());
    if (!format) {
        format = kernel::ExportFormat::Step;
        for (const Filter& f : filters) {
            if (f.text == selected) {
                format = f.format;
            }
        }
        path += QLatin1Char('.') + QLatin1String(kernel::exportExtension(*format));
    }
    s.set("export.lastFormat", std::string(kernel::exportExtension(*format)));
    s.set("files.exportDir", QFileInfo(path).absolutePath().toStdString());

    // With coordinate systems in the part, the coordinates can be written relative to one of them.
    std::optional<gp_Trsf> into;
    if (d && !d->model().csystems.empty()) {
        QStringList items{tr("Model origin")};
        for (const doc::BuiltCsys& c : d->model().csystems) {
            const doc::Feature* f = d->model().feature(c.id);
            items << (f ? f->name : tr("Coordinate System"));
        }
        bool ok = false;
        const QString item =
            QInputDialog::getItem(this, tr("Export"), tr("Write the coordinates relative to:"), items, 0, false, &ok);
        if (!ok) {
            return;
        }
        if (const qsizetype i = items.indexOf(item); i > 0) {
            gp_Trsf t;
            t.SetTransformation(d->model().csystems[static_cast<size_t>(i - 1)].axes);
            into = t;
        }
    }

    bool exploded = false;
    if (a && !a->model().exploded.isNull()) {
        bool ok = false;
        const QStringList places{tr("Together, as the mates put them"), tr("Apart, as the exploded view shows them")};
        const QString item = QInputDialog::getItem(this, tr("Export"), tr("Write the components:"), places, 0, false, &ok);
        if (!ok) {
            return;
        }
        exploded = item == places.back();
    }

    kernel::ExportOptions options = meshSettings();
    options.stlAscii = s.get<bool>("export.stlAscii", false);
    const bool mesh = kernel::isMeshFormat(*format);
    std::vector<kernel::ExportBody> bodies;
    assembly::AssemblyExport whole;
    if (d) {
        bodies = doc::exportBodiesOf(d->model(), mesh);
    } else if (!prepareFinishedExport(this, board, a ? &a->model() : nullptr, *format, exploded, whole)) {
        return;
    }
    if (into) {
        for (kernel::ExportBody& b : bodies) {
            // Baked into the geometry, not a placement: every reader sees the same coordinates.
            BRepBuilderAPI_Transform moved(b.shape, *into, true);
            if (moved.IsDone()) {
                b.shape = moved.Shape();
            }
        }
    }
    const int count = static_cast<int>(d ? bodies.size() : whole.instances.size());
    QString left; // what is not in the file
    if (const assembly::PartCount parts = a ? assembly::countParts(a->model()) : assembly::PartCount(); parts.hidden + parts.suppressed > 0) {
        left = QLatin1Char(' ') + tr("%1 hidden and %2 suppressed were left out.").arg(parts.hidden).arg(parts.suppressed);
    }

    ++m_exportsBusy;
    const QString name = QFileInfo(path).fileName();
    statusBar()->showMessage(tr("Exporting %1…").arg(name));
    QApplication::setOverrideCursor(Qt::BusyCursor);
    auto* watcher = new QFutureWatcher<kernel::ExportResult>(this);
    connect(watcher, &QFutureWatcher<kernel::ExportResult>::finished, this, [this, watcher, path, name, mesh, count, left] {
        QApplication::restoreOverrideCursor();
        --m_exportsBusy;
        const kernel::ExportResult result = watcher->result();
        watcher->deleteLater();
        if (!result.ok) {
            statusBar()->showMessage(tr("Export failed."), 5000);
            QMessageBox::warning(this, tr("Export failed"), tr("%1\n\n%2").arg(name, q(result.error)));
            return;
        }
        const QString where = QDir::toNativeSeparators(path);
        if (!result.warning.empty()) {
            QMessageBox::warning(this, tr("Export"), tr("%1\n\n%2").arg(where, q(result.warning)));
        }
        showStatus((mesh ? tr("Exported %n item(s) to %1 (%2 triangles).", nullptr, count)
                              .arg(where, QLocale().toString(static_cast<qulonglong>(result.triangles)))
                        : tr("Exported %n item(s) to %1.", nullptr, count).arg(where)) + left,
                   8000);
    });
    const std::filesystem::path file = path.toStdWString();
    const kernel::ExportFormat f = *format;
    const std::string assemblyName = title.toStdString();
    watcher->setFuture(QtConcurrent::run(
        [bodies = std::move(bodies), whole = std::move(whole), isPart = d != nullptr, assemblyName, file, f, options] {
            return isPart ? kernel::exportBodies(bodies, file, f, options)
                          : kernel::exportAssembly(assemblyName, whole.parts, whole.instances, file, f, options, whole.groups);
        }));
}

void MainWindow::exportUrdf(const assembly::AssemblyDocument& a, const QString& path) {
    QApplication::setOverrideCursor(Qt::BusyCursor);
    const assembly::UrdfResult r = assembly::exportUrdf(a.model(), a.title(), path, meshSettings());
    QApplication::restoreOverrideCursor();
    const QString name = QFileInfo(path).fileName();
    if (!r.ok) {
        QMessageBox::warning(this, tr("Export failed"), tr("%1\n\n%2").arg(name, r.error));
        return;
    }
    const QString done = tr("Exported %1: %n link(s), %2 of them moving.", nullptr, r.links - 1).arg(QDir::toNativeSeparators(path)).arg(r.moving);
    showStatus(done, 8000);
    spdlog::info("exported URDF {}: {} links, {} joints ({} moving){}", path.toStdString(), r.links, r.joints, r.moving,
                 r.notes.isEmpty() ? std::string() : "; " + r.notes.join(QStringLiteral("; ")).toStdString());
    if (!r.notes.isEmpty() && !m_testing) {
        QMessageBox::information(this, tr("Export"), done + QStringLiteral("\n\n") + r.notes.join(QLatin1Char('\n')));
    }
}

// --- Autosave and recovery --------------------------------------------------------------------------

void MainWindow::startAutosave(bool ask) {
    if (!m_autosave) {
        m_autosave = std::make_unique<doc::AutosaveSession>(
            QString::fromStdWString(paths::autosaveDir().wstring()), python::documentTypes().suffixes());
        if (!m_autosave->isValid()) {
            m_autosave.reset();
            return;
        }
        m_autosaveTimer = new QTimer(this);
        connect(m_autosaveTimer, &QTimer::timeout, this, &MainWindow::autosaveNow);
        // Exits that skip closeEvent (the smoke test) still count as normal ones.
        connect(qApp, &QCoreApplication::aboutToQuit, this, &MainWindow::stopAutosave);
        applyAutosaveInterval();
    }
    recoverDocuments(ask);
}

bool MainWindow::sessionEnding() {
    Settings::global().save();
    autosaveNow(); // whatever happens now, the next start offers these
    const auto open = views();
    return std::none_of(open.begin(), open.end(), [this](const DocumentView* view) { return hasUnsavedWork(view); });
}

// Windows shuts down or the user signs out. Nothing else tells the app: there is no closeEvent.
bool MainWindow::nativeEvent(const QByteArray& type, void* message, qintptr* result) {
    const process::SessionMessage session = process::sessionMessage(message);
    if (session == process::SessionMessage::None) {
        return QMainWindow::nativeEvent(type, message, result);
    }
    if (session == process::SessionMessage::Asks || session == process::SessionMessage::Insists) {
        const bool saved = sessionEnding();
        // Windows then shows this, and lets the user go back or shut down anyway.
        if (!saved && session == process::SessionMessage::Asks) {
            process::setShutdownReason(winId(), reinterpret_cast<const wchar_t*>(tr("There are unsaved changes.").utf16()));
        }
        *result = saved || session == process::SessionMessage::Insists ? 1 : 0;
        spdlog::info("Windows asks to end the session; unsaved work: {}", !saved);
    } else if (session == process::SessionMessage::GoesOn) {
        process::setShutdownReason(winId(), nullptr);
    }
    spdlog::default_logger()->flush();
    return true;
}

void MainWindow::stopAutosave() {
    if (m_autosaveTimer) {
        m_autosaveTimer->stop();
    }
    m_autosave.reset(); // removes this session's folder
}

void MainWindow::applyAutosaveInterval() {
    if (!m_autosaveTimer) {
        return;
    }
    const int minutes = std::clamp(Settings::global().get<int>("files.autosaveMinutes", 5), 0, 120);
    if (minutes == 0) {
        m_autosaveTimer->stop();
    } else {
        m_autosaveTimer->start(minutes * 60 * 1000);
    }
}

void MainWindow::autosaveNow() {
    if (!m_autosave) {
        return;
    }
    std::vector<QUuid> open;
    for (DocumentView* view : views()) {
        const doc::DocumentBase* d = view->base();
        open.push_back(d->id());
        if (!hasUnsavedWork(view)) {
            m_autosave->remove(d->id());
            continue;
        }
        QString error;
        const SketchEditor* editor = view == m_activeView ? sketchEditor() : nullptr;
        bool written;
        if (const auto* part = view->document(); part && editor && editor->hasChanges()) {
            // The uncommitted sketch belongs to the editor until the command finishes.
            const auto save = [part, editor](const QString& path, QString* why) {
                doc::PartModel with = part->model();
                editor->putInto(with);
                return doc::savePart(with, path, why, {}, part->plainText(), false);
            };
            const auto content = (part->revision() << 32) + editor->edits() + 1;
            written = m_autosave->write(part->id(), QLatin1String(doc::kPartExtension), save, part->title(),
                                        part->filePath(), content, &error);
        } else if (view->board() && editor && editor->hasChanges()) {
            written = autosaveForm(view, *editor, &error);
        } else {
            written = python::documentTypes().autosave(*m_autosave, *d, &error);
        }
        if (!written) {
            spdlog::warn("autosave of {} failed: {}", d->title().toStdString(), error.toStdString());
            showStatus(tr("%1 could not be autosaved. Save it now. (%2)").arg(d->title(), error.simplified()), 15000);
        }
    }
    for (const QUuid& id : m_autosave->written()) {
        if (std::find(open.begin(), open.end(), id) == open.end()) {
            m_autosave->remove(id);
        }
    }
}

void MainWindow::recoverDocuments(bool ask) {
    const std::vector<doc::RecoverableDocument> found = m_autosave->findRecoverable();
    if (found.empty()) {
        return;
    }
    spdlog::info("autosave: {} document(s) to recover", found.size());
    if (ask) {
        QStringList lines;
        for (const doc::RecoverableDocument& r : found) {
            const QString when = QLocale().toString(r.saved.toLocalTime(), QLocale::ShortFormat);
            lines << (r.originalPath.isEmpty()
                          ? tr("• %1, autosaved %2 (never saved)").arg(r.title, when)
                          : tr("• %1, autosaved %2\n   %3").arg(r.title, when, QDir::toNativeSeparators(r.originalPath)));
        }
        QMessageBox box(QMessageBox::Question, tr("Recover Unsaved Work"),
                        tr("BrokenLiquid did not close properly last time. Unsaved changes were kept for:"),
                        QMessageBox::NoButton, this);
        box.setInformativeText(lines.join(QLatin1Char('\n')));
        QPushButton* recover = box.addButton(tr("Recover"), QMessageBox::AcceptRole);
        QPushButton* discard = box.addButton(tr("Discard"), QMessageBox::DestructiveRole);
        box.addButton(tr("Ask Later"), QMessageBox::RejectRole);
        box.setDefaultButton(recover);
        box.exec();
        // The app may have quit meanwhile (Windows sign-out, the smoke test): the session is gone then.
        if (!m_autosave) {
            return;
        }
        const bool sure =
            box.clickedButton() == discard &&
            QMessageBox::question(this, tr("Discard"), tr("Delete the autosaved changes? This cannot be undone.")) ==
                QMessageBox::Yes;
        if (!m_autosave) {
            return;
        }
        if (sure) {
            for (const doc::RecoverableDocument& r : found) {
                m_autosave->discard(r);
            }
            showStatus(tr("Autosaved changes deleted."));
            return;
        }
        if (box.clickedButton() != recover) {
            m_autosave->releaseRecoverable(); // asked again at the next start
            return;
        }
    }

    std::vector<std::pair<QUuid, doc::RecoverableDocument>> recovered;
    for (const doc::RecoverableDocument& r : found) {
        QString error;
        auto document = python::documentTypes().recover(r, *m_partCache, &error);
        if (document && !m_documentUi.contains(document->type().key)) {
            error = doc::DocumentTypes::unknownFile(r.file);
            document.reset();
        }
        if (!document) {
            QMessageBox::warning(this, tr("Recover"), tr("%1 could not be recovered.\n\n%2").arg(r.title, error));
            if (!m_autosave) {
                return;
            }
            continue;
        }
        closePristine();
        const QUuid id = document->id();
        addDocument(std::move(document));
        recovered.emplace_back(id, r);
    }
    // Straight into this session, so a second crash loses nothing; the old copies go after that.
    autosaveNow();
    const std::vector<QUuid> safe = m_autosave->written();
    for (const auto& [id, r] : recovered) {
        if (std::find(safe.begin(), safe.end(), id) != safe.end()) {
            m_autosave->discard(r);
        }
    }
    m_autosave->releaseRecoverable();
    if (!recovered.empty()) {
        showStatus(recovered.size() == 1 ? tr("Recovered %1. Save it to keep the changes.").arg(m_activeView->base()->title())
                                  : tr("Recovered %n documents. Save them to keep the changes.", nullptr, static_cast<int>(recovered.size())),
                   8000);
    }
}

void MainWindow::toggleSection() {
    if (!m_activeView) {
        return;
    }
    if (m_command && m_command->id() == QLatin1String("view.section")) {
        finishCommand(false);
    } else if (activeView()->section()) {
        finishCommand(m_command && m_command->keepOnInterrupt());
        activeView()->setSection(std::nullopt);
        showStatus(tr("Section view off."));
    } else {
        startCommand(std::make_unique<SectionCommand>(*this));
    }
    updateDocumentState();
    // While the command runs the button stays down, so it reads as "section view in progress".
    if (m_command && m_command->id() == QLatin1String("view.section")) {
        m_registry->action(QStringLiteral("view.section"))->setChecked(true);
    }
}

// --- Edits -----------------------------------------------------------------------------------------

void MainWindow::renameBody(const QUuid& id, const QString& name) {
    if (doc::Document* d = activeDocument()) {
        d->transact(tr("Rename Body"), [&](doc::PartModel& m) {
            doc::Body* b = m.body(id);
            if (!b) {
                return false;
            }
            b->name = name;
            return true;
        });
    }
}

void MainWindow::setBodiesVisible(const QList<QUuid>& ids, bool visible) {
    if (doc::Document* d = activeDocument()) {
        d->transact(visible ? tr("Show Body") : tr("Hide Body"), [&](doc::PartModel& m) {
            for (const QUuid& id : ids) {
                if (doc::Body* b = m.body(id)) {
                    b->visible = visible;
                }
            }
            return true;
        });
    }
}

void MainWindow::showProperties() {
    if (!m_resources) {
        return;
    }
    const std::vector<doc::CustomProperty>* properties = nullptr;
    if (const doc::Document* d = activeDocument()) {
        properties = &d->model().properties;
    } else if (const assembly::AssemblyDocument* a = activeAssembly()) {
        properties = &a->model().properties;
    } else if (const drawing::DrawingDocument* s = activeDrawing()) {
        properties = &s->model().properties;
    }
    if (!properties) {
        m_resources->showProperties(std::nullopt);
        return;
    }
    QList<QPair<QString, QString>> rows;
    for (const doc::CustomProperty& p : *properties) {
        rows.append({p.name, p.value});
    }
    m_resources->showProperties(rows);
}

void MainWindow::applyAppearance(const std::optional<QColor>& color) {
    doc::Document* d = activeDocument();
    DocumentView* view = activeView();
    if (!d || !view) {
        refuse(tr("Open a part to give it an appearance."));
        return;
    }
    if (m_command) {
        refuse(tr("Finish or cancel %1 first.").arg(m_command->title()));
        return;
    }
    // Faces picked in the graphics area; else bodies picked there or in the tree; else the part.
    std::vector<std::pair<QUuid, kernel::FaceRef>> faces;
    QList<QUuid> bodies = m_tree->selectedBodies();
    for (const render::OcctViewer::Pick& pick : view->viewer()->selection()) {
        const QUuid id = view->bodyOf(pick.object);
        const doc::Body* b = d->model().body(id);
        if (!b) {
            continue;
        }
        if (!pick.shape.IsNull() && pick.shape.ShapeType() == TopAbs_FACE) {
            faces.emplace_back(id, kernel::referenceTo(b->named, TopoDS::Face(pick.shape)));
        } else if (!bodies.contains(id)) {
            bodies << id;
        }
    }
    QString done;
    d->transact(color ? tr("Change Appearance") : tr("Remove Appearance"), [&](doc::PartModel& m) {
        if (!faces.empty()) {
            for (const auto& [id, ref] : faces) {
                if (doc::Body* b = m.body(id)) {
                    std::erase_if(b->faceColors, [&ref](const auto& fc) { return fc.first.name == ref.name; });
                    if (color) {
                        b->faceColors.emplace_back(ref, *color);
                    }
                }
            }
            done = color ? tr("%n face(s) coloured.", nullptr, static_cast<int>(faces.size()))
                         : tr("The colour is off %n face(s).", nullptr, static_cast<int>(faces.size()));
        } else if (!bodies.isEmpty()) {
            for (const QUuid& id : bodies) {
                if (doc::Body* b = m.body(id)) {
                    b->color = color;
                    if (!color) {
                        b->faceColors.clear(); // the body as the part shows it again
                    }
                }
            }
            done = color ? tr("%n body(ies) coloured.", nullptr, static_cast<int>(bodies.size()))
                         : tr("%n body(ies) back to the part's colour.", nullptr, static_cast<int>(bodies.size()));
        } else {
            m.color = color;
            done = color ? tr("The part's colour changed.") : tr("The part is back to the default colour.");
            if (const auto own = std::count_if(m.bodies.begin(), m.bodies.end(), [](const doc::Body& b) { return b.color.has_value(); })) {
                done += QLatin1Char(' ') + tr("%n body(ies) keep their own; select them to change it.", nullptr, static_cast<int>(own));
            }
        }
        return true;
    });
    showStatus(done);
}

void MainWindow::recolorBodies(const QList<QUuid>& ids) {
    doc::Document* d = activeDocument();
    if (!d || ids.isEmpty()) {
        return;
    }
    const doc::Body* first = d->model().body(ids.front());
    const QColor initial = first && first->color ? *first->color : QColor(0xB8, 0xC2, 0xCC);
    const QColor color = QColorDialog::getColor(initial, this, tr("Body Appearance"));
    if (!color.isValid()) {
        return;
    }
    d->transact(tr("Change Appearance"), [&](doc::PartModel& m) {
        for (const QUuid& id : ids) {
            if (doc::Body* b = m.body(id)) {
                b->color = color;
            }
        }
        return true;
    });
}

void MainWindow::deleteBodies(const QList<QUuid>& ids) {
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    // An imported body goes with its import feature; bodies built by features change through them.
    int byFeatures = 0;
    const bool done = d->transact(ids.size() == 1 ? tr("Delete Body") : tr("Delete Bodies"), [&](doc::PartModel& m) {
        bool any = false;
        for (const QUuid& id : ids) {
            const doc::Body* b = m.body(id);
            const doc::Feature* f = b ? m.feature(b->feature) : nullptr;
            if (!f) {
                continue;
            }
            if (f->type == doc::FeatureType::Import && f->import.shape.IsSame(b->shape)) {
                const QUuid feature = f->id;
                std::erase_if(m.features, [&feature](const doc::Feature& x) { return x.id == feature; });
                any = true;
            } else {
                ++byFeatures;
            }
        }
        return any;
    });
    if (done) {
        showStatus(tr("Deleted. Ctrl+Z brings it back."));
    } else if (byFeatures > 0) {
        showStatus(tr("This body is built by features: delete or suppress them in the Feature Tree."), 6000);
    }
}

void MainWindow::setDocumentUnits(const Units& u) {
    if (doc::Document* d = activeDocument()) {
        d->transact(tr("Change Units"), [&](doc::PartModel& m) {
            m.units = u;
            return true;
        });
    } else if (assembly::AssemblyDocument* a = activeAssembly()) {
        a->transact(tr("Change Units"), [&](assembly::AssemblyModel& m) {
            m.units = u;
            return true;
        });
    } else if (drawing::DrawingDocument* s = activeDrawing()) {
        s->transact(tr("Change Units"), [&](drawing::DrawingModel& m) {
            m.units = u;
            return true;
        });
    } else if (board::BoardDocument* b = activeBoard()) {
        b->transact(tr("Change Units"), [&](board::Design& design) {
            design.units = u;
            return true;
        });
    } else {
        setElectricalUnits(u);
    }
}

// --- Selection / status bar ----------------------------------------------------------------------------

void MainWindow::onViewerSelection() {
    if (m_command) {
        m_command->selectionChanged();
    } else if (m_activeView && m_activeView->assembly()) {
        m_assemblyTree->setSelectedComponents(m_activeView->selectedBodies());
        followMounted();
    } else if (m_activeView && m_activeView->sheets()) {
        m_drawingTree->setSelectedItems(m_activeView->sheets()->selection());
    } else if (m_activeView && m_activeView->board()) {
        boardSelectionChanged();
    } else if (m_activeView) {
        m_tree->setSelectedBodies(m_activeView->selectedBodies());
        followMounted();
    }
    if (!m_command) {
        m_contextTimer->start();
    }
    updateSelectionStatus();
}

void MainWindow::updateSelectionStatus() {
    // Quick measure in the status bar (PLAN.md 6.9): length / area / distance of the selection.
    QString text;
    if (m_activeView && m_activeView->canvas()) {
        if (const qsizetype n = m_activeView->canvas()->selection().size(); n > 1) {
            text = tr("%n selected", nullptr, static_cast<int>(n));
        }
    } else if (m_activeView && m_activeView->viewer() && !m_command) {
        const Units u = units();
        std::vector<TopoDS_Shape> shapes;
        for (const auto& pick : m_activeView->viewer()->selection()) {
            if (!pick.shape.IsNull()) {
                shapes.push_back(pick.shape);
            }
        }
        if (shapes.size() == 1) {
            const kernel::EntityInfo info = kernel::describe(shapes.front());
            switch (info.kind) {
            case kernel::EntityKind::Edge:
                text = info.radius ? tr("Radius: %1   Length: %2").arg(q(units::formatLength(*info.radius, u)),
                                                                       q(units::formatLength(info.length, u)))
                                   : tr("Length: %1").arg(q(units::formatLength(info.length, u)));
                break;
            case kernel::EntityKind::Face:
                text = info.radius ? tr("Radius: %1   Area: %2").arg(q(units::formatLength(*info.radius, u)),
                                                                     q(units::formatArea(info.area, u)))
                                   : tr("Area: %1").arg(q(units::formatArea(info.area, u)));
                break;
            case kernel::EntityKind::Vertex:
                if (info.point) {
                    text = tr("X: %1  Y: %2  Z: %3")
                               .arg(q(units::formatLength(info.point->X(), u)), q(units::formatLength(info.point->Y(), u)),
                                    q(units::formatLength(info.point->Z(), u)));
                }
                break;
            case kernel::EntityKind::Solid:
                text = tr("Volume: %1").arg(q(units::formatVolume(info.volume, u)));
                break;
            case kernel::EntityKind::Other: break;
            }
        } else if (shapes.size() == 2) {
            const kernel::PairMeasure m = kernel::measurePair(shapes[0], shapes[1]);
            if (m.valid) {
                text = tr("Distance: %1").arg(q(units::formatLength(m.distance, u)));
                if (m.angle && !m.parallel) {
                    text += tr("   Angle: %1").arg(q(units::formatAngle(*m.angle, u)));
                }
            }
        } else if (shapes.size() > 2) {
            text = tr("%n selected", nullptr, static_cast<int>(shapes.size()));
        }
    }
    m_statusSelection->setText(text);
}

void MainWindow::updateUnitsStatus() {
    const Units u = units();
    m_statusUnits->setText(QString::fromLatin1(units::systemName(u.system)));
    m_statusUnits->setToolTip(tr("Document units: %1. Click to change.").arg(QString::fromLatin1(units::systemDescription(u.system))));
    m_statusUnits->setEnabled(m_activeView != nullptr);
    for (QAction* a : m_statusUnits->menu()->actions()) {
        if (a->data().isValid()) {
            a->setCheckable(true);
            a->setChecked(a->data().toInt() == static_cast<int>(u.system));
        }
    }
}

void MainWindow::showAssistantPanel() {
    if (!m_assistantPanel) {
        m_assistantPanel = new AssistantPanel(*this, [this] { showOptions(false, true); });
        addDockWidget(Qt::RightDockWidgetArea, m_assistantPanel);
        if (auto* resources = findChild<QDockWidget*>(QStringLiteral("ResourceDock"))) { // below it, as for a tutorial
            splitDockWidget(m_assistantPanel, resources, Qt::Vertical);
            resizeDocks({m_assistantPanel, resources}, {460, std::max(120, height() - 660)}, Qt::Vertical);
        }
        resizeDocks({m_assistantPanel}, {360}, Qt::Horizontal);
    }
    m_assistantPanel->show();
    m_assistantPanel->raise();
    m_assistantPanel->refresh();
}

void MainWindow::showOptions(bool documentPage, bool assistantPage) {
    const doc::DocumentBase* d = m_activeView ? m_activeView->base() : nullptr;
    const Units current = units();
    OptionsDialog dialog(*m_registry, d ? &current : nullptr, d ? d->title() : QString(), this);
    if (assistantPage) dialog.showAssistant();
    if (documentPage) {
        dialog.showDocumentSettings();
    }
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    if (m_assistantPanel) m_assistantPanel->refresh();
    saveShortcuts();
    Settings::global().save();
    const QString theme = q(Settings::global().get<std::string>("ui.theme", "light"));
    setTheme(theme == QLatin1String("dark") ? ThemeKind::Dark : ThemeKind::Light);
    for (DocumentView* view : views()) {
        applyViewerSettings(view);
    }
    if (const auto changed = dialog.changedDocumentUnits()) {
        setDocumentUnits(*changed);
    }
    applyAutosaveInterval();
    m_home->settingsWereChanged();
    offerPreviews();
}

// --- Evaluate / help -------------------------------------------------------------------------------

QString MainWindow::massPropertiesHtml(const doc::Document& d, int* bodies) {
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    int count = 0;
    for (const doc::Body& body : d.model().bodies) {
        if (body.visible) {
            builder.Add(all, body.shape);
            ++count;
        }
    }
    if (bodies) {
        *bodies = count;
    }
    if (count == 0) {
        return {};
    }
    const doc::Material& material = d.model().material;
    const kernel::ShapeStats s = kernel::computeStats(all);
    const kernel::MassProperties mp = kernel::massProperties(all, material.isSet() ? material.density : 0.0);

    const Units& u = d.model().units;
    const double sx = s.bbox[3] - s.bbox[0], sy = s.bbox[4] - s.bbox[1], sz = s.bbox[5] - s.bbox[2];
    auto row = [](const QString& label, const QString& value, bool bold = true) {
        return QStringLiteral("<tr><td>%1</td><td align='right'>%2</td></tr>")
            .arg(label, bold ? QStringLiteral("<b>%1</b>").arg(value) : value);
    };
    auto point = [&u](const gp_Pnt& p) {
        return QStringLiteral("%1, %2, %3")
            .arg(q(units::formatLength(p.X(), u, false)), q(units::formatLength(p.Y(), u, false)),
                 q(units::formatLength(p.Z(), u)));
    };
    auto direction = [](const gp_Dir& v) {
        auto c = [](double x) { return std::abs(x) < 5e-4 ? 0.0 : x; }; // no "-0.000"
        return QStringLiteral("(%1, %2, %3)")
            .arg(c(v.X()), 0, 'f', 3)
            .arg(c(v.Y()), 0, 'f', 3)
            .arg(c(v.Z()), 0, 'f', 3);
    };
    QString html = QStringLiteral("<table cellspacing='6'>");
    html += row(tr("Bodies"), QString::number(count), false);
    if (material.isSet()) {
        html += row(tr("Material"), tr("%1 (%2)").arg(material.name, q(units::formatDensity(material.density, u))), false);
        html += row(tr("Mass"), q(units::formatMass(mp.mass, u)));
    }
    html += row(tr("Volume"), q(units::formatVolume(s.volume, u)));
    html += row(tr("Surface area"), q(units::formatArea(s.area, u)));
    html += row(tr("Bounding box"), QStringLiteral("%1 × %2 × %3")
                                        .arg(q(units::formatLength(sx, u, false)), q(units::formatLength(sy, u, false)),
                                             q(units::formatLength(sz, u))));
    if (mp.hasVolume) {
        html += row(tr("Centre of mass"), point(mp.centre));
        for (const doc::BuiltCsys& c : d.model().csystems) {
            const doc::Feature* f = d.model().feature(c.id);
            gp_Trsf into;
            into.SetTransformation(c.axes); // model coordinates -> the coordinate system's
            html += row(tr("&nbsp;&nbsp;in %1").arg((f ? f->name : tr("Coordinate System")).toHtmlEscaped()),
                        point(mp.centre.Transformed(into)), false);
        }
    }
    html += row(tr("Solids / faces / edges"), QStringLiteral("%1 / %2 / %3").arg(s.solids).arg(s.faces).arg(s.edges),
                false);
    html += row(tr("Geometry check"), s.valid ? tr("<span style='color:#1b8a3a'>No errors</span>")
                                              : tr("<span style='color:#c0392b'>Problems found</span>"),
                false);
    html += QStringLiteral("</table>");
    if (mp.hasVolume && material.isSet()) {
        // The inertia tensor about the centre of mass along the global axes, then the principal
        // moments and their axes.
        static const char* const kAxes[] = {"x", "y", "z"};
        auto value = [&u](double v) {
            // Round-off noise in the products of inertia would show as -0.00.
            const std::string text = units::formatInertia(v, u, false);
            return q(text.find_first_not_of("-0.") == std::string::npos ? text.substr(text[0] == '-' ? 1 : 0) : text);
        };
        html += tr("<p><b>Moments of inertia</b> about the centre of mass (%1)</p>")
                    .arg(q(units::inertiaSymbol(u.system)));
        html += QStringLiteral("<table cellspacing='10'><tr><td></td>");
        for (const char* axis : kAxes) {
            html += QStringLiteral("<td align='right'><i>%1</i></td>").arg(QLatin1String(axis));
        }
        html += QStringLiteral("</tr>");
        for (int r = 0; r < 3; ++r) {
            html += QStringLiteral("<tr><td><i>%1</i></td>").arg(QLatin1String(kAxes[r]));
            for (int c = 0; c < 3; ++c) {
                html += QStringLiteral("<td align='right'>%1</td>").arg(value(mp.inertia[r][c]));
            }
            html += QStringLiteral("</tr>");
        }
        html += QStringLiteral("</table><p><b>Principal moments</b> and their axes</p><table cellspacing='6'>");
        for (int a = 0; a < 3; ++a) {
            html += QStringLiteral("<tr><td>I<sub>%1</sub></td><td align='right'>%2</td><td>%3</td></tr>")
                        .arg(a + 1)
                        .arg(value(mp.principal[a]), direction(mp.axes[a]));
        }
        html += QStringLiteral("</table>");
    } else if (!material.isSet()) {
        html += tr("<p style='color:gray'>Pick a material (Tools &gt; Edit Material, or double-click Material "
                   "in the Feature Tree) for the mass and moments of inertia.</p>");
    }
    return html;
}

void MainWindow::showMassProperties() {
    if (activeAssembly()) {
        showAssemblyMass();
        return;
    }
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    int count = 0;
    QApplication::setOverrideCursor(Qt::BusyCursor);
    const QString text = massPropertiesHtml(*d, &count);
    QApplication::restoreOverrideCursor();
    if (count == 0) {
        QMessageBox::information(this, tr("Mass Properties"), tr("There are no visible bodies to evaluate."));
        return;
    }
    QMessageBox box(this);
    box.setWindowTitle(tr("Mass Properties — %1").arg(d->title()));
    box.setTextFormat(Qt::RichText);
    box.setText(text);
    box.setTextInteractionFlags(Qt::TextSelectableByMouse);
    box.exec();
}

QString MainWindow::checkGeometryHtml(const doc::Document& d, int* bodies) {
    int count = 0;
    int troubled = 0;
    QString rows;
    for (const doc::Body& body : d.model().bodies) {
        if (!body.visible || body.shape.IsNull()) {
            continue;
        }
        ++count;
        const kernel::GeometryCheck c = kernel::checkGeometry(body.shape);
        QStringList notes;
        for (const std::string& fault : c.faults) {
            notes << q(fault).toHtmlEscaped();
        }
        if (c.solids == 0) {
            notes << tr("No solid: a surface or sheet body has no volume or mass.");
        }
        if (c.openEdges > 0) {
            notes << tr("%n edge(s) with a face on one side only: the body has a gap.", nullptr, c.openEdges);
        }
        if (c.smallEdges > 0) {
            notes << tr("%n edge(s) shorter than 0.001 mm: fillets and shells there may fail.", nullptr, c.smallEdges);
        }
        if (c.maxTolerance > 0.01) {
            notes << tr("Loose tolerance (up to %1): faces may not meet cleanly.")
                         .arg(q(units::formatLength(c.maxTolerance, d.model().units)));
        }
        const bool good = c.ok() && c.solids > 0;
        troubled += good ? 0 : 1;
        rows += QStringLiteral("<tr><td valign='top'><b>%1</b></td><td valign='top'>%2</td><td>%3</td></tr>")
                    .arg(body.name.toHtmlEscaped(),
                         good ? tr("<span style='color:#1b8a3a'>No errors</span>")
                              : c.valid ? tr("<span style='color:#b07408'>Valid, with warnings</span>")
                                        : tr("<span style='color:#c0392b'>Errors</span>"),
                         notes.join(QStringLiteral("<br>")));
    }
    if (bodies) {
        *bodies = count;
    }
    const QString summary = troubled == 0
                                ? tr("Checked %n body(s): no errors, gaps or tiny edges.", nullptr, count)
                                : tr("%1 of %2 need a look.").arg(troubled).arg(tr("%n body(s)", nullptr, count));
    return QStringLiteral("<p>%1</p><table cellspacing='8'>%2</table>").arg(summary, rows);
}

void MainWindow::checkGeometry() {
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    int count = 0;
    QApplication::setOverrideCursor(Qt::BusyCursor);
    const QString text = checkGeometryHtml(*d, &count);
    QApplication::restoreOverrideCursor();
    if (count == 0) {
        QMessageBox::information(this, tr("Check Geometry"), tr("There are no visible bodies to check."));
        return;
    }
    QMessageBox box(this);
    box.setWindowTitle(tr("Check Geometry — %1").arg(d->title()));
    box.setStyleSheet(QStringLiteral("QLabel { min-width: 380px; }"));
    box.setTextFormat(Qt::RichText);
    box.setText(text);
    box.setTextInteractionFlags(Qt::TextSelectableByMouse);
    box.exec();
}

void MainWindow::editMaterial() {
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    MaterialDialog dialog(d->model().material, d->model().units, this);
    if (dialog.exec() == QDialog::Accepted) {
        setMaterial(dialog.material());
    }
}

void MainWindow::showRebuildIssues() {
    if (activeAssembly()) {
        showAssemblyIssues();
        return;
    }
    if (activeDrawing()) {
        showDrawingIssues();
        return;
    }
    if (activeBoard()) {
        m_boardTree->showProblems();
        return;
    }
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    RebuildIssuesDialog dialog(d->model(), this);
    if (dialog.exec() != QDialog::Accepted || !dialog.chosen()) {
        return;
    }
    const RebuildIssue issue = *dialog.chosen();
    if (issue.kind == RebuildIssue::Kind::Equation) {
        editEquations();
        return;
    }
    if (m_command) {
        finishCommand(m_command->keepOnInterrupt());
    }
    if (m_command) {
        return; // still busy: the user said no to leaving it
    }
    if (issue.bend) {
        auto* viewer = m_activeView->viewer();
        if (viewer && viewer->isGlReady()) {
            Bnd_Box box;
            box.Add(*issue.bend);
            box.Enlarge(std::max(5., issue.radius * 2));
            viewer->view()->FitAll(box, .1, true);
        }
        return;
    }
    editFeature(issue.feature);
}

void MainWindow::editEquations() {
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    if (m_command) {
        finishCommand(m_command->keepOnInterrupt()); // an open sketch is kept first
    }
    EquationsDialog dialog(d->model(), this);
    if (dialog.exec() != QDialog::Accepted) {
        return;
    }
    const std::vector<doc::Equation> equations = dialog.equations();
    d->transact(tr("Equations"), [&](doc::PartModel& m) {
        m.equations = equations;
        return true;
    });
    int errors = 0;
    for (const doc::Equation& eq : d->model().equations) {
        errors += eq.error.isEmpty() ? 0 : 1;
    }
    if (errors > 0) {
        showStatus(tr("%n equation(s) cannot be worked out (red in the Feature Tree).", nullptr, errors));
    }
}

void MainWindow::setMaterial(const doc::Material& material) {
    if (doc::Document* d = activeDocument()) {
        d->transact(material.isSet() ? tr("Material") : tr("Remove Material"), [&](doc::PartModel& m) {
            m.material = material;
            return true;
        });
    }
}

void MainWindow::showGlInfo() {
    QMessageBox box(this);
    box.setWindowTitle(tr("Graphics Information"));
    render::OcctViewer* viewer = m_activeView ? m_activeView->viewer() : nullptr;
    box.setText(viewer && viewer->isGlReady() ? viewer->glInfo() : tr("Open a document to start the 3D view."));
    box.exec();
}

void MainWindow::showAbout() {
    QMessageBox::about(
        this, tr("About BrokenLiquid"),
        tr("<h3>BrokenLiquid %1</h3>"
           "<p>Free, local, parametric 3D CAD under the MIT licence.<br>Build %2%3</p>"
           "<p>Built with Qt %4 (LGPL-3.0), Open CASCADE Technology (LGPL-2.1 with exception), Python, pybind11, "
           "nlohmann/json and spdlog. Their licences are in the <i>licenses</i> folder beside the program.</p>"
           "<p><a href='https://github.com/rdproberts/BrokenLiquid'>github.com/rdproberts/BrokenLiquid</a></p>")
            .arg(QString::fromLatin1(kVersion), QString::fromLatin1(kBuildId), kVersion[0] == '0' ? tr(" · beta") : QString(),
                 QString::fromLatin1(qVersion())));
}

// --- Window events / persistence ---------------------------------------------------------------------

void MainWindow::dragEnterEvent(QDragEnterEvent* event) {
    if (event->mimeData()->hasUrls()) {
        for (const QUrl& url : event->mimeData()->urls()) {
            if (isOpenable(url.toLocalFile())) {
                event->acceptProposedAction();
                return;
            }
        }
    }
}

void MainWindow::dropEvent(QDropEvent* event) {
    QStringList files;
    for (const QUrl& url : event->mimeData()->urls()) {
        if (isOpenable(url.toLocalFile())) {
            files << url.toLocalFile();
        }
    }
    event->acceptProposedAction();
    // Not from within the drop: the program the files come from waits for its end.
    QTimer::singleShot(0, this, [this, files] { openFiles(files); });
}

void MainWindow::restoreLayout() {
    const auto geometry = Settings::global().get<std::string>("ui.mainWindow.geometry", "");
    const auto state = Settings::global().get<std::string>("ui.mainWindow.state", "");
    if (!geometry.empty()) {
        restoreGeometry(QByteArray::fromBase64(QByteArray::fromStdString(geometry)));
    }
    if (!state.empty()) {
        restoreState(QByteArray::fromBase64(QByteArray::fromStdString(state)));
    }
}

void MainWindow::saveLayout() {
    if (m_testing) {
        return; // a demo opens panels the user has not asked for
    }
    Settings::global().set("ui.mainWindow.geometry", saveGeometry().toBase64().toStdString());
    Settings::global().set("ui.mainWindow.state", saveState().toBase64().toStdString());
}

void MainWindow::closeEvent(QCloseEvent* event) {
    for (DocumentView* view : views()) {
        if (!confirmClose(view)) {
            event->ignore();
            return;
        }
    }
    if (!mayCloseSymbolEditors()) {
        event->ignore();
        return;
    }
    finishCommand(false, true);
    stopAutosave(); // a normal exit: nothing to recover
    saveLayout();
    Settings::global().save();
    event->accept();
    startInstaller();
}

// --- Smoke test ------------------------------------------------------------------------------------

void MainWindow::runDemo(const QString& demo) {
    if (demo.startsWith(QLatin1String("mating-pair"))) {
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/mating_pair.py").absoluteFilePath());
        if (demo.endsWith(QLatin1String("-drag")) && activeAssembly()) {
            runPlugDemo(*m_activeView);
        }
        return;
    }
    if (demo == QLatin1String("harness-from-table")) {
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/harness_from_table.py").absoluteFilePath());
        return;
    }
    if (demo == QLatin1String("wiring-diagram")) {
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/wiring_diagram.py").absoluteFilePath());
        return;
    }
    if (demo.startsWith(QLatin1String("wiring-reports"))) {
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/wiring_reports.py").absoluteFilePath());
        if (auto* sheets = findChild<QAbstractButton*>("reportSheets"); sheets && demo.endsWith(QLatin1String("-sheets"))) {
            sheets->click();
        }
        return;
    }
    if (demo.startsWith(QLatin1String("wiring-checks"))) {
        runWiringCheckDemo(demo);
        return;
    }
    if (demo == QLatin1String("connection-table") || demo == QLatin1String("wiring-import")) {
        runConnectionTableDemo(demo == QLatin1String("wiring-import"));
        return;
    }
    if (demo.startsWith(QLatin1String("board-canvas"))) {
        runBoardCanvasDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("crash-"))) { // crash-access, crash-throw, crash-abort, crash-stack, crash-virtual
        crash::crashOnPurpose(demo.sliced(6).toLatin1().constData());
    }
    if (demo.startsWith(QLatin1String("learn"))) {
        runLearnDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("help"))) {
        runHelpDemo(demo);
        return;
    }
    if (demo == QLatin1String("wire-cuts")) {
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/wire_cuts.py").absoluteFilePath());
        return;
    }
    if (demo == QLatin1String("route-cable") || demo == QLatin1String("route-bare")) {
        runRouteCableDemo(demo == QLatin1String("route-bare"));
        return;
    }
    if (demo == "controller-lesson") {
        controllerExample();
        return;
    }
    if (demo == "controller-board_pcb" || demo == "controller-emn" || demo == "controller-step") {
        controllerExample(demo.section('-', 1));
        return;
    }
    if (demo.startsWith(QLatin1String("outline-and-housing"))) {
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/outline_and_housing.py").absoluteFilePath());
        if (demo != QLatin1String("outline-and-housing")) {
            outlineInPlaceExample(demo.section(QLatin1Char('-'), 3));
        }
        return;
    }
    if (demo == QLatin1String("board-openings")) {
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/board_openings.py").absoluteFilePath());
        return;
    }
    if (demo == QLatin1String("board-keep-outs")) {
        runBoardAreasDemo();
        return;
    }
    if (demo.startsWith(QLatin1String("moving-cable"))) { // -bend: at its tightest bend, otherwise where it is too short
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/moving_cable.py").absoluteFilePath());
        for (const char* name : {"CheckCables", demo.endsWith(QLatin1String("-bend")) ? "TightestBend" : "LeastSlack"}) {
            auto* button = findChild<QPushButton*>(QLatin1String(name));
            if (!button) continue;
            button->click();
            QApplication::processEvents(); // its panel has become longer
            for (QWidget* w = button; w; w = w->parentWidget()) {
                if (auto* area = qobject_cast<QScrollArea*>(w)) area->ensureWidgetVisible(button, 0, 80);
            }
        }
        return;
    }
    if (demo == QLatin1String("auto-route")) {
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/auto_route.py").absoluteFilePath());
        return;
    }
    if (demo.startsWith(QLatin1String("harness-arrange"))) {
        runHarnessDemo(demo);
        return;
    }
    if (demo == QLatin1String("harness-view")) {
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/harness_view.py").absoluteFilePath());
        return;
    }
    if (demo == QLatin1String("harness-branches")) {
        runScriptDemo(QStringLiteral("python-file:") + QFileInfo("tests/electrical/harness_branches.py").absoluteFilePath());
        return;
    }
    if (demo == QLatin1String("insert-board")) {
        runInsertBoardDemo();
        return;
    }
    if (demo.startsWith(QLatin1String("symbol-"))) {
        openSymbolEditor(demo);
        return;
    }
    if (demo == QLatin1String("gerber-viewer")) {
        openGerberFiles({"tests/electrical/data/plots"}, true);
        return;
    }
    if (demo == QLatin1String("board")) {
        runBoardDemo();
        return;
    }
    if (demo.startsWith(QLatin1String("parts-list")) || demo.startsWith(QLatin1String("number-parts"))) {
        runPartsDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("schematic-"))) {
        runSchematicDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("hand-routing"))) {
        runRouteDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("board-marks"))) {
        runMarkDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("layout-view")) || demo.startsWith(QLatin1String("layout-files"))) {
        runLayoutDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("library-review"))) {
        showLibraryReview(this, newBoard(), demo);
        return;
    }
    if (demo.startsWith(QLatin1String("layout-update"))) {
        runUpdateDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("board-outline"))) {
        runOutlineDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("copper-areas"))) {
        runCopperDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("board-connectors"))) {
        runConnectorsDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("board-3d"))) {
        runSolidDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("cross-selection"))) {
        runChosenDemo(demo);
        return;
    }
    if (demo == QLatin1String("footprint-from-part-pick")) {
        pickExample(this);
        return;
    }
    if (demo == QLatin1String("footprint-from-part")) {
        showFootprintEditor(this, newBoard(), false, true);
        return;
    }
    if (demo == QLatin1String("footprint-editor")) {
        showFootprintEditor(this, newBoard(), true);
        return;
    }
    if (demo == QLatin1String("import-components")) {
        importParts(this, {}, true);
        return;
    }
    if (demo.startsWith(QLatin1String("component-picker"))) {
        runPartPickerDemo(demo.sliced(qMin(demo.size(), qsizetype(17))).replace(u'-', u' '));
        return;
    }
    if (demo == QLatin1String("package-bodies")) {
        runPackageDemo();
        return;
    }
    if (demo.startsWith(QLatin1String("connection-points")) || demo.startsWith(QLatin1String("find-pins"))) {
        runConnectionDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("home-ai"))) { // no model yet; -model: with one; -send: and what it makes
        if (demo != QLatin1String("home-ai")) {
            auto* server = new assistant::DemoServer(this);
            server->box();
            Settings::global().set("assistant.base", server->address().toString().toStdString());
            Settings::global().set("assistant.model", std::string("test"));
        }
        m_home->askAi(demo == QLatin1String("home-ai") ? QString() : QStringLiteral("Make a 40 × 30 × 20 mm box and check its volume."));
        if (demo == QLatin1String("home-ai-send")) {
            QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
            QApplication::sendEvent(m_home->findChild<QWidget*>(QStringLiteral("HomePrompt")), &enter);
            QTimer::singleShot(2000, this, [this] {
                const doc::Document* d = activeDocument();
                spdlog::info("demo home-ai-send: {} features", d ? d->model().features.size() : 0);
            });
        }
        return;
    }
    if (demo.isEmpty() || !m_activeView) {
        return;
    }
    if (demo.startsWith(QLatin1String("part-command-bar"))) {
        setTheme(demo.contains(QLatin1String("light")) ? ThemeKind::Light : ThemeKind::Dark);
        m_commandBar->setCurrentTab(demo.contains(QLatin1String("sketch")) ? m_sketchTab : m_featuresTab);
        const int width = demo.contains(QLatin1String("narrow")) ? 960
                          : demo.contains(QLatin1String("wide")) ? 1920 : 1280;
        resize(width, 720);
        QTimer::singleShot(150, this, [this, demo] {
            const QString mode = demo.section(QLatin1Char('-'), -1);
            const QAction* target = m_registry->action(mode == QLatin1String("thread")
                                                           ? QStringLiteral("features.thread")
                                                           : QStringLiteral("features.box"));
            for (auto* button : m_commandBar->findChildren<QToolButton*>()) {
                if (!button->isVisible()) {
                    continue;
                }
                if (mode == QLatin1String("more") && button->popupMode() == QToolButton::InstantPopup) {
                    button->menu()->popup(button->mapToGlobal(QPoint(0, button->height())));
                    return;
                }
                if (button->defaultAction() != target) {
                    continue;
                }
                if (mode == QLatin1String("arrow")) {
                    const QPoint at(button->width() - 10, 20);
                    QMouseEvent press(QEvent::MouseButtonPress, at, button->mapToGlobal(at), Qt::LeftButton,
                                      Qt::LeftButton, Qt::NoModifier);
                    QApplication::sendEvent(button, &press);
                } else if (mode == QLatin1String("keys")) {
                    button->setFocus(Qt::TabFocusReason);
                    QKeyEvent down(QEvent::KeyPress, Qt::Key_Down, Qt::NoModifier);
                    QApplication::sendEvent(button, &down);
                } else if (mode == QLatin1String("thread") || mode == QLatin1String("box")) {
                    button->setAttribute(Qt::WA_UnderMouse);
                    button->update();
                }
                return;
            }
        });
        return;
    }
    if (demo == QLatin1String("sketch-plane") || demo == QLatin1String("part-refusal")) {
        // Sketch in a new part asks for a plane; Extrude has nothing to extrude and says so at its button.
        m_registry->trigger(demo == QLatin1String("part-refusal") ? QStringLiteral("features.extrude")
                                                                  : QStringLiteral("sketch.sketch"));
        spdlog::info("demo {}: {}", demo.toStdString(), m_callout && m_callout->isVisible() ? "refused" : "started");
        return;
    }
    if (demo.startsWith(QLatin1String("drawing"))) {
        runDrawingDemo(demo);
        return;
    }
    if (demo == QLatin1String("assistant-panel")) {
        showAssistantPanel();
        m_assistantPanel->demo();
        return;
    }
    if (demo == QLatin1String("assistant")) {
        runAssistantDemo();
        return;
    }
    if (demo.startsWith(QLatin1String("python"))) {
        runScriptDemo(demo);
        return;
    }
    if (demo.startsWith(QLatin1String("assembly-ui-"))) {
        runContextDemo(demo);
        return;
    }
    if (demo == QLatin1String("part-navigation")) {
        // Right drags and right clicks in the default scheme and with the right button turning.
        render::OcctViewer* viewer = m_activeView->viewer();
        disconnect(viewer, &render::OcctViewer::contextMenuRequested, this, &MainWindow::showViewMenu); // it would wait
        int menus = 0;
        const QMetaObject::Connection counting = connect(viewer, &render::OcctViewer::contextMenuRequested, this, [&menus] { ++menus; });
        const QPointF middle(viewer->width() / 2.0, viewer->height() / 2.0);
        const auto send = [viewer](QEvent::Type type, const QPointF& at, Qt::MouseButton button, Qt::MouseButtons held) {
            QMouseEvent event(type, at, viewer->mapToGlobal(at), button, held, Qt::NoModifier);
            QApplication::sendEvent(viewer, &event);
            viewer->timeFrames(1, 0.0);
        };
        const auto settle = [] {
            QElapsedTimer t;
            t.start();
            while (t.elapsed() < 100) {
                QCoreApplication::processEvents();
            }
        };
        const auto drag = [&](Qt::MouseButton button) {
            const gp_Dir before = viewer->view()->Camera()->Direction();
            send(QEvent::MouseButtonPress, middle, button, button);
            for (int i = 1; i <= 6; ++i) {
                send(QEvent::MouseMove, middle + QPointF(10.0 * i, 0), Qt::NoButton, button);
            }
            send(QEvent::MouseButtonRelease, middle + QPointF(60, 0), button, Qt::NoButton);
            settle();
            return before.Angle(viewer->view()->Camera()->Direction()) * 180.0 / std::numbers::pi;
        };
        const auto rightDrag = [&] { return drag(Qt::RightButton); };
        spdlog::info("demo part-navigation: a middle drag turns the view {:.1f} degrees", drag(Qt::MiddleButton));
        const auto rightClick = [&] {
            send(QEvent::MouseButtonPress, middle, Qt::RightButton, Qt::RightButton);
            send(QEvent::MouseButtonRelease, middle, Qt::RightButton, Qt::NoButton);
            settle();
        };
        const double usual = rightDrag();
        const int dragMenus = menus;
        rightClick();
        const int usualMenus = menus - dragMenus;
        viewer->setNavigation(render::NavigationScheme::RightTurns);
        const double turned = rightDrag();
        const int turnMenus = menus - usualMenus - dragMenus;
        rightClick();
        spdlog::info("demo part-navigation: a right drag turns the view {:.1f} degrees by default and {:.1f} with the right "
                     "button turning; menus: {} after the drags, {} and {} after the clicks",
                     usual, turned, dragMenus + turnMenus, usualMenus, menus - usualMenus - dragMenus - turnMenus);
        disconnect(counting);
        connect(viewer, &render::OcctViewer::contextMenuRequested, this, &MainWindow::showViewMenu);
        applyViewerSettings(m_activeView);
        return;
    }
    if (m_activeView->assembly()) {
        runAssemblyDemo(demo);
        return;
    }
    if (demo == QLatin1String("part-surface-tools")) {
        runSurfaceToolsDemo();
        return;
    }
    if (demo == QLatin1String("part-surfaces")) {
        runSurfaceDemo();
        return;
    }
    if (demo == QLatin1String("part-curve-fill")) {
        runCurveFillDemo();
        return;
    }
    if (demo == QLatin1String("part-thin")) {
        runThinDemo();
        return;
    }
    if (demo == QLatin1String("part-split-scale")) {
        runSplitScaleDemo();
        return;
    }
    if (demo == QLatin1String("part-face-edits")) {
        runFaceEditDemo();
        return;
    }
    if (demo == QLatin1String("part-rib-web-dome")) {
        runRibDomeDemo();
        return;
    }
    if (demo == QLatin1String("part-curves")) {
        runCurveDemo();
        return;
    }
    if (demo == QLatin1String("part-thread")) {
        runThreadDemo();
        return;
    }
    if (demo == QLatin1String("part-emboss")) {
        runEmbossDemo();
        return;
    }
    if (demo == QLatin1String("part-analysis")) {
        runAnalysisDemo();
        return;
    }
    if (demo == QLatin1String("part-flat-pattern")) {
        runSheetMetalDemo(true);
        return;
    }
    if (demo == QLatin1String("part-sheet-metal")) {
        runSheetMetalDemo();
        return;
    }
    if (demo == QLatin1String("part-plastic")) {
        runPlasticDemo();
        return;
    }
    if (demo == QLatin1String("part-weldments")) {
        runWeldDemo();
        return;
    }
    if (demo == QLatin1String("part-primitives")) {
        runPrimitiveDemo();
        return;
    }
    if (demo == QLatin1String("measure")) {
        // Two parallel planar faces of the first body, as far apart as possible.
        const doc::Body& body = m_activeView->document()->model().bodies.front();
        std::vector<std::pair<TopoDS_Shape, gp_Pln>> faces;
        for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
            if (const auto plane = kernel::planeOfFace(it.Current())) {
                faces.emplace_back(it.Current(), *plane);
            }
        }
        double best = -1.0;
        std::pair<int, int> pick{-1, -1};
        for (size_t i = 0; i < faces.size(); ++i) {
            for (size_t j = i + 1; j < faces.size(); ++j) {
                const gp_Dir& n = faces[i].second.Axis().Direction();
                if (std::abs(n.Dot(faces[j].second.Axis().Direction())) < 0.9999) {
                    continue;
                }
                const double gap = std::abs(gp_Vec(faces[i].second.Location(), faces[j].second.Location()).Dot(gp_Vec(n)));
                if (gap > best) {
                    best = gap;
                    pick = {static_cast<int>(i), static_cast<int>(j)};
                }
            }
        }
        startCommand(std::make_unique<MeasureCommand>(*this));
        if (pick.first >= 0) {
            const Handle(AIS_InteractiveObject) object = m_activeView->objectOf(body.id);
            const bool a = m_activeView->viewer()->select(object, faces[pick.first].first);
            const bool b = m_activeView->viewer()->select(object, faces[pick.second].first);
            spdlog::info("demo measure: picked faces {} / {}", a, b);
        }
    } else if (demo == QLatin1String("section-keys")) {
        // Enter in the offset box confirms what was typed and the section stays open; Esc puts back
        // what was typed over; the arrow on the plane drags the offset.
        startCommand(std::make_unique<SectionCommand>(*this));
        auto* field = m_panel->findChild<LengthField*>();
        auto press = [](int key) { // as typed: the focus widget, else the shortcut, gets it
            QWidget* to = QApplication::focusWidget();
            QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier), up(QEvent::KeyRelease, key, Qt::NoModifier);
            if (to) {
                QCoreApplication::sendEvent(to, &down);
                QCoreApplication::sendEvent(to, &up);
            }
        };
        if (!field) {
            spdlog::error("demo section-keys: no offset box");
            return;
        }
        activateWindow();
        field->setFocus(Qt::OtherFocusReason);
        QCoreApplication::processEvents();
        field->setText(QStringLiteral("12"));
        field->setModified(true);
        const bool typing = typingIn() == field;
        press(Qt::Key_Return);
        spdlog::info("demo section-keys: typing {}, after Enter open {} offset {:.2f}", typing, m_command != nullptr,
                     field->value());
        field->setText(QStringLiteral("99"));
        field->setModified(true);
        press(Qt::Key_Escape);
        spdlog::info("demo section-keys: after Esc open {} text {}", m_command != nullptr, field->text().toStdString());
        render::OcctViewer* viewer = m_activeView->viewer();
        auto* handle = dynamic_cast<LengthHandle*>(viewer->input());
        const auto arrow = handle ? handle->onScreen(0) : std::nullopt;
        if (!arrow) {
            spdlog::error("demo section-keys: no arrow");
            return;
        }
        const QPointF along = arrow->second - arrow->first;
        const QPointF from = arrow->first + along * 0.5;
        const QPointF to = from + along * (40.0 / std::max(1.0, std::hypot(along.x(), along.y())));
        auto mouse = [viewer](QEvent::Type type, const QPointF& at, Qt::MouseButton button, Qt::MouseButtons held) {
            QMouseEvent event(type, at, viewer->mapToGlobal(at), button, held, Qt::NoModifier);
            QCoreApplication::sendEvent(viewer, &event);
        };
        mouse(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
        mouse(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, (from + to) / 2.0, Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseMove, to, Qt::NoButton, Qt::LeftButton);
        mouse(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
        spdlog::info("demo section-keys: after drag offset {:.2f} (was 12)", field->value());
        press(Qt::Key_Escape); // nothing typed: closes it, and the section goes back
        spdlog::info("demo section-keys: after the second Esc open {} section {}", m_command != nullptr,
                     m_activeView->section().has_value());
    } else if (demo == QLatin1String("section") || demo == QLatin1String("section-right")) {
        startCommand(std::make_unique<SectionCommand>(*this));
        if (demo == QLatin1String("section-right")) {
            if (auto* plane = m_panel->findChild<QComboBox*>()) {
                plane->setCurrentIndex(SectionSpec::Right); // through both holes of the sample bracket
            }
        }
    } else if (demo == QLatin1String("options")) {
        QTimer::singleShot(0, this, [this] { showOptions(true); });
    } else if (demo == QLatin1String("recover") || demo == QLatin1String("recover-ask")) {
        // Recovers what a crashed session left in the autosave folder (portable mode in tests).
        QTimer::singleShot(0, this, [this, demo] { startAutosave(demo == QLatin1String("recover-ask")); });
    } else if (demo == QLatin1String("recover-signout")) {
        // Windows signs out with a sketch open: the "recover" demo after this one finds it.
        startAutosave(false);
        startSketchOn(referencePlane(0), referencePlaneName(0));
        if (SketchEditor* e = sketchEditor()) {
            e->setTool(SketchEditor::Tool::Circle);
            e->clickAt(0, 0);
            e->clickAt(10, 0);
        }
        spdlog::info("demo {}: nothing is unsaved: {}", demo.toStdString(), sessionEnding());
        m_autosave->leaveForRecovery(); // the process would be stopped now
    } else if (demo == QLatin1String("save-changed") || demo == QLatin1String("save-elsewhere")) {
        // Another program wrote the file that is saved again; or Save As names the file of another tab.
        static QTemporaryDir dir; // the question is still open when this returns
        const QString path = dir.filePath(QStringLiteral("bracket.blpart"));
        DocumentView* first = m_activeView;
        QString error;
        if (!doc::savePart(first->document()->model(), path, &error, {})) {
            spdlog::error("demo {}: {}", demo.toStdString(), error.toStdString());
            return;
        }
        first->document()->setFilePath(path);
        if (demo == QLatin1String("save-changed")) {
            QFile file(path);
            (void)file.open(QIODevice::ReadWrite);
            file.setFileTime(QDateTime::currentDateTime().addSecs(60), QFileDevice::FileModificationTime);
            file.close();
            QTimer::singleShot(0, this, [this, first] { saveDocument(first, false); });
        } else {
            newPart();
            QTimer::singleShot(0, this, [this, path] { mayWrite(m_activeView, path.toUpper()); });
        }
    } else if (demo == QLatin1String("changed-on-disk")) {
        // Another program wrote the file, there are changes here, and a script saves while that is being asked.
        static QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("bracket.blpart"));
        doc::Document* first = m_activeView->document();
        QString error;
        if (!doc::savePart(first->model(), path, &error, {})) {
            spdlog::error("demo changed-on-disk: {}", error.toStdString());
            return;
        }
        first->setFilePath(path);
        emit console().lineEntered(QStringLiteral("bl.active().color = '#3070c0'"));
        QFile file(path);
        (void)file.open(QIODevice::ReadWrite);
        const QDateTime written = QDateTime::currentDateTime().addSecs(60);
        file.setFileTime(written, QFileDevice::FileModificationTime);
        file.close();
        QTimer::singleShot(0, this, [this] { checkFilesOnDisk(nullptr); });
        QTimer::singleShot(500, this, [this, path, written] {
            emit console().lineEntered(QStringLiteral("bl.documents()[0].save()"));
            spdlog::info("demo changed-on-disk: asked {}, the other file is kept: {}", m_checkingDisk,
                         std::abs(QFileInfo(path).lastModified().secsTo(written)) < 2);
        });
    } else if (demo == QLatin1String("sketch-convert")) {
        // Sketch on the largest flat face of the first body and convert that face's edges.
        const doc::Document* d = activeDocument();
        if (!d || d->model().bodies.empty()) {
            return;
        }
        TopoDS_Shape best;
        double bestArea = 0.0;
        for (TopExp_Explorer it(d->model().bodies.front().shape, TopAbs_FACE); it.More(); it.Next()) {
            if (!kernel::planeOfFace(it.Current())) {
                continue;
            }
            GProp_GProps props;
            BRepGProp::SurfaceProperties(it.Current(), props);
            if (props.Mass() > bestArea) {
                bestArea = props.Mass();
                best = it.Current();
            }
        }
        if (best.IsNull()) {
            return;
        }
        startSketchOn(facePlane(*kernel::planeOfFace(best)), tr("Face"));
        if (SketchEditor* e = sketchEditor()) {
            e->setTool(SketchEditor::Tool::Convert);
            e->convertShape(best);
            spdlog::info("demo sketch-convert: {} curves, {}", e->sketch().curves().size(),
                         sketch::statusName(e->solveResult().status));
        }
    } else if (demo.startsWith(QLatin1String("revolve"))) {
        runRevolveDemo(demo == QLatin1String("revolve-panel") || demo == QLatin1String("revolve-two-panel"),
                       demo.startsWith(QLatin1String("revolve-two")));
    } else if (demo.startsWith(QLatin1String("sweep"))) {
        runSweepDemo(demo == QLatin1String("sweep-panel"));
    } else if (demo.startsWith(QLatin1String("loft"))) {
        runLoftDemo(demo == QLatin1String("loft-panel"));
    } else if (demo.startsWith(QLatin1String("sketch")) || demo.startsWith(QLatin1String("part"))) {
        // Draws an L bracket profile with the tools as a user would (clicks in sketch coordinates),
        // dimensions part of it and selects the bottom line (relations in the Property Panel).
        startSketchOn(referencePlane(0), referencePlaneName(0));
        SketchEditor* e = sketchEditor();
        if (!e) {
            return;
        }
        using Tool = SketchEditor::Tool;
        using Clicks = std::initializer_list<std::pair<double, double>>;
        auto clicks = [e](Clicks points) {
            for (const auto& [u, v] : points) {
                e->clickAt(u, v);
            }
        };
        if (demo == QLatin1String("sketch-splines")) {
            // A closed curve through points, a wave by control points (selected, so its curvature
            // comb shows) and a profile of two lines closed by a curve through points.
            e->setTool(Tool::Spline);
            e->setSplineForm(true, 3);
            clicks({{-60, 10}, {-40, 30}, {-20, 15}, {-30, -10}, {-55, -12}, {-60, 10}});
            e->setSplineForm(false, 3);
            clicks({{0, 40}, {15, 60}, {30, 20}, {45, 55}, {60, 35}});
            e->endChain();
            e->setTool(Tool::Line);
            clicks({{0, 0}, {60, 0}, {60, 15}});
            e->endChain();
            e->setTool(Tool::Spline);
            e->setSplineForm(true, 3);
            clicks({{60, 15}, {35, 25}, {15, 10}, {0, 0}});
            e->endChain();
            e->setTool(Tool::Select);
            const sketch::Sketch& s = e->sketch();
            for (const sketch::Curve& c : s.curves()) {
                if (c.type == sketch::CurveType::Spline && !c.fit) {
                    e->select({c.id});
                }
            }
            int splines = 0;
            for (const sketch::Curve& c : s.curves()) {
                splines += c.type == sketch::CurveType::Spline ? 1 : 0;
            }
            spdlog::info("demo sketch-splines: {} curves, {} splines, {}, DOF {}, {} regions", s.curves().size(), splines,
                         sketch::statusName(e->solveResult().status), e->solveResult().dof, e->contours().regions.size());
            return;
        }
        if (demo == QLatin1String("sketch-ellipses")) {
            // A whole ellipse (selected, so its curvature comb shows), a partial one closed by a
            // line, and a conic standing on a base line.
            e->setTool(Tool::Ellipse);
            clicks({{-40, 20}, {-10, 30}, {-35, 35}});
            e->setTool(Tool::PartialEllipse);
            clicks({{20, 0}, {45, 0}, {40, 9}, {0, 9}});
            e->setTool(Tool::Line);
            clicks({{0, 9}, {40, 9}});
            e->endChain();
            e->setTool(Tool::Line);
            clicks({{70, 0}, {0, -30}});
            e->endChain();
            e->setConicRho(0.4);
            e->setTool(Tool::Conic);
            clicks({{0, -30}, {70, 0}, {20, 10}});
            e->setTool(Tool::Select);
            const sketch::Sketch& s = e->sketch();
            int kinds[3] = {0, 0, 0};
            for (const sketch::Curve& c : s.curves()) {
                if (c.type == sketch::CurveType::Ellipse) {
                    ++kinds[hasEnds(c) ? 1 : 0];
                    if (!hasEnds(c)) {
                        e->select({c.id});
                    }
                }
                kinds[2] += c.type == sketch::CurveType::Conic ? 1 : 0;
            }
            spdlog::info("demo sketch-ellipses: {} curves, {} ellipses, {} partial, {} conics, {}, DOF {}, {} regions",
                         s.curves().size(), kinds[0], kinds[1], kinds[2], sketch::statusName(e->solveResult().status),
                         e->solveResult().dof, e->contours().regions.size());
            return;
        }
        if (demo == QLatin1String("sketch-patterns")) {
            // A rectangle copied along a row, and a circle copied round the origin; then a copy
            // selected, so the panel shows its pattern.
            e->setTool(Tool::Rectangle);
            clicks({{0, 0}, {8, 4}});
            e->setTool(Tool::Circle);
            clicks({{4, -10}, {5.5, -10}});
            e->setTool(Tool::LinearPattern);
            clicks({{4, 0}, {8, 2}, {4, 4}, {0, 2}});
            const bool row = e->applyPattern();
            e->setTool(Tool::CircularPattern);
            clicks({{5.5, -10}});
            const bool round = e->applyPattern();
            e->setTool(Tool::Select);
            const sketch::Sketch& s = e->sketch();
            if (!s.patterns().empty() && !s.patterns().front().copies.empty()) {
                e->select({s.patterns().front().copies.back().items.front()});
            }
            spdlog::info("demo sketch-patterns: row {} round {}; {} patterns, {} curves, {}, DOF {}, {} regions", row, round,
                         s.patterns().size(), s.curves().size(), sketch::statusName(e->solveResult().status),
                         e->solveResult().dof, e->contours().regions.size());
            return;
        }
        if (demo == QLatin1String("sketch-text")) {
            // A line of text placed by a click, a second one following an arc over it, and a plate
            // round both: letters become holes, the insides of their loops islands.
            e->setTextOptions(QStringLiteral("Cut 42"), QString(), 10.0, true);
            e->setTool(Tool::Text);
            clicks({{-30, 0}});
            e->setTool(Tool::Arc);
            clicks({{0, 0}, {35, 5}, {-35, 5}});
            e->setTextOptions(QStringLiteral("along an arc"), QString(), 5.0);
            e->setTool(Tool::Text);
            const sketch::Sketch& s = e->sketch();
            const double r = std::hypot(35.0, 5.0);
            clicks({{r * std::cos(1.0), r * std::sin(1.0)}}); // on the arc, away from its middle
            e->setTool(Tool::Rectangle);
            clicks({{-45, -10}, {45, 50}});
            e->setTool(Tool::Select);
            if (!s.texts().empty()) {
                e->select({s.texts().front().curves.front()});
            }
            spdlog::info("demo sketch-text: {} texts, {} letter curves, {} curves, {}, DOF {}, {} regions", s.texts().size(),
                         std::count_if(s.curves().begin(), s.curves().end(), [](const sketch::Curve& c) { return c.text != 0; }),
                         s.curves().size(), sketch::statusName(e->solveResult().status), e->solveResult().dof,
                         e->contours().regions.size());
            return;
        }
        if (demo == QLatin1String("sketch-edit")) {
            // Trim, extend, mirror and the Sketch Doctor on a few loose lines.
            auto curveCount = [e] { return e->sketch().curves().size(); };
            auto line = [&](std::pair<double, double> a, std::pair<double, double> b, Tool tool = Tool::Line) {
                e->setTool(tool);
                clicks({a, b});
            };
            line({0, 0}, {40, 0});
            line({20, -10}, {20, 10});
            line({30, -10}, {30, 10});
            e->setTool(Tool::Trim);
            clicks({{25, 0}}); // the piece between the two verticals
            spdlog::info("demo sketch-edit: trim -> {} curves", curveCount());
            e->setTool(Tool::Trim);
            clicks({{20, 5}}); // the upper half of the first vertical
            e->setTool(Tool::Extend);
            clicks({{18, 0}}); // past the stub of the first vertical to the second one
            spdlog::info("demo sketch-edit: extend -> {} curves", curveCount());
            line({50, -10}, {50, 10}, Tool::Centerline);
            e->setTool(Tool::Circle);
            clicks({{42, 5}, {44, 5}});
            e->setTool(Tool::Mirror);
            clicks({{44, 5}, {50, -5}});
            const bool mirrored = e->applyMirror();
            spdlog::info("demo sketch-edit: mirror {} -> {} curves", mirrored, curveCount());
            line({0, 20}, {10, 20});
            line({0, 20}, {10, 20}); // a duplicate for the Sketch Doctor
            e->setTool(Tool::Doctor);
            const size_t found = e->issues().size();
            e->repairAll();
            spdlog::info("demo sketch-edit: doctor {} issue(s), {} after Repair All; {} curves, {}", found,
                         e->issues().size(), curveCount(), sketch::statusName(e->solveResult().status));
            return;
        }
        // Lines to the fillet, a tangent arc, then lines back to the origin (the line leaving
        // the arc picks up tangency, the closing one its vertical relation).
        e->setTool(Tool::Line);
        clicks({{0, 0}, {60, 0}, {60, 10}, {15, 10}});
        e->setTool(Tool::TangentArc);
        clicks({{15, 10}, {10, 15}});
        e->setTool(Tool::Line);
        clicks({{10, 15}, {10, 40}, {0, 40}, {0, 0}});
        e->setTool(Tool::Circle);
        clicks({{40, 5}, {42.5, 5}});
        // Dimension: pick, place, accept the measured value.
        e->setTool(Tool::Dimension);
        const Clicks dimensions[] = {
            {{30, 0}, {30, -9}},          // overall width 60
            {{60, 5}, {69, 5}},           // end height 10
            {{0, 20}, {-9, 20}},          // overall height 40
            {{5, 40}, {5, 49}},           // leg width 10
            {{11.4645, 11.4645}, {6, 6}}, // fillet R5
            {{42.5, 5}, {52, 16}},        // hole diameter 5
            {{40, 5}, {0, 0}, {20, -19}}, // hole from the origin, horizontal 40
            {{40, 5}, {50, 0}, {47, 2.5}}, // hole above the bottom edge 5
        };
        if (demo != QLatin1String("sketch-partial")) {
            for (const Clicks& dim : dimensions) {
                clicks(dim);
                e->escapePressed(); // close the value box, keeping the value
            }
        }
        if (demo.startsWith(QLatin1String("part"))) {
            runPartDemo(demo == QLatin1String("part-preview"));
            if (demo == QLatin1String("part-controller")) {
                demoController(this);
            }
            if (demo == QLatin1String("part-configurations")) {
                activeDocument()->transact(tr("Configurations"), [](doc::PartModel& m) {
                    m.configurations.push_back({"Short", {{"Extrude1.Depth", "8mm"}}});
                    m.configurations.push_back({"Tall", {{"Extrude1.Depth", "30mm"}}});
                    m.activeConfiguration = "Tall";
                    return true;
                });
                const auto& m = activeDocument()->model();
                spdlog::info("demo part-configurations: {} rows, {} depth {} mm {}",
                             m.configurations.size(), m.activeConfiguration.toStdString(),
                             m.features.at(1).extrude.depth, m.configurationError.toStdString());
                QTimer::singleShot(0, this, [this] { editConfigurations(*activeDocument(), this); });
            }
            if (demo == QLatin1String("part-render")) {
                const auto finishes = doc::appearanceLibrary();
                activeDocument()->transact(tr("Rendering"), [&](doc::PartModel& part) {
                    part.scene.environment = "studio";
                    part.scene.ground = true;
                    part.scene.paint({}, {}, finishes.value("Brass"));
                    part.scene.lights.emplace_back();
                    part.scene.cameras.push_back({"Overview"});
                    part.scene.camera = "Overview";
                    return true;
                });
                const auto& scene = activeDocument()->model().scene;
                spdlog::info("part-render: {} presets, {} lighting, ground {}, metalness {}, {} light, camera {}",
                             finishes.size(), scene.environment.toStdString(), scene.ground,
                             scene.appearance()->metalness, scene.lights.size(), scene.camera.toStdString());
            }
            if (demo == QLatin1String("part-share")) {
                shareForBrowser(activeView(), m_smokeOut + QStringLiteral(".blview"));
            }
            if (demo == QLatin1String("part-scan")) {
                demoScan(activeView());
            }
            if (demo.startsWith(QLatin1String("part-ui-"))) {
                m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
                QTimer::singleShot(150, this, [this, demo] { runContextDemo(demo); }); // once that is drawn
            }
            if (demo.startsWith(QLatin1String("part-fillet"))) {
                runFilletDemo(demo == QLatin1String("part-fillet") || demo == QLatin1String("part-fillet-zero"));
            }
            if (demo.startsWith(QLatin1String("part-shell"))) {
                runShellDemo(demo == QLatin1String("part-shell-panel"));
            }
            if (demo.startsWith(QLatin1String("part-draft"))) {
                runDraftDemo(demo == QLatin1String("part-draft-panel"));
            }
            if (demo.startsWith(QLatin1String("part-csys"))) {
                runCsysDemo(demo == QLatin1String("part-csys-panel"));
            }
            if (demo.startsWith(QLatin1String("part-axis"))) {
                runAxisDemo(demo == QLatin1String("part-axis-panel"));
            }
            if (demo.startsWith(QLatin1String("part-plane"))) {
                runPlaneDemo(demo == QLatin1String("part-plane-panel"));
            }
            if (demo == QLatin1String("part-section-keys")) {
                runDemo(QStringLiteral("section-keys")); // on the bracket
            }
            if (demo.startsWith(QLatin1String("part-refplanes"))) {
                runRefPlanesDemo(demo == QLatin1String("part-refplanes-panel"));
            }
            if (demo.startsWith(QLatin1String("part-upto"))) {
                runUpToDemo(demo == QLatin1String("part-upto-panel"));
            }
            if (demo.startsWith(QLatin1String("part-featmirror"))) {
                runFeatureMirrorDemo(demo == QLatin1String("part-featmirror-panel"));
            }
            if (demo.startsWith(QLatin1String("part-whole-fillet"))) {
                runWholeFilletDemo(demo == QLatin1String("part-whole-fillet-panel"));
            }
            if (demo.startsWith(QLatin1String("part-joint"))) {
                runJointDemo(demo == QLatin1String("part-joint-panel"));
            }
            if (demo.startsWith(QLatin1String("part-face-fillet"))) {
                runFaceFilletDemo(demo == QLatin1String("part-face-fillet-panel"));
            }
            if (demo.startsWith(QLatin1String("part-chamfer-angle"))) {
                runChamferAngleDemo(demo == QLatin1String("part-chamfer-angle-panel"));
            }
            if (demo == QLatin1String("part-check")) {
                int checked = 0;
                spdlog::info("demo part-check: {}", checkGeometryHtml(*activeDocument(), &checked).toStdString());
                QTimer::singleShot(0, this, [this] { checkGeometry(); });
            }
            if (demo.startsWith(QLatin1String("part-issues"))) {
                activeDocument()->transact(tr("Issues"), [](doc::PartModel& m) {
                    doc::Feature move;
                    move.type = doc::FeatureType::Move;
                    move.name = QStringLiteral("Move%1").arg(++m.moveCount); // no bodies: an error
                    m.features.push_back(move);
                    doc::Equation eq;
                    eq.target = QStringLiteral("Extrude1.Depth");
                    eq.expression = QStringLiteral("Width * ");
                    m.equations.push_back(eq);
                    return true;
                });
                for (const RebuildIssue& issue : rebuildIssues(activeDocument()->model())) {
                    spdlog::info("demo part-issues: {} {}: {}", issue.error ? "error" : "warning",
                                 issue.name.toStdString(), issue.message.toStdString());
                }
                if (demo == QLatin1String("part-issues-dialog")) {
                    QTimer::singleShot(0, this, [this] { showRebuildIssues(); });
                }
            }
            if (demo.startsWith(QLatin1String("part-move")) || demo.startsWith(QLatin1String("part-combine"))) {
                runBodyDemo(demo.startsWith(QLatin1String("part-combine")), demo.endsWith(QLatin1String("-panel")));
            }
            if (demo.startsWith(QLatin1String("part-mirror"))) {
                runMirrorDemo(demo == QLatin1String("part-mirror-panel"));
            }
            if (demo.startsWith(QLatin1String("part-linear-pattern"))) {
                runPatternDemo(false, demo == QLatin1String("part-linear-pattern-panel"));
            }
            if (demo.startsWith(QLatin1String("part-circular-pattern"))) {
                runPatternDemo(true, demo == QLatin1String("part-circular-pattern-panel"));
            }
            if (demo.startsWith(QLatin1String("part-hole"))) {
                runHoleDemo(demo == QLatin1String("part-hole-panel"));
            }
            if (demo.startsWith(QLatin1String("part-tapped"))) {
                runHoleDemo(demo == QLatin1String("part-tapped-panel"), true);
            }
            if (demo.startsWith(QLatin1String("part-equations"))) {
                const std::vector<doc::Equation> equations = {
                    {QStringLiteral("Width"), QStringLiteral("80mm")},
                    {QStringLiteral("Sketch1.D1"), QStringLiteral("Width")},
                    {QStringLiteral("Extrude1.Depth"), QStringLiteral("Width / 4")},
                    {QStringLiteral("Sketch1.D6"), QStringLiteral("round(Extrude1.Depth / 3)")},
                };
                activeDocument()->transact(tr("Equations"), [&](doc::PartModel& m) {
                    m.equations = equations;
                    return true;
                });
                for (const doc::Equation& eq : activeDocument()->model().equations) {
                    spdlog::info("demo part-equations: {} = {} -> {}{}", eq.target.toStdString(),
                                 eq.expression.toStdString(), eq.valueText.toStdString(), eq.error.toStdString());
                }
                spdlog::info("demo part-equations: volume {:.2f}",
                             kernel::computeStats(activeDocument()->model().bodies.front().shape).volume);
                if (demo == QLatin1String("part-equations-dialog")) {
                    QTimer::singleShot(0, this, [this] { editEquations(); });
                }
            }
            if (demo.startsWith(QLatin1String("part-appearance")) && m_activeView) {
                // The whole part in steel, then the top of the foot in a colour of its own.
                m_activeView->viewer()->clearSelection();
                applyAppearance(QColor(0x8A9199));
                const doc::Body& body = activeDocument()->model().bodies.front();
                int picked = 0;
                for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
                    const auto plane = kernel::planeOfFace(it.Current());
                    if (plane && plane->Axis().Direction().Y() > 0.999 && std::abs(plane->Location().Y() - 10.0) < 1e-6) {
                        picked += m_activeView->viewer()->select(m_activeView->objectOf(body.id), it.Current()) ? 1 : 0;
                    }
                }
                applyAppearance(QColor(0xE67E22));
                m_activeView->viewer()->clearSelection();
                m_resources->setCurrentIndex(3);
                spdlog::info("demo part-appearance: {} face(s) picked, {} coloured", picked,
                             activeDocument()->model().bodies.front().faceColors.size());
            }
            if (demo.startsWith(QLatin1String("part-properties"))) {
                activeDocument()->transact(tr("Edit Properties"), [](doc::PartModel& m) {
                    m.properties = {{QStringLiteral("Part Number"), QStringLiteral("BL-0042")},
                                    {QStringLiteral("Description"), QStringLiteral("Mounting bracket")},
                                    {QStringLiteral("Revision"), QStringLiteral("B")}};
                    return true;
                });
                m_resources->setCurrentIndex(4);
                spdlog::info("demo part-properties: {} properties", activeDocument()->model().properties.size());
            }
            if (demo.startsWith(QLatin1String("part-material"))) {
                MaterialDialog dialog(activeDocument()->model().material, units(), this);
                dialog.selectByName(QStringLiteral("Aluminium 6061"));
                setMaterial(dialog.material());
                const doc::Material& m = activeDocument()->model().material;
                BRep_Builder builder;
                TopoDS_Compound all;
                builder.MakeCompound(all);
                for (const doc::Body& body : activeDocument()->model().bodies) {
                    builder.Add(all, body.shape);
                }
                const kernel::MassProperties mp = kernel::massProperties(all, m.density);
                spdlog::info("demo part-material: {} {:.2f} g/cm3, mass {:.2f} g, centre ({:.2f}, {:.2f}, {:.2f})",
                             m.name.toStdString(), m.density, mp.mass, mp.centre.X(), mp.centre.Y(), mp.centre.Z());
                if (demo == QLatin1String("part-material-mass")) {
                    QTimer::singleShot(0, this, [this] { showMassProperties(); });
                } else if (demo == QLatin1String("part-material-dialog")) {
                    QTimer::singleShot(0, this, [this] { editMaterial(); });
                }
            }
            if (demo.startsWith(QLatin1String("part-style-"))) { // part-style-hlv and so on
                m_registry->trigger(QStringLiteral("view.style.") + demo.mid(11));
            }
            if (demo == QLatin1String("part-fillet-zero")) {
                // OK does not take a radius that cannot be: the panel stays open and says why.
                QTimer::singleShot(100, this, [this] { // once the panel is shown
                    for (const char* typed : {"0", "-5", "wide", "3"}) {
                        LengthField* radius = nullptr;
                        for (LengthField* field : m_panel->findChildren<LengthField*>()) {
                            radius = !radius && field->isVisibleTo(m_panel) ? field : radius;
                        }
                        if (!m_command || !radius) {
                            spdlog::error("demo part-fillet-zero: no radius to type {}", typed);
                            return;
                        }
                        radius->setText(QLatin1String(typed));
                        emit radius->returnPressed();
                        finishCommand(true);
                        spdlog::info("demo part-fillet-zero: {} open {}, {}", typed, m_command != nullptr,
                                     m_command ? radius->problem().toStdString() : std::string("taken"));
                    }
                });
            }
            if (demo == QLatin1String("part-fillet-edit")) {
                // Edit Fillet1 again: the model goes back to before it, its edges picked.
                for (const doc::Feature& f : activeDocument()->model().features) {
                    if (f.type == doc::FeatureType::Fillet) {
                        editFeature(f.id);
                        break;
                    }
                }
                if (auto* x = dynamic_cast<EdgeFeatureCommand*>(m_command.get())) {
                    spdlog::info("demo part-fillet-edit: {} edges picked again", x->edgeCount());
                }
            }
            if (demo == QLatin1String("part-export")) {
                // The finished part in every export format, next to the screenshot.
                const QString base = QFileInfo(m_smokeOut).absolutePath() + QStringLiteral("/demo-export.");
                for (const auto format : {kernel::ExportFormat::Step, kernel::ExportFormat::Stl, kernel::ExportFormat::Obj,
                                          kernel::ExportFormat::Glb, kernel::ExportFormat::ThreeMf}) {
                    const auto bodies = doc::exportBodiesOf(activeDocument()->model(), kernel::isMeshFormat(format));
                    const QString file = base + QLatin1String(kernel::exportExtension(format));
                    const kernel::ExportResult r = kernel::exportBodies(bodies, file.toStdWString(), format);
                    spdlog::info("demo part-export: {} {} ({} triangles)", kernel::exportExtension(format),
                                 r.ok ? std::string("ok") : r.error, r.triangles);
                }
            }
            if (demo == QLatin1String("part-tree")) {
                // Roll back above the cut and show the whole history expanded.
                setRollback(3);
                if (auto* tree = m_tree->findChild<QTreeWidget*>()) {
                    tree->expandAll();
                }
            }
            return;
        }
        if (demo == QLatin1String("sketch-tools")) {
            // Round the far corner, offset the outline inwards, then a slot in the leg and a
            // hexagon in the flange, and end in the Sketch Doctor.
            e->setFilletRadius(3.0);
            e->setTool(Tool::Fillet);
            clicks({{60, 0}});
            e->setOffsetDistance(1.5, true);
            e->setTool(Tool::Offset);
            clicks({{30, 0}});
            e->applyOffset();
            e->setTool(Tool::Slot);
            clicks({{5, 22}, {5, 32}, {7, 27}});
            e->setPolygonSides(6);
            e->setTool(Tool::Polygon);
            clicks({{25, 5}, {28, 5}});
            e->showRelations(false); // a cleaner picture
            e->setTool(Tool::Doctor);
            const sketch::Sketch& s = e->sketch();
            spdlog::info("demo sketch-tools: {} curves, {} constraints, {}, DOF {}, {} regions, {} issues",
                         s.curves().size(), s.constraints().size(),
                         sketch::statusName(e->solveResult().status), e->solveResult().dof,
                         e->contours().regions.size(), e->issues().size());
            return;
        }
        e->setTool(Tool::Select);
        if (demo == QLatin1String("sketch-exit")) {
            finishCommand(true);
            if (m_activeView) {
                m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
            }
        } else {
            const sketch::Sketch& s = e->sketch();
            for (const sketch::Curve& c : s.curves()) {
                const sketch::Point* a = s.point(c.p1);
                const sketch::Point* b = s.point(c.p2);
                if (c.type == sketch::CurveType::Line && a && b && std::abs(a->y) < 1e-6 && std::abs(b->y) < 1e-6) {
                    e->select({c.id});
                    break;
                }
            }
            const sketch::SolveResult& r = e->solveResult();
            spdlog::info("demo sketch: {} curves, {} constraints, {}, DOF {}", s.curves().size(), s.constraints().size(),
                         sketch::statusName(r.status), r.dof);
        }
    }
}

void MainWindow::runPartDemo(bool stopAtCut) {
    // The bracket sketch is open: extrude it 20 mm, sketch a circle on the end face, cut it
    // through all, then save the part next to the screenshot (a second smoke run opens it).
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    auto accept = [this](const char* what) {
        finishCommand(true);
        if (m_command) {
            spdlog::error("demo part: {} refused", what);
            finishCommand(false, true);
            return false;
        }
        return true;
    };
    finishCommand(true); // close the sketch
    startExtrude(false);
    if (auto* x = dynamic_cast<ExtrudeCommand*>(m_command.get())) {
        x->setDepth(20.0);
    }
    if (!accept("boss")) {
        return;
    }
    const doc::Feature* boss = nullptr;
    for (const doc::Feature& f : d->model().features) {
        if (f.type == doc::FeatureType::Extrude) {
            boss = &f;
        }
    }
    const doc::Body* body = boss ? d->model().body(boss->body) : nullptr;
    const std::vector<TopoDS_Face> caps =
        body ? body->named.find(doc::namingKey(boss->id) + "/EndCap") : std::vector<TopoDS_Face>{};
    const auto plane = caps.empty() ? std::nullopt : kernel::planeOfFace(caps.front());
    if (!plane) {
        spdlog::error("demo part: no end face");
        return;
    }
    startSketchOn(kernel::sketchAxesOnFace(*plane), tr("Face of %1").arg(body->name),
                  kernel::referenceTo(body->named, caps.front()));
    if (SketchEditor* e = sketchEditor()) {
        e->setTool(SketchEditor::Tool::Circle);
        e->clickAt(5, 30);
        e->clickAt(8, 30);
    }
    finishCommand(true);
    startExtrude(true);
    if (auto* x = dynamic_cast<ExtrudeCommand*>(m_command.get())) {
        x->setEnd(doc::EndCondition::ThroughAll);
        x->setReverse(true); // into the material
    }
    if (stopAtCut) {
        if (m_activeView) {
            m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
        }
        return;
    }
    if (!accept("cut")) {
        return;
    }
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
    for (const doc::Feature& f : d->model().features) {
        spdlog::info("demo part: {} {} {}", f.name.toStdString(), static_cast<int>(f.state), f.message.toStdString());
    }
    for (const doc::Body& b : d->model().bodies) {
        GProp_GProps props;
        BRepGProp::VolumeProperties(b.shape, props);
        spdlog::info("demo part: body {} volume {:.2f}", b.name.toStdString(), props.Mass());
    }
    if (!m_smokeOut.isEmpty()) {
        QString path = m_smokeOut;
        path.replace(QLatin1String(".png"), QLatin1String(".blpart"));
        d->setFilePath(path);
        spdlog::info("demo part: saved {} {}", path.toStdString(), saveDocument(m_activeView, false));
    }
}

namespace {

// Edges of a shape that pass a test, each once.
template <class Test>
std::vector<TopoDS_Edge> edgesWhere(const TopoDS_Shape& shape, Test test) {
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> map;
    TopExp::MapShapes(shape, TopAbs_EDGE, map);
    std::vector<TopoDS_Edge> out;
    for (int i = 1; i <= map.Extent(); ++i) {
        const TopoDS_Edge e = TopoDS::Edge(map(i));
        BRepAdaptor_Curve c(e);
        if (test(c)) {
            out.push_back(e);
        }
    }
    return out;
}

gp_Pnt middleOf(const BRepAdaptor_Curve& c) { return c.Value(0.5 * (c.FirstParameter() + c.LastParameter())); }

} // namespace

void MainWindow::runShellDemo(bool stopInPanel) {
    // On the bracket of the part demo: hollow it out, open at the face nearest the viewer (+Z).
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const QUuid bodyId = d->model().bodies.front().id;
    TopoDS_Face front;
    double bestZ = -1e100;
    for (TopExp_Explorer it(d->model().bodies.front().shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        if (plane && plane->Axis().Direction().Z() > 0.999 && plane->Location().Z() > bestZ) {
            bestZ = plane->Location().Z();
            front = TopoDS::Face(it.Current());
        }
    }
    startShell();
    auto* shell = dynamic_cast<ShellCommand*>(m_command.get());
    if (!shell || front.IsNull()) {
        return;
    }
    shell->pickFace(bodyId, front);
    shell->setThickness(1.5);
    spdlog::info("demo part-shell: {} face(s) picked", shell->faceCount());
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo part-shell: shell refused");
        finishCommand(false, true);
        return;
    }
    GProp_GProps props;
    BRepGProp::VolumeProperties(d->model().bodies.front().shape, props);
    spdlog::info("demo part-shell: volume {:.2f}", props.Mass());
}

void MainWindow::runBodyDemo(bool combine, bool stopInPanel) {
    // On the bracket of the part demo: a copy turned a quarter turn about Z and moved 40 mm along
    // X, standing across the original; then (combine) the copy cut out of the bracket.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const QUuid original = d->model().bodies.front().id;
    startBodyFeature(doc::FeatureType::Move);
    auto* move = dynamic_cast<BodyCommand*>(m_command.get());
    if (!move) {
        spdlog::error("demo part-move: no move command");
        return;
    }
    doc::MoveParams params;
    params.bodies = {original};
    params.copy = true;
    params.dx = 40.0;
    params.angle = 90.0;
    move->setMove(params);
    if (!combine && stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo part-move: copy refused");
        finishCommand(false, true);
        return;
    }
    auto volumes = [d] {
        std::string text;
        for (const doc::Body& b : d->model().bodies) {
            GProp_GProps props;
            BRepGProp::VolumeProperties(b.shape, props);
            text += fmt::format("{}{:.2f}", text.empty() ? "" : ", ", props.Mass());
        }
        return text;
    };
    spdlog::info("demo part-move: {} bodies, volumes {}", d->model().bodies.size(), volumes());
    if (combine) {
        startBodyFeature(doc::FeatureType::Combine);
        auto* command = dynamic_cast<BodyCommand*>(m_command.get());
        if (!command || d->model().bodies.size() < 2) {
            spdlog::error("demo part-combine: no combine command");
            return;
        }
        doc::CombineParams cut;
        cut.op = doc::CombineOp::Subtract;
        cut.target = original;
        for (const doc::Body& b : d->model().bodies) {
            if (b.id != original) {
                cut.tools.push_back(b.id);
            }
        }
        command->setCombine(cut);
        if (stopInPanel) {
            return;
        }
        finishCommand(true);
        if (m_command) {
            spdlog::error("demo part-combine: combine refused");
            finishCommand(false, true);
            return;
        }
        spdlog::info("demo part-combine: {} bodies, volumes {}", d->model().bodies.size(), volumes());
    }
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
}

void MainWindow::runMirrorDemo(bool stopInPanel) {
    // On the bracket of the part demo: mirror it about its outer left face, merged into a T.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    TopoDS_Face left;
    double minX = 1e100;
    for (TopExp_Explorer it(d->model().bodies.front().shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        if (plane && plane->Axis().Direction().X() < -0.999 && plane->Location().X() < minX) {
            minX = plane->Location().X();
            left = TopoDS::Face(it.Current());
        }
    }
    startMirror();
    auto* command = dynamic_cast<MirrorCommand*>(m_command.get());
    if (!command || left.IsNull()) {
        return;
    }
    doc::PlaneRef plane;
    plane.face = kernel::referenceTo(d->model().bodies.front().named, left);
    command->setPlane(plane);
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo part-mirror: mirror refused");
        finishCommand(false, true);
        return;
    }
    GProp_GProps props;
    BRepGProp::VolumeProperties(d->model().bodies.front().shape, props);
    spdlog::info("demo part-mirror: {} bodies, volume {:.2f}", d->model().bodies.size(), props.Mass());
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
}

void MainWindow::runSweepDemo(bool stopInPanel) {
    // A path on the Front plane (up 40, a quarter turn of radius 20, across 40) and a circle of
    // radius 5 on the Top plane where it starts, swept into a bent rod.
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    using Tool = SketchEditor::Tool;
    startSketchOn(referencePlane(0), referencePlaneName(0));
    if (SketchEditor* e = sketchEditor()) {
        e->setTool(Tool::Line);
        e->clickAt(0, 0);
        e->clickAt(0, 40);
        e->setTool(Tool::TangentArc);
        e->clickAt(0, 40);
        e->clickAt(20, 60);
        e->setTool(Tool::Line);
        e->clickAt(20, 60);
        e->clickAt(60, 60);
    }
    finishCommand(true);
    startSketchOn(referencePlane(1), referencePlaneName(1));
    if (SketchEditor* e = sketchEditor()) {
        e->setTool(Tool::Circle);
        e->clickAt(0, 0);
        e->clickAt(5, 0);
    }
    finishCommand(true);
    startSweepLoft(doc::FeatureType::Sweep, false);
    auto* command = dynamic_cast<SweepLoftCommand*>(m_command.get());
    if (!command) {
        spdlog::error("demo sweep: no sweep command");
        return;
    }
    spdlog::info("demo sweep: previewed {}", command->previewed());
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
        m_activeView->viewer()->fitAll();
    }
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo sweep: sweep refused");
        finishCommand(false, true);
        return;
    }
    for (const doc::Feature& f : d->model().features) {
        if (f.type == doc::FeatureType::Sweep) {
            spdlog::info("demo sweep: {} state {} {}", f.name.toStdString(), static_cast<int>(f.state),
                         f.message.toStdString());
        }
    }
    if (!d->model().bodies.empty()) {
        GProp_GProps props;
        BRepGProp::VolumeProperties(d->model().bodies.front().shape, props);
        spdlog::info("demo sweep: {} bodies, volume {:.2f}", d->model().bodies.size(), props.Mass());
    }
    if (m_activeView) {
        m_activeView->viewer()->fitAll();
    }
}

void MainWindow::runLoftDemo(bool stopInPanel) {
    // A 40 mm square on the Front plane and a circle of radius 12 on a plane 40 mm in front of it,
    // lofted into one solid.
    doc::Document* d = activeDocument();
    if (!d) {
        return;
    }
    using Tool = SketchEditor::Tool;
    startSketchOn(referencePlane(0), referencePlaneName(0));
    if (SketchEditor* e = sketchEditor()) {
        e->setTool(Tool::Rectangle);
        e->clickAt(-20, -20);
        e->clickAt(20, 20);
    }
    finishCommand(true);
    startPlane();
    if (auto* plane = dynamic_cast<PlaneCommand*>(m_command.get())) {
        plane->setDistance(40.0);
    }
    finishCommand(true);
    if (m_command || d->model().planes.empty()) {
        spdlog::error("demo loft: plane refused");
        finishCommand(false, true);
        return;
    }
    const doc::BuiltPlane plane = d->model().planes.back();
    startSketchOn(plane.axes, d->model().feature(plane.id)->name, std::nullopt, plane.id);
    if (SketchEditor* e = sketchEditor()) {
        e->setTool(Tool::Circle);
        e->clickAt(0, 0);
        e->clickAt(12, 0);
    }
    finishCommand(true);
    startSweepLoft(doc::FeatureType::Loft, false);
    auto* command = dynamic_cast<SweepLoftCommand*>(m_command.get());
    if (!command) {
        spdlog::error("demo loft: no loft command");
        return;
    }
    spdlog::info("demo loft: previewed {}", command->previewed());
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
        m_activeView->viewer()->fitAll();
    }
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo loft: loft refused");
        finishCommand(false, true);
        return;
    }
    for (const doc::Feature& f : d->model().features) {
        if (f.type == doc::FeatureType::Loft) {
            spdlog::info("demo loft: {} state {} {}", f.name.toStdString(), static_cast<int>(f.state),
                         f.message.toStdString());
        }
    }
    if (!d->model().bodies.empty()) {
        GProp_GProps props;
        BRepGProp::VolumeProperties(d->model().bodies.front().shape, props);
        spdlog::info("demo loft: {} bodies, volume {:.2f}", d->model().bodies.size(), props.Mass());
    }
    if (m_activeView) {
        m_activeView->viewer()->fitAll();
    }
}

void MainWindow::runHoleDemo(bool stopInPanel, bool tapped) {
    // On the bracket of the part demo: two points sketched on the top of its foot (y = 10), then
    // M5 counterbored holes through the foot at them (or M6 tapped ones).
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const doc::Body& body = d->model().bodies.front();
    TopoDS_Face top;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        if (plane && plane->Axis().Direction().Y() > 0.999 && std::abs(plane->Location().Y() - 10.0) < 1e-6) {
            top = TopoDS::Face(it.Current());
        }
    }
    const auto plane = top.IsNull() ? std::nullopt : kernel::planeOfFace(top);
    if (!plane) {
        spdlog::error("demo part-hole: no top face on the foot");
        return;
    }
    const gp_Ax3 axes = kernel::sketchAxesOnFace(*plane);
    startSketchOn(axes, tr("Face of %1").arg(body.name), kernel::referenceTo(body.named, top));
    SketchEditor* e = sketchEditor();
    if (!e) {
        return;
    }
    e->setTool(SketchEditor::Tool::Point);
    for (const gp_Pnt& at : {gp_Pnt(25, 10, 10), gp_Pnt(52, 10, 10)}) {
        const gp_Vec v(axes.Location(), at);
        e->clickAt(v.Dot(gp_Vec(axes.XDirection())), v.Dot(gp_Vec(axes.YDirection())));
    }
    finishCommand(true);
    startHole();
    auto* command = dynamic_cast<HoleCommand*>(m_command.get());
    if (!command) {
        spdlog::error("demo part-hole: no hole command");
        return;
    }
    command->setType(tapped ? doc::HoleType::Tapped : doc::HoleType::Counterbore);
    command->setSize(tapped ? QStringLiteral("M6x1") : QStringLiteral("M5"));
    spdlog::info("demo part-hole: {} holes previewed", command->holeCount());
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo part-hole: hole refused");
        finishCommand(false, true);
        return;
    }
    for (const doc::Feature& f : d->model().features) {
        if (f.type == doc::FeatureType::Hole) {
            spdlog::info("demo part-hole: {} state {} {}", f.name.toStdString(), static_cast<int>(f.state),
                         f.message.toStdString());
        }
    }
    GProp_GProps props;
    BRepGProp::VolumeProperties(d->model().bodies.front().shape, props);
    spdlog::info("demo part-hole: volume {:.2f}", props.Mass());
}

void MainWindow::runPatternDemo(bool circular, bool stopInPanel) {
    // On the bracket of the part demo. Linear: the hole cut through the upright, twice more down
    // it 10 mm apart. Circular: the whole bracket four times round the upright's inner edge
    // (vertical, at x = 10, z = 0), merged into one cross-shaped body.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const doc::PartModel& m = d->model();
    const doc::Feature* cut = nullptr;
    for (const doc::Feature& f : m.features) {
        if (f.type == doc::FeatureType::Extrude && f.extrude.cut) {
            cut = &f;
        }
    }
    const QUuid cutId = cut ? cut->id : QUuid();
    startPattern(circular ? doc::PatternType::Circular : doc::PatternType::Linear);
    auto* command = dynamic_cast<PatternCommand*>(m_command.get());
    if (!command) {
        return;
    }
    const char* what = circular ? "part-circular-pattern" : "part-linear-pattern";
    if (circular) {
        const doc::Body& body = m.bodies.front();
        // The vertical edge where the upright's inner face meets the end face nearest the viewer.
        const std::vector<TopoDS_Edge> edges = edgesWhere(body.shape, [](const BRepAdaptor_Curve& c) {
            if (c.GetType() != GeomAbs_Line || std::abs(c.Line().Direction().Y()) < 0.999) {
                return false;
            }
            const gp_Pnt p = middleOf(c);
            return std::abs(p.X() - 10.0) < 1e-6 && std::abs(p.Z()) < 1e-6;
        });
        if (edges.empty()) {
            spdlog::error("demo {}: no axis edge", what);
            return;
        }
        command->setBodies({});
        doc::AxisRef axis;
        axis.edge = kernel::edgeReferenceTo(body.named, edges.front());
        command->setDirection(axis);
        command->setCount(4);
    } else {
        if (cutId.isNull()) {
            spdlog::error("demo {}: no cut to copy", what);
            return;
        }
        command->setFeatures({cutId});
        doc::AxisRef axis;
        axis.standard = 1; // Y, downwards
        command->setDirection(axis);
        command->setReverse(true);
        command->setSpacing(10.0);
        command->setCount(3);
    }
    spdlog::info("demo {}: {} copies previewed", what, command->instanceCount());
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo {}: pattern refused", what);
        finishCommand(false, true);
        return;
    }
    for (const doc::Feature& f : d->model().features) {
        if (f.type == doc::FeatureType::Pattern) {
            spdlog::info("demo {}: {} state {} {}", what, f.name.toStdString(), static_cast<int>(f.state),
                         f.message.toStdString());
        }
    }
    GProp_GProps props;
    BRepGProp::VolumeProperties(d->model().bodies.front().shape, props);
    spdlog::info("demo {}: {} bodies, volume {:.2f}", what, d->model().bodies.size(), props.Mass());
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
}

void MainWindow::runCsysDemo(bool stopInPanel) {
    // On the bracket of the part demo: a coordinate system at the middle of its hole, Z along the
    // hole, X along the model's X.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const doc::Body& body = d->model().bodies.front();
    TopoDS_Face bore; // the narrowest cylinder: a hole, not the fillet
    double radius = 1e100;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const BRepAdaptor_Surface s(TopoDS::Face(it.Current()));
        if (s.GetType() == GeomAbs_Cylinder && s.Cylinder().Radius() < radius) {
            radius = s.Cylinder().Radius();
            bore = TopoDS::Face(it.Current());
        }
    }
    const QUuid bodyId = body.id;
    startCommand(std::make_unique<CsysCommand>(*this));
    auto* command = dynamic_cast<CsysCommand*>(m_command.get());
    if (!command || bore.IsNull()) {
        spdlog::error("demo part-csys: no hole to pick");
        return;
    }
    command->setActiveBox(0);
    const bool origin = command->pickShape(bodyId, bore); // the centre of the bore
    const bool z = command->pickShape(bodyId, bore);      // then its axis
    if (!origin || !z) {
        spdlog::error("demo part-csys: picks refused");
        return;
    }
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    const doc::PartModel& m = d->model();
    if (m.csystems.empty()) {
        spdlog::error("demo part-csys: refused");
        return;
    }
    const gp_Ax3& a = m.csystems.back().axes;
    spdlog::info("demo part-csys: origin ({:.2f}, {:.2f}, {:.2f}), Z ({:.2f}, {:.2f}, {:.2f}), X ({:.2f}, {:.2f}, "
                 "{:.2f})",
                 a.Location().X(), a.Location().Y(), a.Location().Z(), a.Direction().X(), a.Direction().Y(),
                 a.Direction().Z(), a.XDirection().X(), a.XDirection().Y(), a.XDirection().Z());
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
}

void MainWindow::runAxisDemo(bool stopInPanel) {
    // On the bracket of the part demo: an axis along its hole, then a point on its highest corner.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const doc::Body& body = d->model().bodies.front();
    TopoDS_Face bore; // the narrowest cylinder: a hole, not the fillet
    double radius = 1e100;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const BRepAdaptor_Surface s(TopoDS::Face(it.Current()));
        if (s.GetType() == GeomAbs_Cylinder && s.Cylinder().Radius() < radius) {
            radius = s.Cylinder().Radius();
            bore = TopoDS::Face(it.Current());
        }
    }
    TopoDS_Shape corner;
    double best = -1e100;
    for (TopExp_Explorer it(body.shape, TopAbs_VERTEX); it.More(); it.Next()) {
        const gp_Pnt p = BRep_Tool::Pnt(TopoDS::Vertex(it.Current()));
        if (p.Y() + p.Z() + 1e-3 * p.X() > best) {
            best = p.Y() + p.Z() + 1e-3 * p.X();
            corner = it.Current();
        }
    }
    const QUuid bodyId = body.id;
    startCommand(std::make_unique<AxisPointCommand>(*this, doc::FeatureType::Axis));
    auto* axis = dynamic_cast<AxisPointCommand*>(m_command.get());
    if (!axis || bore.IsNull() || !axis->pickShape(bodyId, bore)) {
        spdlog::error("demo part-axis: no hole to pick");
        return;
    }
    finishCommand(true);
    startCommand(std::make_unique<AxisPointCommand>(*this, doc::FeatureType::Point));
    auto* point = dynamic_cast<AxisPointCommand*>(m_command.get());
    if (!point) {
        return;
    }
    doc::PointParams params;
    params.kind = doc::PointKind::Reference;
    point->setPoint(params);
    point->pickShape(bodyId, corner);
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    const doc::PartModel& m = d->model();
    if (m.axes.empty() || m.points.empty()) {
        spdlog::error("demo part-axis: refused");
        return;
    }
    const gp_Ax1& a = m.axes.back().axis;
    const gp_Pnt& p = m.points.back().point;
    spdlog::info("demo part-axis: axis through ({:.2f}, {:.2f}, {:.2f}) along ({:.2f}, {:.2f}, {:.2f}), point at "
                 "({:.2f}, {:.2f}, {:.2f})",
                 a.Location().X(), a.Location().Y(), a.Location().Z(), a.Direction().X(), a.Direction().Y(),
                 a.Direction().Z(), p.X(), p.Y(), p.Z());
}

void MainWindow::runPlaneDemo(bool stopInPanel) {
    // On the bracket of the part demo: a plane 15 mm in front of its front face, then a sketch on
    // that plane (a circle) extruded 5 mm as a new body.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    TopoDS_Face front;
    double maxZ = -1e100;
    for (TopExp_Explorer it(d->model().bodies.front().shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        if (plane && plane->Axis().Direction().Z() > 0.999 && plane->Location().Z() > maxZ) {
            maxZ = plane->Location().Z();
            front = TopoDS::Face(it.Current());
        }
    }
    startPlane();
    auto* command = dynamic_cast<PlaneCommand*>(m_command.get());
    if (!command || front.IsNull()) {
        return;
    }
    doc::PlaneRef base;
    base.face = kernel::referenceTo(d->model().bodies.front().named, front);
    command->setBase(base);
    command->setDistance(15.0);
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command || d->model().planes.empty()) {
        spdlog::error("demo part-plane: plane refused");
        finishCommand(false, true);
        return;
    }
    const doc::BuiltPlane plane = d->model().planes.back();
    spdlog::info("demo part-plane: plane at z {:.2f}", plane.axes.Location().Z());
    startSketchOn(plane.axes, d->model().feature(plane.id)->name, std::nullopt, plane.id);
    if (SketchEditor* e = sketchEditor()) {
        e->setTool(SketchEditor::Tool::Circle);
        e->clickAt(20, 20);
        e->clickAt(28, 20);
    }
    finishCommand(true); // close the sketch
    startExtrude(false);
    if (auto* x = dynamic_cast<ExtrudeCommand*>(m_command.get())) {
        x->setDepth(5.0);
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo part-plane: extrude refused");
        finishCommand(false, true);
        return;
    }
    spdlog::info("demo part-plane: {} bodies", d->model().bodies.size());
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
}

void MainWindow::runRefPlanesDemo(bool stopInPanel) {
    // On the bracket of the part demo: a plane of each kind made from picks, as a user would.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const doc::Body& body = d->model().bodies.front();
    const QUuid bodyId = body.id;
    TopoDS_Shape front, back, bottomBack, upright;
    std::vector<gp_Pnt> frontCorners;
    std::vector<TopoDS_Shape> frontVertices;
    double maxZ = -1e100, minZ = 1e100, lowest = 1e100;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        if (plane && plane->Axis().Direction().Z() > 0.999 && plane->Location().Z() > maxZ) {
            maxZ = plane->Location().Z();
            front = it.Current();
        }
        if (plane && plane->Axis().Direction().Z() < -0.999 && plane->Location().Z() < minZ) {
            minZ = plane->Location().Z();
            back = it.Current();
        }
    }
    for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const BRepAdaptor_Curve c(TopoDS::Edge(it.Current()));
        if (c.GetType() != GeomAbs_Line) {
            continue;
        }
        const gp_Pnt mid = c.Value((c.FirstParameter() + c.LastParameter()) / 2);
        if (std::abs(c.Line().Direction().X()) > 0.999 && std::abs(mid.Z() - minZ) < 1e-6 && mid.Y() < lowest) {
            lowest = mid.Y();
            bottomBack = it.Current();
        }
        if (std::abs(c.Line().Direction().Z()) > 0.999) {
            upright = it.Current();
        }
    }
    for (TopExp_Explorer it(front, TopAbs_VERTEX); it.More(); it.Next()) {
        frontVertices.push_back(it.Current());
        frontCorners.push_back(BRep_Tool::Pnt(TopoDS::Vertex(it.Current())));
    }
    if (front.IsNull() || back.IsNull() || bottomBack.IsNull() || upright.IsNull() || frontCorners.size() < 3) {
        spdlog::error("demo part-refplanes: the bracket is not as expected");
        return;
    }
    // Three front corners not in a line: the first, the one farthest from it, the one farthest
    // from the line through those two.
    size_t farthest = 1, wide = 1;
    for (size_t i = 1; i < frontCorners.size(); ++i) {
        if (frontCorners[i].Distance(frontCorners[0]) > frontCorners[farthest].Distance(frontCorners[0])) {
            farthest = i;
        }
    }
    const gp_Lin line(frontCorners[0], gp_Dir(gp_Vec(frontCorners[0], frontCorners[farthest])));
    for (size_t i = 1; i < frontCorners.size(); ++i) {
        if (line.Distance(frontCorners[i]) > line.Distance(frontCorners[wide])) {
            wide = i;
        }
    }

    struct Step {
        doc::PlaneKind kind;
        std::vector<TopoDS_Shape> picks;
        const char* what;
    };
    const std::vector<Step> steps = {
        {doc::PlaneKind::MidPlane, {back, front}, "midway between the back and front faces"},
        {doc::PlaneKind::ThreePoints, {frontVertices[0], frontVertices[farthest], frontVertices[wide]}, "through three front corners"},
        {doc::PlaneKind::NormalToCurve, {upright}, "square to an upright edge"},
        {doc::PlaneKind::ParallelAtPoint, {back, frontVertices[0]}, "parallel to the back, through a front corner"},
        {doc::PlaneKind::Angle, {back, bottomBack}, "turned 30 degrees about the bottom back edge"},
    };
    for (size_t k = 0; k < steps.size(); ++k) {
        const Step& step = steps[k];
        startPlane();
        auto* command = dynamic_cast<PlaneCommand*>(m_command.get());
        if (!command) {
            return;
        }
        doc::PlaneParams params;
        params.kind = step.kind;
        params.angle = 30.0;
        command->setParams(params);
        for (const TopoDS_Shape& pick : step.picks) {
            if (!command->pickShape(bodyId, pick)) {
                spdlog::error("demo part-refplanes: a pick was refused ({})", step.what);
            }
        }
        if (stopInPanel && k + 1 == steps.size()) {
            return;
        }
        const size_t before = d->model().planes.size();
        finishCommand(true);
        if (m_command || d->model().planes.size() != before + 1) {
            spdlog::error("demo part-refplanes: plane refused ({})", step.what);
            finishCommand(false, true);
            return;
        }
        const gp_Ax3& axes = d->model().planes.back().axes;
        spdlog::info("demo part-refplanes: plane {} at ({:.2f}, {:.2f}, {:.2f}), normal ({:.3f}, {:.3f}, {:.3f})",
                     step.what, axes.Location().X(), axes.Location().Y(), axes.Location().Z(),
                     axes.Direction().X(), axes.Direction().Y(), axes.Direction().Z());
    }
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
}

void MainWindow::runFeatureMirrorDemo(bool stopInPanel) {
    // The hole cut through the bracket's upright (at y = 30), picked by its wall, mirrored about a
    // plane at y = 25: a second hole at y = 20.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    QUuid cut;
    for (const doc::Feature& f : d->model().features) {
        if (f.type == doc::FeatureType::Extrude && f.extrude.cut) {
            cut = f.id;
        }
    }
    const doc::Body& body = d->model().bodies.front();
    const QUuid bodyId = body.id;
    TopoDS_Face wall;
    const std::string cutKey = doc::namingKey(cut) + "/";
    for (const auto& [face, name] : body.named.faces) {
        if (name.rfind(cutKey, 0) == 0 && !kernel::planeOfFace(face)) {
            wall = face;
            break;
        }
    }
    startPlane();
    auto* planeCommand = dynamic_cast<PlaneCommand*>(m_command.get());
    if (wall.IsNull() || !planeCommand) {
        spdlog::error("demo part-featmirror: no hole wall or no plane command");
        return;
    }
    doc::PlaneParams params;
    params.base.standard = 1; // Top
    params.distance = 25.0;
    planeCommand->setParams(params);
    finishCommand(true);
    QUuid plane;
    for (const doc::Feature& f : d->model().features) {
        if (f.type == doc::FeatureType::Plane) {
            plane = f.id;
        }
    }
    const double before = kernel::computeStats(d->model().bodies.front().shape).volume;
    startMirror();
    auto* mirror = dynamic_cast<MirrorCommand*>(m_command.get());
    if (plane.isNull() || !mirror) {
        spdlog::error("demo part-featmirror: no plane or no mirror command");
        return;
    }
    doc::PlaneRef ref;
    ref.feature = plane;
    mirror->setPlane(ref);
    mirror->setMode(MirrorCommand::Mode::Faces);
    if (!mirror->pickFace(bodyId, wall)) {
        spdlog::error("demo part-featmirror: the hole wall was refused");
    }
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo part-featmirror: mirror refused");
        finishCommand(false, true);
        return;
    }
    spdlog::info("demo part-featmirror: volume {:.3f} -> {:.3f}", before,
                 kernel::computeStats(d->model().bodies.front().shape).volume);
}

void MainWindow::runWholeFilletDemo(bool stopInPanel) {
    // On the bracket of the part demo: its front face rounded whole, and the hole cut from its end
    // face taken as a whole feature.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const doc::Body& body = d->model().bodies.front();
    const QUuid bodyId = body.id;
    const double before = kernel::computeStats(body.shape).volume;
    TopoDS_Face front;
    double maxZ = -1e100;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        if (plane && plane->Axis().Direction().Z() > 0.999 && plane->Location().Z() > maxZ) {
            maxZ = plane->Location().Z();
            front = TopoDS::Face(it.Current());
        }
    }
    QUuid cut;
    for (const doc::Feature& f : d->model().features) {
        if (f.type == doc::FeatureType::Extrude && f.extrude.cut) {
            cut = f.id; // the last one: the hole in the end face
        }
    }
    if (front.IsNull() || cut.isNull()) {
        spdlog::error("demo part-whole-fillet: no front face or cut");
        return;
    }
    startEdgeFeature(doc::FeatureType::Fillet);
    auto* fillet = dynamic_cast<EdgeFeatureCommand*>(m_command.get());
    if (!fillet) {
        return;
    }
    fillet->pickFace(bodyId, front);
    fillet->setFeatures({cut});
    fillet->setSize(0.8);
    spdlog::info("demo part-whole-fillet: {} face(s) picked", fillet->faceCount());
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command || d->model().bodies.empty()) {
        spdlog::error("demo part-whole-fillet: fillet refused");
        finishCommand(false, true);
        return;
    }
    spdlog::info("demo part-whole-fillet: volume {:.3f} -> {:.3f}", before,
                 kernel::computeStats(d->model().bodies.front().shape).volume);
}

void MainWindow::runFaceFilletDemo(bool stopInPanel) {
    // On the bracket of the part demo: a face fillet where its front face meets the sides standing
    // on it, the radius running from 0.5 to 1.5 mm along each chain of edges.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const doc::Body& body = d->model().bodies.front();
    const QUuid bodyId = body.id;
    const double before = kernel::computeStats(body.shape).volume;
    TopoDS_Face front;
    double maxZ = -1e100;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        if (plane && plane->Axis().Direction().Z() > 0.999 && plane->Location().Z() > maxZ) {
            maxZ = plane->Location().Z();
            front = TopoDS::Face(it.Current());
        }
    }
    if (front.IsNull()) {
        spdlog::error("demo part-face-fillet: no front face");
        return;
    }
    std::vector<TopoDS_Face> sides;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        const bool touches = [&] {
            for (TopExp_Explorer e(it.Current(), TopAbs_EDGE); e.More(); e.Next()) {
                for (TopExp_Explorer f(front, TopAbs_EDGE); f.More(); f.Next()) {
                    if (e.Current().IsSame(f.Current())) {
                        return true;
                    }
                }
            }
            return false;
        }();
        if (plane && std::abs(plane->Axis().Direction().Z()) < 1e-6 && touches) {
            sides.push_back(TopoDS::Face(it.Current()));
        }
    }
    startEdgeFeature(doc::FeatureType::Fillet);
    auto* fillet = dynamic_cast<EdgeFeatureCommand*>(m_command.get());
    if (!fillet) {
        return;
    }
    fillet->setFaceFillet(true);
    fillet->pickIntoSet(0, bodyId, front);
    for (const TopoDS_Face& side : sides) {
        fillet->pickIntoSet(1, bodyId, side);
    }
    fillet->setSize(0.5);
    fillet->setEndRadius(1.5);
    spdlog::info("demo part-face-fillet: 1 face against {} side(s)", sides.size());
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command || d->model().bodies.empty()) {
        spdlog::error("demo part-face-fillet: fillet refused");
        finishCommand(false, true);
        return;
    }
    spdlog::info("demo part-face-fillet: volume {:.3f} -> {:.3f}", before,
                 kernel::computeStats(d->model().bodies.front().shape).volume);
}

void MainWindow::runChamferAngleDemo(bool stopInPanel) {
    // On the bracket of the part demo: the rims of both holes bevelled 1 mm deep at 30 degrees.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const QUuid bodyId = d->model().bodies.front().id;
    const TopoDS_Shape shape = d->model().bodies.front().shape;
    const double before = kernel::computeStats(shape).volume;
    const std::vector<TopoDS_Edge> rims = edgesWhere(shape, [](const BRepAdaptor_Curve& c) {
        if (c.GetType() != GeomAbs_Circle || std::abs(c.Circle().Location().Z() - 20.0) > 1e-6) {
            return false;
        }
        const double r = c.Circle().Radius();
        return std::abs(r - 2.5) < 1e-6 || std::abs(r - 3.0) < 1e-6; // the two holes
    });
    startEdgeFeature(doc::FeatureType::Chamfer);
    auto* chamfer = dynamic_cast<EdgeFeatureCommand*>(m_command.get());
    if (!chamfer) {
        return;
    }
    for (const TopoDS_Edge& e : rims) {
        chamfer->pickEdge(bodyId, e);
    }
    chamfer->setAngleDistance(1.0, 30.0);
    spdlog::info("demo part-chamfer-angle: {} rims picked", chamfer->edgeCount());
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command || d->model().bodies.empty()) {
        spdlog::error("demo part-chamfer-angle: chamfer refused");
        finishCommand(false, true);
        return;
    }
    spdlog::info("demo part-chamfer-angle: volume {:.3f} -> {:.3f}", before,
                 kernel::computeStats(d->model().bodies.front().shape).volume);
}

void MainWindow::runUpToDemo(bool stopInPanel) {
    // On the bracket of the part demo: a circle on its front face cut up to the back face, with a
    // 3 degree draft, the back face clicked as a user would.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const doc::Body& body = d->model().bodies.front();
    TopoDS_Face front, back;
    double maxZ = -1e100, minZ = 1e100;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        if (plane && plane->Axis().Direction().Z() > 0.999 && plane->Location().Z() > maxZ) {
            maxZ = plane->Location().Z();
            front = TopoDS::Face(it.Current());
        }
        if (plane && plane->Axis().Direction().Z() < -0.999 && plane->Location().Z() < minZ) {
            minZ = plane->Location().Z();
            back = TopoDS::Face(it.Current());
        }
    }
    if (front.IsNull() || back.IsNull()) {
        spdlog::error("demo part-upto: no front or back face");
        return;
    }
    const QUuid bodyId = body.id;
    const double before = kernel::computeStats(body.shape).volume;
    startSketchOn(facePlane(*kernel::planeOfFace(front)), tr("Face of %1").arg(body.name),
                  kernel::referenceTo(body.named, front));
    if (SketchEditor* e = sketchEditor()) {
        e->setTool(SketchEditor::Tool::Circle);
        e->clickAt(5, 17);
        e->clickAt(8, 17);
    }
    finishCommand(true); // close the sketch
    startExtrude(true);
    auto* x = dynamic_cast<ExtrudeCommand*>(m_command.get());
    if (!x) {
        return;
    }
    x->setEnd(doc::EndCondition::UpToSurface);
    x->setReverse(true); // into the bracket
    x->setDraft(3.0);
    if (!x->pickShape(bodyId, back)) {
        spdlog::error("demo part-upto: the back face was refused");
    }
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command || d->model().bodies.empty()) {
        spdlog::error("demo part-upto: extrude refused");
        finishCommand(false, true);
        return;
    }
    spdlog::info("demo part-upto: volume {:.3f} -> {:.3f}", before,
                 kernel::computeStats(d->model().bodies.front().shape).volume);
}

void MainWindow::runDraftDemo(bool stopInPanel) {
    // On the bracket of the part demo: the back face stays, the outer faces of the L lean in
    // towards the front.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const QUuid bodyId = d->model().bodies.front().id;
    TopoDS_Face back, left, bottom;
    double minZ = 1e100, minX = 1e100, minY = 1e100;
    for (TopExp_Explorer it(d->model().bodies.front().shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto plane = kernel::planeOfFace(it.Current());
        if (!plane) {
            continue;
        }
        const gp_Dir n = plane->Axis().Direction();
        const gp_Pnt at = plane->Location();
        if (n.Z() < -0.999 && at.Z() < minZ) {
            minZ = at.Z();
            back = TopoDS::Face(it.Current());
        } else if (n.X() < -0.999 && at.X() < minX) {
            minX = at.X();
            left = TopoDS::Face(it.Current());
        } else if (n.Y() < -0.999 && at.Y() < minY) {
            minY = at.Y();
            bottom = TopoDS::Face(it.Current());
        }
    }
    startDraft();
    auto* draft = dynamic_cast<DraftCommand*>(m_command.get());
    if (!draft || back.IsNull() || left.IsNull() || bottom.IsNull()) {
        return;
    }
    draft->pickFace(bodyId, back);
    draft->pickFace(bodyId, left);
    draft->pickFace(bodyId, bottom);
    draft->setAngle(5.0);
    spdlog::info("demo part-draft: neutral {}, {} face(s) picked", draft->hasNeutral(), draft->faceCount());
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo part-draft: draft refused");
        finishCommand(false, true);
        return;
    }
    GProp_GProps props;
    BRepGProp::VolumeProperties(d->model().bodies.front().shape, props);
    spdlog::info("demo part-draft: volume {:.2f}", props.Mass());
}

void MainWindow::runFilletDemo(bool stopInPanel) {
    // On the bracket of the part demo: round the outer vertical corners, bevel the hole edges.
    doc::Document* d = activeDocument();
    if (!d || d->model().bodies.empty()) {
        return;
    }
    const QUuid bodyId = d->model().bodies.front().id;
    const TopoDS_Shape shape = d->model().bodies.front().shape;
    const std::vector<std::pair<double, double>> corners = {{60, 0}, {60, 10}, {0, 40}, {10, 40}, {0, 0}};
    const std::vector<TopoDS_Edge> vertical = edgesWhere(shape, [&](const BRepAdaptor_Curve& c) {
        if (c.GetType() != GeomAbs_Line || std::abs(c.Line().Direction().Z()) < 0.999) {
            return false;
        }
        const gp_Pnt m = middleOf(c);
        return std::any_of(corners.begin(), corners.end(), [&](const auto& xy) {
            return std::abs(m.X() - xy.first) < 1e-6 && std::abs(m.Y() - xy.second) < 1e-6;
        });
    });
    startEdgeFeature(doc::FeatureType::Fillet);
    auto* fillet = dynamic_cast<EdgeFeatureCommand*>(m_command.get());
    if (!fillet) {
        return;
    }
    for (const TopoDS_Edge& e : vertical) {
        fillet->pickEdge(bodyId, e);
    }
    fillet->setSize(2.0);
    spdlog::info("demo part-fillet: {} edges picked", fillet->edgeCount());
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo part-fillet: fillet refused");
        finishCommand(false, true);
        return;
    }
    // Both ends of the two holes, where they meet the front and back faces.
    const TopoDS_Shape filleted = d->model().bodies.front().shape;
    const std::vector<TopoDS_Edge> rims = edgesWhere(filleted, [](const BRepAdaptor_Curve& c) {
        if (c.GetType() != GeomAbs_Circle) {
            return false;
        }
        const double z = c.Circle().Location().Z();
        const double r = c.Circle().Radius();
        return (std::abs(r - 2.5) < 1e-6 || std::abs(r - 3.0) < 1e-6) && // the two holes, not fillet arcs
               (std::abs(z) < 1e-6 || std::abs(z - 20.0) < 1e-6);
    });
    startEdgeFeature(doc::FeatureType::Chamfer);
    if (auto* chamfer = dynamic_cast<EdgeFeatureCommand*>(m_command.get())) {
        for (const TopoDS_Edge& e : rims) {
            chamfer->pickEdge(bodyId, e);
        }
        chamfer->setSize(0.6);
        spdlog::info("demo part-fillet: {} hole rims picked", chamfer->edgeCount());
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo part-fillet: chamfer refused");
        finishCommand(false, true);
        return;
    }
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
    for (const doc::Feature& f : d->model().features) {
        spdlog::info("demo part-fillet: {} {} {}", d->model().featureName(f).toStdString(), static_cast<int>(f.state),
                     f.message.toStdString());
    }
    GProp_GProps props;
    BRepGProp::VolumeProperties(d->model().bodies.front().shape, props);
    spdlog::info("demo part-fillet: volume {:.2f}", props.Mass());
    if (!m_smokeOut.isEmpty()) {
        spdlog::info("demo part-fillet: saved {}", saveDocument(m_activeView, false));
    }
}

void MainWindow::runRevolveDemo(bool stopInPanel, bool twoWays) {
    // A flanged shaft: half profile on the Front plane about a centerline on X, revolved, then the
    // shaft end chamfered and the shoulder filleted.
    startSketchOn(referencePlane(0), referencePlaneName(0));
    SketchEditor* e = sketchEditor();
    if (!e) {
        return;
    }
    using Tool = SketchEditor::Tool;
    e->setTool(Tool::Centerline);
    e->clickAt(-5, 0);
    e->clickAt(75, 0);
    e->setTool(Tool::Line);
    for (const auto& [u, v] : std::initializer_list<std::pair<double, double>>{
             {0, 0}, {70, 0}, {70, 6}, {50, 6}, {50, 10}, {12, 10}, {12, 22}, {4, 22}, {4, 10}, {0, 10}, {0, 0}}) {
        e->clickAt(u, v);
    }
    e->setTool(Tool::Select);
    startRevolve(false);
    auto* revolve = dynamic_cast<RevolveCommand*>(m_command.get());
    if (!revolve) {
        spdlog::error("demo revolve: no revolve command");
        return;
    }
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
    if (twoWays) {
        revolve->setAngle(120.0);
        revolve->setDirection2(true, 60.0); // 120 one way from the sketch, 60 the other
    }
    if (stopInPanel) {
        if (!twoWays) {
            revolve->setAngle(270.0); // shows the swept shape opened up
        }
        return;
    }
    finishCommand(true);
    doc::Document* d = activeDocument();
    if (m_command || !d || d->model().bodies.empty()) {
        spdlog::error("demo revolve: revolve refused");
        finishCommand(false, true);
        return;
    }
    const QUuid bodyId = d->model().bodies.front().id;
    auto circleAt = [](double x, double r) {
        return [x, r](const BRepAdaptor_Curve& c) {
            return c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Location().X() - x) < 1e-6 &&
                   std::abs(c.Circle().Radius() - r) < 1e-6;
        };
    };
    startEdgeFeature(doc::FeatureType::Chamfer);
    if (auto* chamfer = dynamic_cast<EdgeFeatureCommand*>(m_command.get())) {
        for (const TopoDS_Edge& edge : edgesWhere(d->model().bodies.front().shape, circleAt(70, 6))) {
            chamfer->pickEdge(bodyId, edge);
        }
        chamfer->setSize(1.0);
    }
    finishCommand(true);
    startEdgeFeature(doc::FeatureType::Fillet);
    if (auto* fillet = dynamic_cast<EdgeFeatureCommand*>(m_command.get())) {
        const TopoDS_Shape shape = d->model().bodies.front().shape;
        for (const auto& [x, r] : std::initializer_list<std::pair<double, double>>{{50, 6}, {12, 10}, {4, 22}, {12, 22}}) {
            for (const TopoDS_Edge& edge : edgesWhere(shape, circleAt(x, r))) {
                fillet->pickEdge(bodyId, edge);
            }
        }
        fillet->setSize(1.0);
        spdlog::info("demo revolve: {} edges to fillet", fillet->edgeCount());
    }
    finishCommand(true);
    if (m_command) {
        spdlog::error("demo revolve: {} refused", m_command->id().toStdString());
        finishCommand(false, true);
    }
    if (m_activeView) {
        m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    }
    for (const doc::Feature& f : d->model().features) {
        spdlog::info("demo revolve: {} {} {}", d->model().featureName(f).toStdString(), static_cast<int>(f.state),
                     f.message.toStdString());
    }
    GProp_GProps props;
    BRepGProp::VolumeProperties(d->model().bodies.front().shape, props);
    spdlog::info("demo revolve: volume {:.2f}", props.Mass());
}

void MainWindow::runSmokeTest(const QString& pngPath, const QString& requested) {
    const auto demo = requested == QLatin1String("sheet-canvas") ? QStringLiteral("drawing-sheet-canvas") : requested;
    m_smokeOut = pngPath;
    startTesting();
    auto finished = std::make_shared<bool>(false);
    auto finish = [this, pngPath, demo, finished] {
        if (*finished) {
            return;
        }
        *finished = true;
        QTimer::singleShot(400, this, [this, pngPath, demo] {
            const bool fresh = demo.startsWith(QLatin1String("sketch")) || demo.startsWith(QLatin1String("part")) ||
                               demo.startsWith(QLatin1String("revolve")) || demo.startsWith(QLatin1String("recover")) ||
                               demo.startsWith(QLatin1String("sweep")) || demo.startsWith(QLatin1String("loft")) ||
                               demo.startsWith(QLatin1String("assembly")) || demo.startsWith(QLatin1String("drawing")) ||
                               demo.startsWith(QLatin1String("python")) || demo.startsWith(QLatin1String("save")) ||
                               demo.startsWith(QLatin1String("assistant")) || demo.startsWith(QLatin1String("connection")) ||
                               demo.startsWith(QLatin1String("find-pins"));
            const bool assembly = demo.startsWith(QLatin1String("assembly")) || demo.startsWith(QLatin1String("drawing-assembly"));
            if (assembly && !m_activeView) {
                openDemoAssembly(demo == QLatin1String("assembly-motion"));
            }
            if (fresh && !m_activeView) {
                newPart(); // sketch and part demos start from an empty part
            }
            const int settle = fresh ? 700 : 0;
            // A script can process events during a long rebuild. Start its capture timer when it returns.
            if (demo.startsWith(QLatin1String("python-accept-")) || demo.startsWith(QLatin1String("controller-")) ||
                demo == QLatin1String("harness-from-table") || demo.startsWith(QLatin1String("board-3d")) ||
                demo.startsWith(QLatin1String("hand-routing")) || demo.startsWith(QLatin1String("board-marks")) ||
                demo.startsWith(QLatin1String("moving-cable")) || demo.startsWith(QLatin1String("harness-arrange")) ||
                demo.startsWith(QLatin1String("outline-and-housing")) || demo.startsWith(QLatin1String("cross-selection")) || demo.startsWith(QLatin1String("board-connectors")) ||
                demo.startsWith(QLatin1String("layout-files"))) {
                runDemo(demo);
            } else {
                QTimer::singleShot(settle, this, [this, demo] { runDemo(demo); });
            }
            // Drawing demos click on the sheet once it is shown.
            const int work = demo == QLatin1String("part-primitives") ? 5000
                           : demo.startsWith(QLatin1String("drawing")) || demo.startsWith(QLatin1String("assistant")) ||
                                     demo.startsWith(QLatin1String("board-canvas-beside")) || demo == QLatin1String("schematic-place-many") ||
                                     demo.startsWith(QLatin1String("layout-view")) || demo.startsWith(QLatin1String("board-outline")) || demo.startsWith(QLatin1String("copper-areas")) || demo.startsWith(QLatin1String("board-3d")) ||
                                     demo.startsWith(QLatin1String("parts-list")) || demo.startsWith(QLatin1String("number-parts")) || demo.startsWith(QLatin1String("cross-selection")) ||
                                     demo == QLatin1String("home-ai-send") ? 3000
                                                                                                            : 900;
            QTimer::singleShot(settle + work, this, [this, pngPath] {
                QWidget* popup = QApplication::activePopupWidget();
                QWidget* target = popup ? popup : QApplication::activeModalWidget() ? QApplication::activeModalWidget() : this;
                for (QDialog* open : findChildren<QDialog*>(Qt::FindDirectChildrenOnly)) { // one that lets the window go on working
                    if (target == this && open->isVisible() && open->isWindow()) {
                        target = open;
                    }
                }
                const QImage image = grab().toImage();
                bool ok = !image.isNull() && image.save(pngPath);
                if (target != this) {
                    // A dialog demo: save the dialog next to the window shot.
                    const QString dialogPng = QString(pngPath).replace(QLatin1String(".png"), QLatin1String("-dialog.png"));
                    ok = target->grab().save(dialogPng) && ok;
                }
                spdlog::info("smoke test screenshot {} -> {}", pngPath.toStdString(), ok ? "saved" : "FAILED");
                QApplication::exit(ok ? 0 : 2);
            });
        });
    };
    auto check = [this, finish] {
        if (m_importsBusy == 0 && (m_documents->count() == 0 || m_firstFrame)) {
            finish();
        }
    };
    connect(this, &MainWindow::ready, this, check);
    connect(this, &MainWindow::importFinished, this, check);
    QTimer::singleShot(2000, this, check); // Home screen: nothing to wait for
    QTimer::singleShot(60000, this, [] {
        spdlog::error("smoke test timed out");
        spdlog::default_logger()->flush();
        std::_Exit(3); // a dialog of Windows may be open, which would not let the event loop end
    });
}

} // namespace bl::ui
