#pragma once

#include "kernel/Export.h"
#include "kernel/Import.h"
#include "kernel/Thumbnail.h"
#include "mcp/Picture.h"
#include "mcp/Server.h"
#include "python/Interpreter.h"
#include "render/OcctViewer.h"
#include "ui/DocumentView.h"
#include "ui/InteractiveCommand.h"
#include "ui/SketchEditor.h"
#include "ui/Theme.h"

#include <QColor>
#include <QDateTime>
#include <QDeadlineTimer>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QPointer>
#include <QSet>

#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <thread>
#include <vector>

class QDialog;
class QDockWidget;
class QLabel;
class QLineEdit;
class QMenu;
class QMessageBox;
class QNetworkAccessManager;
class QShortcut;
class QStackedWidget;
class QTabWidget;
class QFileSystemWatcher;
class QTimer;
class QToolButton;

namespace bl {
struct Release;
}
namespace bl::doc {
class AutosaveSession;
class Document;
class DocumentBase;
struct DocumentType;
struct Feature;
}
namespace bl::kernel {
struct StepAssembly;
}

namespace bl::assembly {
class AssemblyDocument;
class PartCache;
struct Component;
struct ComponentPattern;
struct Mate;
}
namespace bl::board {
class BoardDocument;
struct KeepOut;
struct MountedPart;
}
namespace bl::drawing {
class DrawingDocument;
enum class Orientation;
struct DrawingModel;
struct Sheet;
struct SheetSet;
}

namespace bl::ui {

class AssemblyTreePanel;
class AssistantLink;
class AssistantPanel;
class Callout;
class CommandRegistry;
class CommandBar;
class DocumentView;
class BoardTreePanel;
class LayoutView;
class DrawingTreePanel;
class FeatureTreePanel;
class HelpWindow;
class HomePage;
class PropertyPanel;
class PythonConsole;
class ResourcePane;
class TutorialPanel;
struct NewDrawingChoice;
struct SheetHit;
struct Tutorial;

// Main application window with the familiar CAD layout (PLAN.md 7.1): one tab per open document,
// the Home screen when none is open, Feature Tree / Property Panel on the left.
class MainWindow : public QMainWindow, public CommandHost {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* parent = nullptr);
    ~MainWindow() override;

    CommandRegistry& commands() { return *m_registry; }

    struct DocumentUi {
        DocumentView::Factory view;
        std::function<void(DocumentView*, const QString&)> opened;
        std::function<void(DocumentView*, const QString&)> saved;
        std::function<QString(DocumentView*)> suggestedFolder;
    };
    void registerDocumentView(const doc::DocumentType& type, DocumentUi ui);

    // Opens a part, an assembly, a drawing, or a STEP file as a new part document (imported on a worker thread).
    void openFile(const QString& path);
    void openFiles(const QStringList& paths);
    // Adds the bodies of a STEP file to the active part (undoable).
    void insertFile(const QString& path);
    doc::Document* newPart();
    assembly::AssemblyDocument* newAssembly();
    // The active assembly; null when a part (or nothing) is active.
    assembly::AssemblyDocument* activeAssembly();
    // The active drawing; null when something else is active.
    drawing::DrawingDocument* activeDrawing();
    // Circuit boards (ui/board/BoardWindow.cpp). The active one; null when something else is active.
    board::BoardDocument* activeBoard();
    board::BoardDocument* newBoard();
    // Starts autosaving modified documents and, if an earlier session crashed, offers to recover
    // its documents (`ask` false: recovers them without asking, for the smoke test).
    void startAutosave(bool ask = true);
    // Looks for a new version if the user wants that and it is time again.
    void checkForUpdatesDaily();
    // Says that BrokenLiquid crashed last time and where the reports are.
    void offerCrashReports(const std::vector<std::filesystem::path>& reports);
    // An exception that reached the event loop: the app goes on, the user is told.
    void reportException(const QString& what);
    // Report a Problem; with `openIssuePage` false (the smoke test) nothing is opened outside.
    QDialog* reportProblem(bool openIssuePage = true);
    // Looks for plugins (again) and puts their commands into Tools > Plugins.
    void loadPlugins();
    void exportUrdf(const assembly::AssemblyDocument& a, const QString& path);
    // Asks to allow m_plugins[index] to run, as it is now (to show with open()).
    QMessageBox* askToAllowPlugin(size_t index);

    // Test hook: once the first frame and any pending import are done, optionally run a demo
    // ("measure", "section"), save a screenshot of the window to `pngPath` and quit with exit
    // code 0 (2 on failure).
    void runSmokeTest(const QString& pngPath, const QString& demo = {});
    // The --bench mode (PLAN.md 11.3, MainWindowBench.cpp): once shown, measures startup, memory,
    // viewport frame rate and feature previews, writes them to `jsonPath` as benchmark results and
    // quits (exit code 0; 2 if the file cannot be written). `splashSeconds`: when the splash first
    // painted, from launch (0: no splash).
    void runBenchmark(const QString& jsonPath, double splashSeconds);
    // Random commands, clicks and keys for `steps` steps, then exit (scripts/monkey.ps1).
    void runMonkey(unsigned seed, int steps = 600);

    // What an assistant asks for through the MCP server (AssistantLink, PLAN.md 6.13): Python, run as
    // a script is (one undo step for each document it changes; Esc stops it), and a picture of the
    // active document.
    // `showConsole`: the console opens to show the code; the Assistant panel shows it itself.
    mcp::Reply runForAssistant(const QString& code, bool showConsole = true);
    mcp::Reply pictureForAssistant(const mcp::Shot& shot);

    // CommandHost
    PropertyPanel& panel() override { return *m_panel; }
    DocumentView* activeView() override { return m_activeView ? m_activeView->shown() : nullptr; }
    doc::Document* activeDocument() override;
    Units units() const override;
    void showStatus(const QString& text, int ms = 4000) override;
    // The same, and beside the button that was pressed: why its command cannot start.
    void refuse(const QString& text, int ms = 6000);
    void setStateText(const QString& text) override;

signals:
    void ready(); // first frame rendered (or Home screen shown)
    void importFinished(bool ok);

protected:
    bool event(QEvent* event) override;
    void closeEvent(QCloseEvent* event) override;
    bool nativeEvent(const QByteArray& type, void* message, qintptr* result) override;
    void dragEnterEvent(QDragEnterEvent* event) override;
    void dropEvent(QDropEvent* event) override;

private:
    void registerCommands();
    void registerSymbolEditor();
    void openSymbolEditor(const QString& demo = {});
    void offerSymbolEditor();
    bool mayCloseSymbolEditors(); // asks about what is not saved
    // At the pointer (MainWindowContext.cpp)
    void registerContextCommands();
    void loadShortcuts();
    void saveShortcuts();
    QString repeatable() const; // the last command worth starting again; empty: none
    const doc::Feature* pickedFeature(); // what made the first selected face
    QStringList contextCommands();       // for the selection, the likeliest first
    void updateContextToolbar();
    void showContextToolbar(const QPoint& pos); // in the graphics area
    void showQuickBar(const QPoint& global);
    void showOrientations(const QPoint& global);
    void showViewMenu(const QPoint& global, const QPointF& pos);
    void runContextDemo(const QString& demo);
    void buildMenus();
    void buildQuickAccess();
    void buildCommandBar();
    void buildDocks();
    void buildCentral();
    void buildStatusBar();
    void setTheme(ThemeKind kind);

    // Documents
    DocumentView* addDocument(std::unique_ptr<doc::DocumentBase> document);
    bool closeDocument(int index);
    void removeDocument(DocumentView* view); // without asking
    void refreshCommandSearch();
    void setActiveView(DocumentView* view);
    void updateDocumentState();
    void updateTabText(DocumentView* view);
    void importAsync(const QString& path, bool insert);
    void finishImport(const kernel::ImportResult& result, const QString& path, bool insert);
    void addRecentFile(const QString& path);
    void rememberFolder(const QString& file); // where file dialogs start next time
    std::vector<DocumentView*> views() const;

    // Interactive commands (Property Panel + Confirm Corner)
    void startCommand(std::unique_ptr<InteractiveCommand> command);
    // `force`: no "discard changes?" question (the document is closing anyway).
    void finishCommand(bool accept, bool force = false);
    void toggleSection();

    // Sketches
    SketchEditor* sketchEditor() const;
    void startSketch();
    void startSketchOn(const gp_Ax3& plane, const QString& planeName,
                       const std::optional<kernel::FaceRef>& face = std::nullopt, const QUuid& onPlane = {});
    void editSketch(const QUuid& id);
    bool nameIsFree(const QUuid& id, const QString& name); // for a sketch or feature
    void renameSketch(const QUuid& id, const QString& name);
    void setSketchVisible(const QUuid& id, bool visible);
    void deleteSketch(const QUuid& id);
    // Part features (Phase 3)
    void startExtrude(bool cut);
    void startRevolve(bool cut);
    void startEdgeFeature(doc::FeatureType type); // Fillet or Chamfer
    void startShell();
    void startDraft();
    void startPlane();
    void startMirror();
    void startBodyFeature(doc::FeatureType type); // Combine or Move/Copy Body
    void startPattern(doc::PatternType type);
    void startHole();
    void startSweepLoft(doc::FeatureType type, bool cut);
    // Whether a feature that works on bodies (fillet, shell, ...) can start: a part with a body is
    // open. Leaves an open sketch first; says why not in the status bar.
    bool readyForBodyFeature();
    // The sketch a new extrude/revolve should use: the open sketch (which is closed), the one
    // selected in the Feature Tree, or the newest unused one. Null (with a status message) if none.
    QUuid sketchForFeature();
    void editFeature(const QUuid& id);
    void renameFeature(const QUuid& id, const QString& name);
    void suppressFeature(const QUuid& id, bool suppressed);
    void deleteFeature(const QUuid& id);
    void setRollback(int index);
    // Native files
    DocumentView* viewOfFile(const QString& path, const DocumentView* except = nullptr) const; // the tab it is open in
    bool saveDocument(DocumentView* view, bool saveAs);
    bool confirmClose(DocumentView* view); // asks to save changes; false: cancelled
    bool hasUnsavedWork(const DocumentView* view) const; // an open sketch's included
    // Whether the document may be saved there: not over one that is open in another tab, and over a
    // file that changed since it was opened only if the user says so.
    bool mayWrite(const DocumentView* view, const QString& path);
    // Files changed on disk by someone else (a script, another program): a tab with nothing unsaved
    // reads its file again, one with unsaved changes asks first, once for each change. Checked when
    // the window comes back to the front, when an open file is written and when it is opened again.
    void checkFilesOnDisk(DocumentView* only = nullptr);
    // For scripts: reads the tab's file again if it changed on disk; false with `error` when the tab
    // has unsaved changes as well.
    bool reopenView(DocumentView* view, QString* error);
    bool reloadView(DocumentView* view, QString* error);
    void watchFiles(); // the files of the open tabs
    void closePristine(); // the empty part from the start, when something else is opened
    // The box outside the graphics area with typing not yet confirmed (a panel's field, the console).
    QWidget* typingIn() const;
    // Enter or Esc about to reach the running command while such a box has the focus: the box gets it.
    bool typingKey(QObject* to, QEvent* event);
    void openNative(const QString& path);
    QString nextTitle(const doc::DocumentType& type);
    void partOpened(DocumentView* view, const QString& path);
    void openOutline(const QString& path); // a new part with the DXF or SVG file as a sketch on the Front plane
    static Units newDocumentUnits(); // from the Options
    // Assemblies (MainWindowAssembly.cpp)
    void assemblyOpened(DocumentView* view, const QString& path);
    void assemblySaved(DocumentView* view, const QString& path);
    void startMate(const QUuid& editing = {});
    void startComponentPattern(int kind, const QUuid& editing = {}); // assembly::ComponentPattern::Kind
    void startStandardPart();
    void startExplode(const QUuid& editing = {});
    void setExploded(const QUuid& view); // null: collapse
    void toggleExploded();               // collapse, or show the last exploded view (or make one)
    void startMoveComponent(bool rotate);
    void startInterference();
    void startMotion();
    void showBom();
    void showAssemblyMass();
    // A STEP file that is an assembly: asks whether to open it as one, and does. Returns true when
    // the import is dealt with (opened as an assembly, or cancelled).
    bool offerStepAssembly(const kernel::ImportResult& result, const QString& path);
    // Saves the STEP assembly's parts in the new folder `folder`, with an assembly of them, and opens that.
    bool openStepAssembly(const kernel::StepAssembly& step, const QString& path, const QString& folder, QString* error);
    void insertComponent(const QString& path = {});
    void openComponentPart(const QUuid& component);
    void editComponent(QUuid id, bool create);
    void externalReferences();
    // Runs `change` on each of `ids` in the active assembly as one undoable step.
    void editComponents(const QString& label, const QList<QUuid>& ids,
                        const std::function<void(assembly::Component&)>& change);
    // Hides (true) or shows (false) components, copies of patterns among them, as one undoable step.
    void showComponents(const QString& label, const std::map<QUuid, bool>& hidden);
    void deleteComponents(const QList<QUuid>& ids);
    void editMates(const QString& label, const QList<QUuid>& ids, const std::function<void(assembly::Mate&)>& change);
    void editPattern(const QString& label, const QUuid& id, const std::function<void(assembly::ComponentPattern&)>& change);
    void deleteMates(const QList<QUuid>& ids);
    // A part file was saved: open assemblies that use it show the new version.
    void reloadAssembliesUsing(const QString& partPath);
    void showAssemblyIssues();
    void connectAssemblyTree();
    // Drawings (MainWindowDrawing.cpp)
    void registerDrawingCommands();
    void connectDrawingTree();
    void placeModelView(drawing::Orientation orientation, bool dragged = false);
    void connectSheets(DocumentView* view);
    // Asks what the drawing is of and how it starts; `file`: the model to suggest.
    void newDrawing(const QString& file = {});
    drawing::DrawingDocument* createDrawing(const NewDrawingChoice& choice);
    void makeDrawing(); // of the active part or assembly, which is saved first
    void drawingOpened(DocumentView* view, const QString& path);
    static QString drawingFolder(DocumentView* view);
    void saveDrawingTemplate();
    void exportDrawing(const QString& format = {}); // "pdf", "svg", "dxf", "png"; empty: as chosen last
    void printDrawing();
    // Runs `change` on the sheet shown as one undoable step.
    bool editSheet(const QString& label, const std::function<bool(drawing::DrawingModel&, drawing::Sheet&)>& change);
    void editSheetItem(const QUuid& id); // a view or annotation
    void deleteSheetItems(const QList<QUuid>& ids);
    void showSheetMenu(const QPoint& global, const SheetHit& hit);
    void showSheetTabMenu(const QPoint& global, int sheet);
    void editSheetProperties(int sheet = -1); // -1: the one shown
    void addSheet();
    void deleteSheet(int sheet);
    void editTitleBlock();
    void updateViews();
    void showDrawingIssues();
    void openViewModel(const QUuid& view);
    void runDrawingDemo(const QString& demo);
    void registerElectrical();
    void registerRouteCuts();
    void updateRouteCuts();
    void editRouteCuts();
    void registerRouteCable();
    void showHarnessPanel();
    void startRouteCable(QUuid edit = {});
    void runRouteCableDemo(bool bare);
    void runConnectionTableDemo(bool previewImport);
    void registerWiringCheck(); // these are in electrical/WiringCheckWindow.cpp
    void updateWiringCheck();
    void runWiringCheckDemo(const QString& demo);
    void showElectrical();
    bool offersConnectors(); // the preview is on, or the document has a connector
    void setElectricalUnits(const Units& units);
    int m_electricalTab = -1;
    QWidget* m_wiringTree = nullptr;

    void makeBoardTree();
    void addBoardPage();
    void registerSchematic(); // these are in board/SchematicWindow.cpp; called by registerCommands
    void connectBoard(DocumentView* view);
    void updateBoardCommands();
    void boardSelectionChanged();
    void placeComponent();
    void editOnBoard(const QUuid& id); // a component, its symbol or one of its texts
    void editBoardPage(int page = -1); // -1: the one shown
    void editBoardTitle();
    void copyFromBoard(bool cut);
    void pasteOnBoard();
    void exportPages(); // these are in board/OutputWindow.cpp
    void writeBoardPages(const drawing::SheetSet& sheets, const QString& path); // in the background, with a way to stop it
    void printPages();
    void runOutputDemo(const QString& demo);
    void turnOnBoard(bool mirror);
    void eraseOnBoard();
    void deleteBoardPage(const QUuid& page);
    void renameBoardPage(const QUuid& page, const QString& name);
    void showBoardMenu(const QPoint& global);
    void showBoardTabMenu(const QPoint& global, int page);
    void runSchematicDemo(const QString& demo);
    void registerParts(); // these are in board/PartsWindow.cpp
    void updatePartsCommands();
    void showPartsList(const QSet<QUuid>& components = {}); // with these selected
    void numberParts();
    void placeNextPiece(QUuid component = {}, int unit = 0); // null: of what is selected, or else a list to choose from
    void swapPieces();
    void runPartsDemo(const QString& demo);
    void checkPartsWindow();
    void registerNets(); // these are in board/NetWindow.cpp
    void updateNetCommands();
    void renameSelectedNet();
    bool editNetName(const QUuid& item, QUuid net = {});
    void runNetDemo(const QString& demo);
    void registerCircuitCheck(); // these are in board/CheckWindow.cpp
    void connectCircuitCheck(DocumentView* view);
    void updateCircuitCheck();
    void runCheckDemo(const QString& demo);
    enum class BoardPlace { Circuit, Layout, Solid, List };
    void registerChosen(); // these are in board/ChosenWindow.cpp
    void updateChosenCommands();
    void addGoTo(QMenu& menu);
    void goToChosen(BoardPlace place);
    std::optional<board::MountedPart> mountedPick() const; // the one part of a board that is picked in a part or an assembly
    void followMounted();     // its board, if that is open, shows it too
    void showChosenInTree();
    void runChosenDemo(const QString& demo);
    void registerFileCheck(); // these are in board/FilesWindow.cpp
    void connectFileCheck(DocumentView* view);
    void checkBoardFiles(const QStringList& paths);
    void runFilesDemo(const QString& demo);
    LayoutView* activeLayout(); // these are in board/LayoutWindow.cpp. Null: no layout is shown
    void registerLayout();
    void connectLayout(DocumentView* view);
    void updateLayoutCommands();
    void registerSolid(); // these are in board/SolidWindow.cpp
    void showSolid(DocumentView* view); // the board of this one in 3D
    void updateSolidCommands();
    void chooseBoardConnectors();
    void solidSelectionChanged();
    QUuid pickedOnSolid() const; // a component
    void layoutSelectionChanged();
    void startLayoutTool(bool measure); // or place the origin
    void showLayoutMenu(const QPoint& global);
    void registerCopper(); // these are in board/CopperWindow.cpp
    void updateCopperCommands();
    void addCopperTo(QMenu& menu);
    bool eraseOnLayout(); // false: no layout is shown
    void runCopperDemo(const QString& demo);
    void registerRouting(); // these are in board/RouteWindow.cpp
    void updateRouteCommands();
    void addRoutingTo(QMenu& menu);
    void deleteTracks(bool whole);
    void runRouteDemo(const QString& demo);
    void runMarkDemo(const QString& demo);
    void runHarnessDemo(const QString& demo);
    void registerUpdate(); // these are in board/UpdateWindow.cpp
    void updateFromSchematic(bool onlyLook = false);
    void updateLayoutState();
    void runUpdateDemo(const QString& demo);
    void runSolidDemo(const QString& demo);
    void runConnectorsDemo(const QString& demo);
    void runLayoutDemo(const QString& demo);
    void registerOutline(); // these are in board/OutlineWindow.cpp
    void updateOutlineCommands();
    void connectOutlineTree();
    void addOutlineMenu(QMenu& menu);
    void newOutline();
    void editForm(const QUuid& id); // the sketch of the outline or of a keep-out, also by one of its holes
    void newKeepOut(bool height); // or a limit for the height of parts
    void sketchForm(doc::SketchFeature sketch, bool isNew, std::optional<board::KeepOut> keepOut);
    QSet<QUuid> selectedForm(); // what is selected of the outline and the keep-outs
    bool autosaveForm(const DocumentView* view, const SketchEditor& editor, QString* error);
    void runOutlineDemo(const QString& demo);
    void offerPreviews(); // or not, as chosen in Options
    void runBoardDemo();
    void openGerberFiles(const QStringList& paths, bool demo = false);
    void runPartPickerDemo(const QString& search);
    void registerBoardImport();
    void registerRouteBranches();
    void updateRouteBranches();
    QUuid chooseRoute(const QString& title, QUuid edit = {});
    void editRouteBranches(QUuid edit = {});
    void routeAlongPaths();
    void housingFeature(bool bosses, QUuid edit = {});
    void updateBoardImport();
    void boardFromFile(bool insert);
    void reloadBoard();
    void runInsertBoardDemo();
    void controllerExample(const QString& format = {});
    void outlineInPlaceExample(const QString& what);
    void boardExchange(const QString& action);
    void runBoardAreasDemo();
    QFileSystemWatcher* m_boardFiles = nullptr;
    void runPackageDemo(); // the 3D bodies of all kinds of packages, on their pads
    void runBoardCanvasDemo(const QString& demo);
    void runScriptDemo(const QString& demo);
    void runAssistantDemo(); // an assistant's client on a thread, through AssistantLink
    void runSheetDemo(const QString& demo, drawing::DrawingDocument& document);
    void runDrawingIssuesDemo(drawing::DrawingDocument& document);
    // Help (MainWindowHelp.cpp)
    void registerHelpCommands();
    void showHelp(const QString& page);
    QStringList brokenHelpLinks() const;
    void runHelpDemo(const QString& demo);
    void followCommandLink(const QString& id); // [Extrude](command:features.extrude) in a help text
    // Tutorials (MainWindowLearn.cpp)
    void registerLearnCommands();
    void startTutorial(Tutorial tutorial);
    void startPartTutorial();
    void startAssemblyTutorial();
    void startDrawingTutorial();
    QString tutorialFolder() const;   // the parts the tutorials work on
    void runLearnDemo(const QString& demo); // "learn-part": the whole tutorial, done as it says
    void checkForUpdates(bool asked);
    void showRelease(const Release& release, bool asked);
    // Downloads the release's installer, checks it, and closes the window to let it install (PLAN.md 10.5).
    void installUpdate(const Release& release);
    void startInstaller(); // as the window closes
    // Scripts (MainWindowScripts.cpp)
    class ScriptHost;
    struct ScriptHostDeleter {
        void operator()(ScriptHost* host) const;
    };
    void registerScriptCommands();
    void buildConsoleDock();
    PythonConsole& console();
    void showConsole(bool visible);
    bool preparePython(); // starts it; false after saying why not
    // Runs something in Python, in `folder`: all it changes in a document becomes one undo step.
    void runPython(const QString& label, const QString& folder, const std::function<void()>& run);
    bool runScript(const QString& path = {}); // asks which without a path; whether it ran to its end
    void holdForScript(DocumentView* view);
    void showScriptChanges();
    void keepAlive();
    void writeConsole(const QString& text, bool error); // what scripts print
    // Export (File > Export): visible bodies to STEP, STL, OBJ or glTF, on a worker thread.
    void exportDocument(bool finished = false);
    // Autosave
    void autosaveNow();
    void applyAutosaveInterval();
    void recoverDocuments(bool ask);
    void stopAutosave();
    bool sessionEnding(); // autosaves; whether the session can end without anything being lost
    void runPartDemo(bool stopAtCut = false); // stopAtCut: leave the Extrude Cut panel and preview open
    void runFilletDemo(bool stopInPanel);     // after the part demo: fillet and chamfer edges
    void runAnalysisDemo();
    void runSheetMetalDemo(bool flat = false);
    void runPlasticDemo();
    void runWeldDemo();
    void runPrimitiveDemo();
    void runCurveFillDemo();
    void runSurfaceDemo();
    void runSurfaceToolsDemo();
    void runThinDemo();
    void runSplitScaleDemo();
    void runFaceEditDemo();
    void runRibDomeDemo();
    void runJointDemo(bool stopInPanel);
    void runCurveDemo();
    void runThreadDemo();
    void runEmbossDemo();
    void runShellDemo(bool stopInPanel);      // after the part demo: hollow the bracket out
    void runDraftDemo(bool stopInPanel);      // after the part demo: draft the outer faces
    void runPlaneDemo(bool stopInPanel);      // after the part demo: a plane, a sketch on it, a boss
    void runRefPlanesDemo(bool stopInPanel);  // after the part demo: a plane of each kind, from picks
    void runUpToDemo(bool stopInPanel);       // after the part demo: a tapered cut up to the back face
    void runChamferAngleDemo(bool stopInPanel); // after the part demo: hole rims bevelled by angle and distance
    void runWholeFilletDemo(bool stopInPanel);  // after the part demo: a whole face and a whole feature rounded
    void runFaceFilletDemo(bool stopInPanel);   // after the part demo: where faces meet, the radius growing
    void runFeatureMirrorDemo(bool stopInPanel); // after the part demo: its hole mirrored, picked by its wall
    void runConnectionDemo(const QString& demo);
    void runCsysDemo(bool stopInPanel);       // after the part demo: a coordinate system on the hole
    void runAxisDemo(bool stopInPanel);       // after the part demo: an axis through the hole, a point on a corner
    void runBodyDemo(bool combine, bool stopInPanel); // after the part demo: copy the bracket, cut it out
    void runMirrorDemo(bool stopInPanel);     // after the part demo: mirror the bracket about a face
    void runPatternDemo(bool circular, bool stopInPanel); // after the part demo: pattern the hole / the bracket
    void runHoleDemo(bool stopInPanel, bool tapped = false);       // after the part demo: counterbored holes in the foot
    void runRevolveDemo(bool stopInPanel, bool twoWays = false); // a stepped shaft revolved from a half profile
    void runSweepDemo(bool stopInPanel);      // a bent rod: a circle swept along a line, arc, line
    void runLoftDemo(bool stopInPanel);       // a square lofted into a circle on a plane above it
    void updateSketchActions();

    // Edits through the active document (undoable)
    void renameBody(const QUuid& id, const QString& name);
    void setBodiesVisible(const QList<QUuid>& ids, bool visible);
    void recolorBodies(const QList<QUuid>& ids);
    // The Appearances pane: `color` (unset: none) on the selected faces, else the selected bodies,
    // else the whole part.
    void applyAppearance(const std::optional<QColor>& color);
    void showProperties(); // the active part's custom properties in the Resource Pane
    void deleteBodies(const QList<QUuid>& ids);
    void setDocumentUnits(const Units& units);

    void onViewerSelection();
    void updateSelectionStatus();
    void updateUnitsStatus();
    void showOptions(bool documentPage = false, bool assistantPage = false);
    void showAssistantPanel();
    void applyViewerSettings(DocumentView* view);
    void checkGeometry();
    static QString checkGeometryHtml(const doc::Document& d, int* bodies);
    void showMassProperties();
    QString massPropertiesHtml(const doc::Document& d, int* bodies = nullptr);
    void editMaterial();
    void setMaterial(const doc::Material& material);
    void editEquations();
    void showRebuildIssues();
    void showGlInfo();
    void showAbout();
    void showAssistantSetup(); // Help > Connect an AI Assistant
    void runDemo(const QString& demo);
    void openDemoAssembly(bool motion = false);
    void runAssemblyDemo(const QString& demo);   // on the open assembly: "assembly-mate", "assembly-move"
    void restoreLayout();
    void saveLayout();

    std::unique_ptr<CommandRegistry> m_registry;
    CommandBar* m_commandBar = nullptr;
    Callout* m_callout = nullptr;
    QDeadlineTimer m_said; // what showStatus() said stays until then
    FeatureTreePanel* m_tree = nullptr;
    AssemblyTreePanel* m_assemblyTree = nullptr;
    DrawingTreePanel* m_drawingTree = nullptr;
    BoardTreePanel* m_boardTree = nullptr;
    QStackedWidget* m_treeStack = nullptr; // the tree for the active document
    PropertyPanel* m_panel = nullptr;
    ResourcePane* m_resources = nullptr;
    HomePage* m_home = nullptr;
    QStackedWidget* m_central = nullptr;
    QTabWidget* m_documents = nullptr;
    QTabWidget* m_managerTabs = nullptr;
    QLineEdit* m_search = nullptr;
    QLabel* m_statusSelection = nullptr;
    QLabel* m_statusState = nullptr;
    QToolButton* m_statusLayout = nullptr; // "Layout: 3 differences": opens the update
    QToolButton* m_statusIssues = nullptr; // "2 errors": opens Rebuild Issues
    QToolButton* m_statusUnits = nullptr;
    std::vector<QShortcut*> m_commandKeys; // Enter / Esc / D while a command runs

    QPointer<DocumentView> m_activeView;
    std::vector<QMetaObject::Connection> m_activeConnections;
    std::unique_ptr<InteractiveCommand> m_command;
    bool m_finishingCommand = false; // in the command's accept/cancel: model changes are its own doing
    QString m_stateText;
    QString m_smokeOut; // smoke test screenshot path (demos save next to it)
    int m_featuresTab = -1;
    int m_sketchTab = -1;
    int m_assemblyTab = -1;
    int m_evaluateTab = -1;
    int m_boardTab = -1, m_layoutTab = -1, m_solidTab = -1; // of the circuit of a board, of its layout, and of it in 3D
    QStringList m_boardCommands; // that only somebody with a circuit board finds
    std::vector<int> m_drawingTabs;
    std::map<QString, int> m_documentCounts;
    std::map<QString, DocumentUi> m_documentUi;
    std::unique_ptr<assembly::PartCache> m_partCache; // built parts for all open assemblies and drawings
    QDockWidget* m_consoleDock = nullptr;
    QDockWidget* m_tutorialDock = nullptr; // from the first tutorial on
    TutorialPanel* m_tutorial = nullptr;
    QSet<QString> m_tutorialCommands; // used since the tutorial began
    void startTesting(); // deaf to the mouse and the keyboard from here on
    bool m_testing = false; // smoke test or benchmark: leaves the user's recent files and folders alone
    PythonConsole* m_console = nullptr;
    HelpWindow* m_help = nullptr;
    QNetworkAccessManager* m_network = nullptr; // made for the first update check
    QString m_updateInstaller;                  // downloaded and checked: runs when the window closes
    bool m_reportingException = false;
    std::unique_ptr<ScriptHost, ScriptHostDeleter> m_scriptHost;
    struct ScriptDocument {
        QPointer<DocumentView> view;
        size_t mark = 0;
    };
    std::vector<ScriptDocument> m_scriptDocuments; // while a script runs
    int m_scriptDepth = 0;
    bool m_consoleStaysHidden = false; // what is written does not open it
    QString m_scriptFolder; // the console's current folder
    AssistantLink* m_assistants = nullptr;
    AssistantPanel* m_assistantPanel = nullptr;
    std::thread m_assistantDemo;
    QElapsedTimer m_alive;
    QMenu* m_pluginMenu = nullptr;
    std::vector<python::Interpreter::Plugin> m_plugins;
    QStringList m_pluginCommands;
    int m_importsBusy = 0;
    int m_exportsBusy = 0;
    std::unique_ptr<doc::AutosaveSession> m_autosave;
    QTimer* m_autosaveTimer = nullptr;
    QTimer* m_contextTimer = nullptr; // the context toolbar follows a selection
    QFileSystemWatcher* m_watcher = nullptr;
    QTimer* m_diskTimer = nullptr;             // a file was written: look once the writing is over
    std::map<QUuid, QDateTime> m_diskAsked;    // the file times already asked about, by document
    mcp::Pictures m_pictures; // the assistant's
    bool m_checkingDisk = false;
    bool m_firstFrame = false;
};

} // namespace bl::ui
