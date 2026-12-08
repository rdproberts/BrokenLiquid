// The tutorials (PLAN.md 7.5): a first part, a first assembly and a first drawing. Each step looks at
// the documents to see whether it was done, so there are other ways to do it than the one described.

#include "ui/MainWindow.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/MateGeometry.h"
#include "bench/BenchAssemblies.h"
#include "core/Paths.h"
#include "core/Settings.h"
#include "doc/Document.h"
#include "drawing/DrawingDocument.h"
#include "ui/CommandRegistry.h"
#include "render/OcctViewer.h"
#include "ui/DocumentView.h"
#include "ui/DrawingDialogs.h"
#include "ui/EdgeFeatureCommand.h"
#include "ui/ExtrudeCommand.h"
#include "ui/InterferenceCommand.h"
#include "ui/MateCommand.h"
#include "ui/SketchEditor.h"
#include "ui/TutorialPanel.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <spdlog/spdlog.h>

#include <QApplication>
#include <QDir>
#include <QDockWidget>
#include <QFileInfo>
#include <QMessageBox>
#include <QMouseEvent>
#include <QStandardPaths>
#include <QTimer>

#include <algorithm>
#include <cmath>

namespace bl::ui {
namespace {

int countOf(const doc::Document* d, const std::function<bool(const doc::Feature&)>& wanted) {
    if (!d) {
        return 0;
    }
    const auto& features = d->model().features;
    return static_cast<int>(std::count_if(features.begin(), features.end(), [&wanted](const doc::Feature& f) {
        return f.state != doc::FeatureState::Error && wanted(f);
    }));
}

bool isBoss(const doc::Feature& f) { return f.type == doc::FeatureType::Extrude && !f.extrude.cut; }
bool isCut(const doc::Feature& f) { return f.type == doc::FeatureType::Extrude && f.extrude.cut; }
bool isRound(const doc::Feature& f) { return f.type == doc::FeatureType::Fillet; }

int matesOf(const assembly::AssemblyDocument* a, const std::function<bool(const assembly::Mate&)>& wanted) {
    return a ? static_cast<int>(std::count_if(a->model().mates.begin(), a->model().mates.end(), wanted)) : 0;
}

} // namespace

void MainWindow::registerLearnCommands() {
    const auto command = [this](const char* id, const QString& label, const QString& tip, std::function<void()> fn) {
        CommandSpec s;
        s.id = QString::fromLatin1(id);
        s.label = label;
        s.icon = QStringLiteral("learn");
        s.tooltip = tip;
        m_registry->add(s, std::move(fn));
    };
    command("learn.part", tr("Tutorial: First Part"), tr("A plate with round corners and a hole, in ten minutes"), [this] { startPartTutorial(); });
    command("learn.assembly", tr("Tutorial: First Assembly"), tr("Put a pin into a plate"), [this] { startAssemblyTutorial(); });
    command("learn.drawing", tr("Tutorial: First Drawing"), tr("A drawing of a part, as a PDF"), [this] { startDrawingTutorial(); });
    connect(m_registry.get(), &CommandRegistry::commandTriggered, this, [this](const QString& id) {
        if (m_tutorial && m_tutorial->isVisible()) {
            m_tutorialCommands.insert(id);
        }
    });
}

void MainWindow::startTutorial(Tutorial tutorial) {
    if (!m_tutorialDock) {
        m_tutorialDock = new QDockWidget(tr("Tutorial"), this);
        m_tutorialDock->setObjectName(QStringLiteral("TutorialDock"));
        m_tutorialDock->setTitleBarWidget(new QWidget(m_tutorialDock)); // the panel has its own
        m_tutorial = new TutorialPanel(m_tutorialDock);
        m_tutorialDock->setWidget(m_tutorial);
        addDockWidget(Qt::RightDockWidgetArea, m_tutorialDock);
        if (auto* resources = findChild<QDockWidget*>(QStringLiteral("ResourceDock"))) { // below it
            splitDockWidget(m_tutorialDock, resources, Qt::Vertical);
            resizeDocks({m_tutorialDock, resources}, {460, std::max(120, height() - 660)}, Qt::Vertical);
        }
        connect(m_tutorial, &TutorialPanel::closeRequested, m_tutorialDock, &QDockWidget::hide);
        connect(m_tutorial, &TutorialPanel::commandRequested, this, &MainWindow::followCommandLink);
        connect(m_tutorial, &TutorialPanel::finished, this, [](const QString& id) {
            auto done = Settings::global().get<std::vector<std::string>>("learn.done", {});
            if (std::find(done.begin(), done.end(), id.toStdString()) == done.end()) {
                done.push_back(id.toStdString());
                Settings::global().set("learn.done", done);
            }
        });
        // Much of what a step waits for has no signal of its own (what is in an open sketch).
        auto* look = new QTimer(m_tutorialDock);
        look->setInterval(400);
        connect(look, &QTimer::timeout, m_tutorial, &TutorialPanel::check);
        connect(m_tutorialDock, &QDockWidget::visibilityChanged, look, [look](bool visible) { visible ? look->start() : look->stop(); });
        look->start();
    }
    m_tutorialCommands.clear();
    m_tutorialDock->show();
    m_tutorialDock->raise();
    resizeDocks({m_tutorialDock}, {310}, Qt::Horizontal);
    spdlog::info("tutorial {} started", tutorial.id.toStdString());
    m_tutorial->start(std::move(tutorial));
}

void MainWindow::startPartTutorial() {
    const auto part = [this]() -> const doc::Document* { return activeDocument(); };
    const auto bosses = [part] { return countOf(part(), isBoss); };
    const auto triggered = [this](const char* id) { return m_tutorialCommands.contains(QString::fromLatin1(id)); };
    Tutorial t;
    t.id = QStringLiteral("learn.part");
    t.title = tr("First Part");
    t.steps = {
        {tr("A new part"),
         tr("This tutorial makes a plate with round corners and a hole. It takes about ten minutes. Steps tick themselves off "
            "when you have done them; links do what they say.\n\nStart with [New Part](command:file.new.part)."),
         [this] {
             const doc::Document* d = activeDocument();
             return d && d->filePath().isEmpty() && (sketchEditor() || countOf(d, [](const doc::Feature&) { return true; }) == 0);
         }},
        {tr("A sketch"),
         tr("Everything starts with a flat drawing.\n\nOn the **Sketch** tab choose [Sketch](command:sketch.sketch), then click "
            "**Front Plane** in the Feature Tree on the left."),
         [this, bosses] { return sketchEditor() != nullptr || bosses() > 0; }},
        {tr("A rectangle"),
         tr("Choose [Corner Rectangle](command:sketch.rectangle) (or press **R**). Click the **origin** (the red arrows), then "
            "click somewhere up and to the right.\n\nIts lines are blue: they can still be dragged."),
         [this, bosses] { return bosses() > 0 || (sketchEditor() && sketchEditor()->sketch().curves().size() >= 4); }},
        {tr("Its size"),
         tr("Choose [Dimension](command:sketch.dimension) (or press **D**). Click the bottom line, click below it, type **80** and press "
            "**Enter**.\n\nThe tool stays on: do the same with the line on the left, **50**.\n\nWhen all lines are black, nothing can move any more. "
            "The status bar then says *Fully Defined*."),
         [this, bosses] { return bosses() > 0 || (sketchEditor() && sketchEditor()->solveResult().status == sketch::SketchStatus::FullyDefined); }},
        {tr("Make it solid"),
         tr("On the **Features** tab choose [Extrude](command:features.extrude). It closes the sketch by itself. Type **10** as the "
            "depth and press **Enter**, or click the green tick."),
         [this, bosses] { return bosses() > 0 && !m_command; }},
        {tr("Look around"),
         tr("- Drag with the **middle mouse button** (the wheel) to turn the view.\n- Turn the **wheel** to zoom.\n- **F** shows everything again, "
            "**Space** has the standard directions.\n\nPress **F** or **Space** now."),
         [triggered] { return triggered("view.fit") || triggered("view.orientation") || triggered("view.isometric") || triggered("view.turnLeft"); }},
        {tr("Round the corners"),
         tr("Choose [Fillet](command:features.fillet), click the four short edges at the corners, type **8** as the radius and press "
            "**Enter**.\n\nThe corner at the back is hidden: turn the view to get at it."),
         [this, part] { return countOf(part(), isRound) > 0 && !m_command; }},
        {tr("A hole, first its sketch"),
         tr("Click the large flat face at the front, then [Sketch](command:sketch.sketch). The face is what you draw on now.\n\nDraw a "
            "[Circle](command:sketch.circle) (**C**) in the middle, then give it a [Dimension](command:sketch.dimension) of **12**."),
         [this, part] {
             return countOf(part(), isCut) > 0 || (sketchEditor() && !sketchEditor()->sketch().curves().empty() && countOf(part(), isRound) > 0);
         }},
        {tr("Cut it out"),
         tr("Choose [Extrude Cut](command:features.extrudeCut). As its end pick **Through All**, so that it stays a hole whatever the plate's "
            "thickness is, and press **Enter**."),
         [this, part] { return countOf(part(), isCut) > 0 && !m_command; }},
        {tr("Change your mind"),
         tr("Double-click **Extrude1** in the Feature Tree, change the depth to **15** and press **Enter**. The corners and the hole "
            "follow.\n\nThis is what a feature tree is for. **Ctrl+Z** takes changes back."),
         [this, part] {
             return !m_command && countOf(part(), [](const doc::Feature& f) { return isBoss(f) && std::abs(f.extrude.depth - 10.0) > 1e-6; }) > 0;
         }},
        {tr("What it is made of"),
         tr("[Edit Material](command:part.material): pick one, for example an aluminium.\n\n[Mass Properties](command:evaluate.massProps) then knows "
            "how heavy the plate is."),
         [part] { return part() && part()->model().material.isSet(); }},
        {tr("Save it"),
         tr("[Save](command:file.save) (**Ctrl+S**) the part. It is one `.blpart` file that is yours: nothing is sent anywhere."),
         [part] { return part() && !part()->filePath().isEmpty() && !part()->isModified(); }},
    };
    startTutorial(std::move(t));
}

// Where the parts for the tutorials are: a folder the user can find again; the tutorial names it. A smoke test
// keeps them next to its picture; a test without one (--monkey) in the portable folder, never where it started.
QString MainWindow::tutorialFolder() const {
    const QString base = m_testing && !m_smokeOut.isEmpty() ? QFileInfo(m_smokeOut).absolutePath()
                         : paths::isPortable()               ? QString::fromStdWString(paths::localDataDir().wstring())
                                                             : QStandardPaths::writableLocation(QStandardPaths::DocumentsLocation);
    return QDir(base).filePath(QStringLiteral("BrokenLiquid Tutorial"));
}

void MainWindow::startAssemblyTutorial() {
    const QString folder = tutorialFolder();
    if (bench::tutorialParts(folder).size() != 2) {
        QMessageBox::warning(this, tr("Tutorial"), tr("The parts for the tutorial cannot be written to %1.").arg(QDir::toNativeSeparators(folder)));
        return;
    }
    Settings::global().set("files.lastDir", folder.toStdString()); // Insert Component looks there
    const auto components = [this] { return activeAssembly() ? activeAssembly()->model().components.size() : size_t(0); };
    const auto triggered = [this](const char* id) { return m_tutorialCommands.contains(QString::fromLatin1(id)); };
    const auto is = [this](assembly::MateType type) {
        return !m_command && matesOf(activeAssembly(), [type](const assembly::Mate& m) { return m.type == type && m.state == assembly::MateState::Ok; }) > 0;
    };
    Tutorial t;
    t.id = QStringLiteral("learn.assembly");
    t.title = tr("First Assembly");
    t.steps = {
        {tr("A new assembly"),
         tr("This tutorial puts a pin into the hole of a plate. Both are made already; they are in the folder\n\n*%1*\n\nStart with "
            "[New Assembly](command:file.new.assembly).")
             .arg(QDir::toNativeSeparators(folder).toHtmlEscaped()),
         [this] { return activeAssembly() != nullptr; }},
        {tr("The plate"),
         tr("Choose [Insert Component](command:assembly.insert) and open **plate.blpart**.\n\nThe first component is fixed: it stays where it "
            "is. The tree shows an **(f)** before its name."),
         [components] { return components() >= 1; }},
        {tr("The pin"), tr("[Insert Component](command:assembly.insert) again: **pin.blpart**. The **(-)** before its name says that it can still move."),
         [components] { return components() >= 2; }},
        {tr("Move it"),
         tr("Drag the pin with the left mouse button, away from the plate. Nothing holds it yet.\n\n[Rotate Component](command:assembly.rotate) "
            "turns it."),
         [this, at = std::make_shared<std::optional<gp_XYZ>>()] {
             const assembly::AssemblyDocument* a = activeAssembly();
             if (!a || a->model().components.size() < 2) {
                 return false;
             }
             const gp_XYZ now = a->model().components[1].placement.position;
             if (!*at) {
                 *at = now;
             }
             return !a->dragging() && (now - **at).Modulus() > 1.0;
         }},
        {tr("Into the hole"),
         tr("Choose [Mate](command:assembly.mate). Click the pin's round side, then the inside of the hole.\n\nBrokenLiquid suggests "
            "**Concentric**: both have the same axis. Press **Enter**."),
         [is] { return is(assembly::MateType::Concentric); }},
        {tr("Down to the head"),
         tr("[Mate](command:assembly.mate) again: click the flat underside of the pin's head and the plate's face that it should sit on. "
            "**Coincident** puts them together. Press **Enter**.\n\nTurn the view if you cannot see the underside."),
         [is] { return is(assembly::MateType::Coincident); }},
        {tr("Try it"), tr("Drag the pin again: all it can do now is turn. That is what a pin in a hole can do.\n\nTo stop that too, a **Parallel** mate between two "
                          "flat faces would do it."),
         {}},
        {tr("Does it fit?"), tr("[Interference Detection](command:assembly.interference) looks for places where parts run into each other."),
         [triggered] { return triggered("assembly.interference"); }},
        {tr("What is in it"), tr("[Bill of Materials](command:assembly.bom) lists the parts and how many of each there are."),
         [triggered] { return triggered("assembly.bom"); }},
        {tr("Save it"),
         tr("[Save](command:file.save) (**Ctrl+S**) the assembly beside its parts. It points to their files: change a part, save it, and the "
            "assembly follows."),
         [this] { return activeAssembly() && !activeAssembly()->filePath().isEmpty() && !activeAssembly()->isModified(); }},
    };
    startTutorial(std::move(t));
}

void MainWindow::startDrawingTutorial() {
    const QString folder = tutorialFolder();
    const QStringList parts = bench::tutorialParts(folder);
    if (parts.size() != 2) {
        QMessageBox::warning(this, tr("Tutorial"), tr("The parts for the tutorial cannot be written to %1.").arg(QDir::toNativeSeparators(folder)));
        return;
    }
    openPart(parts.front());
    const auto sheet = [this]() -> const drawing::Sheet* {
        const drawing::DrawingDocument* d = activeDrawing();
        return d && !d->model().sheets.empty() ? &d->model().sheets.front() : nullptr;
    };
    const auto triggered = [this](const char* id) { return m_tutorialCommands.contains(QString::fromLatin1(id)); };
    Tutorial t;
    t.id = QStringLiteral("learn.drawing");
    t.title = tr("First Drawing");
    t.steps = {
        {tr("Let it draw"),
         tr("This tutorial makes a drawing of a plate, which is open now.\n\nChoose [Make Drawing](command:file.makeDrawing). It picks the paper, "
            "the scale and the views, and adds the dimensions."),
         [this] { return activeDrawing() != nullptr; }},
        {tr("Move a view"), tr("Drag the front view a little. The views beside and below it keep in line with it.\n\n**Ctrl+Z** takes it back."),
         [this, sheet, before = std::make_shared<std::vector<drawing::P2>>()] {
             std::vector<drawing::P2> now;
             for (const drawing::View& v : sheet() ? sheet()->views : std::vector<drawing::View>()) {
                 now.push_back(v.at);
             }
             if (before->empty()) {
                 *before = now;
             }
             return sheet() && !activeDrawing()->previewing() && now.size() == before->size() &&
                    !std::equal(now.begin(), now.end(), before->begin(),
                                [](const drawing::P2& a, const drawing::P2& b) { return std::hypot(a.x - b.x, a.y - b.y) < 1.0; });
         }},
        {tr("Another view"),
         tr("[Model View](command:drawing.modelView) adds a view from any direction: pick one, for example **Bottom**, and click an empty place on the sheet."),
         [this, sheet, before = std::make_shared<size_t>(0)] {
             const drawing::Sheet* s = sheet();
             if (s && *before == 0) {
                 *before = s->views.size();
             }
             return s && !m_command && s->views.size() > *before;
         }},
        {tr("A dimension"),
         tr("Choose [Dimension](command:annotate.dimension) and click a line, or two things to measure between; then click where the dimension "
            "should be.\n\nIt is the model's true size, whatever the scale. Drag dimensions to move them, double-click them to change them."),
         [this, sheet, before = std::make_shared<size_t>(SIZE_MAX)] {
             const drawing::Sheet* s = sheet();
             if (s && *before == SIZE_MAX) {
                 *before = s->annotations.size();
             }
             return s && !m_command && s->annotations.size() > *before;
         }},
        {tr("The title block"), tr("[Title Block](command:sheet.titleBlock): type a title, your name, a number."),
         [triggered] { return triggered("sheet.titleBlock"); }},
        {tr("A PDF"), tr("[Export as PDF](command:sheet.exportPdf). **File > Print** prints it at its true size."),
         [triggered] { return triggered("sheet.exportPdf") || triggered("file.print"); }},
        {tr("Save it"),
         tr("[Save](command:file.save) (**Ctrl+S**) the drawing beside its part. Change the part, and the drawing's views and dimensions follow."),
         [this] { return activeDrawing() && !activeDrawing()->filePath().isEmpty() && !activeDrawing()->isModified(); }},
    };
    startTutorial(std::move(t));
}

// --- The tutorials done as they say (smoke test) ----------------------------------------------------

void MainWindow::runLearnDemo(const QString& demo) {
    const QString which = demo.section(QLatin1Char('-'), 1, 1);
    m_registry->trigger(QStringLiteral("learn.") + which);
    if (!m_tutorial) {
        spdlog::error("demo {}: no such tutorial", demo.toStdString());
        return;
    }
    const auto trigger = [this](const char* id) { followCommandLink(QString::fromLatin1(id)); };
    const auto click = [this](const gp_Pnt& at) {
        render::OcctViewer* viewer = m_activeView->viewer();
        const QPointF p = viewer->toWidget(at);
        for (const QEvent::Type type : {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            const bool move = type == QEvent::MouseMove;
            QMouseEvent event(type, p, viewer->mapToGlobal(p), move ? Qt::NoButton : Qt::LeftButton,
                              type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(viewer, &event);
            viewer->timeFrames(1, 0.0);
        }
    };
    const auto dimension = [this, &trigger](std::initializer_list<std::pair<double, double>> clicks, double value) {
        if (SketchEditor* e = sketchEditor()) {
            if (e->tool() != SketchEditor::Tool::Dimension) { // it stays on
                trigger("sketch.dimension");
            }
            for (const auto& [u, v] : clicks) {
                e->clickAt(u, v);
            }
            for (const sketch::Constraint& c : e->sketch().constraints()) {
                if (&c == &e->sketch().constraints().back()) {
                    e->setDimensionValue(c.id, value);
                }
            }
        }
    };
    const auto save = [this] {
        doc::DocumentBase* d = m_activeView->base();
        const QString suffix = activeAssembly() ? QStringLiteral(".blasm") : activeDrawing() ? QStringLiteral(".bldraw") : QStringLiteral(".blpart");
        d->setFilePath(QDir(tutorialFolder()).filePath(QStringLiteral("tutorial") + suffix));
        QDir().mkpath(tutorialFolder());
        saveDocument(m_activeView, false);
    };
    const auto used = [this](const char* id) { m_tutorialCommands.insert(QString::fromLatin1(id)); }; // it has a dialog

    std::vector<std::function<void()>> steps;
    if (which == QLatin1String("part")) {
        steps = {
            [&] { trigger("file.new.part"); },
            [&] { startSketchOn(referencePlane(0), referencePlaneName(0)); },
            [&] {
                trigger("sketch.rectangle");
                sketchEditor()->clickAt(0, 0);
                sketchEditor()->clickAt(77, 46);
            },
            [&] {
                dimension({{40, 0}, {40, -9}}, 80.0);
                dimension({{0, 20}, {-9, 20}}, 50.0);
            },
            [&] {
                trigger("features.extrude");
                dynamic_cast<ExtrudeCommand&>(*m_command).setDepth(10.0);
                finishCommand(true);
            },
            [&] { trigger("view.fit"); },
            [&] {
                trigger("features.fillet");
                auto& fillet = dynamic_cast<EdgeFeatureCommand&>(*m_command);
                const doc::Body& body = activeDocument()->model().bodies.front();
                for (TopExp_Explorer ex(body.shape, TopAbs_EDGE); ex.More(); ex.Next()) {
                    const BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
                    const bool seen = std::abs(c.Value(c.FirstParameter()).Z() - c.Value(c.LastParameter()).Z()) < 1e-6;
                    if (!seen && fillet.edgeCount() < 4) {
                        fillet.pickEdge(body.id, TopoDS::Edge(ex.Current()));
                    }
                }
                fillet.setSize(8.0);
                finishCommand(true);
            },
            [&] {
                trigger("view.isometric");
                m_activeView->viewer()->timeFrames(2, 0.0);
                click(gp_Pnt(40, 30, 10));
                trigger("sketch.sketch");
                trigger("sketch.circle");
                if (SketchEditor* e = sketchEditor()) {
                    e->clickAt(40, 25);
                    e->clickAt(45, 25);
                }
                dimension({{45, 25}, {52, 33}}, 12.0);
            },
            [&] {
                trigger("features.extrudeCut");
                dynamic_cast<ExtrudeCommand&>(*m_command).setEnd(doc::EndCondition::ThroughAll);
                finishCommand(true);
            },
            [&] {
                for (const doc::Feature& f : activeDocument()->model().features) {
                    if (isBoss(f)) {
                        editFeature(f.id);
                        break;
                    }
                }
                dynamic_cast<ExtrudeCommand&>(*m_command).setDepth(15.0);
                finishCommand(true);
            },
            [&] { setMaterial({QStringLiteral("Aluminium"), 2.7}); },
            save,
        };
    } else if (which == QLatin1String("assembly")) {
        const QStringList parts = bench::tutorialParts(tutorialFolder());
        const auto face = [this](size_t component, GeomAbs_SurfaceType type, double z, double radius) {
            const assembly::Component& c = activeAssembly()->model().components[component];
            for (TopExp_Explorer ex(c.part->bodies.front().shape, TopAbs_FACE); ex.More(); ex.Next()) {
                const BRepAdaptor_Surface s(TopoDS::Face(ex.Current()));
                if (s.GetType() == type && (type == GeomAbs_Plane ? std::abs(s.Plane().Location().Z() - z) < 1e-6 && std::abs(s.Plane().Axis().Direction().Z()) > 0.9
                                                                 : std::abs(s.Cylinder().Radius() - radius) < 1e-6)) {
                    return assembly::referenceTo(c, ex.Current()).value_or(assembly::MateRef{});
                }
            }
            return assembly::MateRef{};
        };
        const auto mate = [this, &trigger](const assembly::MateRef& a, const assembly::MateRef& b) {
            trigger("assembly.mate");
            auto& command = dynamic_cast<MateCommand&>(*m_command);
            command.pick(a);
            command.pick(b);
            finishCommand(true);
            if (m_command) { // it stays open for the next one
                finishCommand(false, true);
            }
        };
        const auto drag = [this] {
            assembly::AssemblyDocument* a = activeAssembly();
            m_tutorial->check(); // where it was
            const assembly::Component& pin = a->model().components[1];
            const gp_Pnt at = gp_Pnt(0, 0, 5).Transformed(pin.placement.trsf());
            a->drag({pin.id, gp_Pnt(0, 0, 5), at.Translated(gp_Vec(15, 40, 25)), std::nullopt});
            a->endDrag(tr("Move Component"));
        };
        steps = {
            [=, this] { trigger("file.new.assembly"); },
            [=, this] { insertComponent(parts[0]); },
            [=, this] { insertComponent(parts[1]); },
            drag,
            [=, this] { mate(face(1, GeomAbs_Cylinder, 0, 6.0), face(0, GeomAbs_Cylinder, 0, 6.0)); },
            [=, this] { mate(face(1, GeomAbs_Plane, 0.0, 0), face(0, GeomAbs_Plane, 10.0, 0)); },
            [] {},
            [=, this] {
                trigger("assembly.interference");
                if (const auto* found = dynamic_cast<InterferenceCommand*>(m_command.get())) {
                    spdlog::info("demo {}: {} interference(s), the pin at z {:.1f}", demo.toStdString(), found->result().found.size(),
                                 activeAssembly()->model().components[1].placement.position.Z());
                }
                finishCommand(false, true);
            },
            [=, this] { used("assembly.bom"); },
            save,
        };
    } else {
        steps = {
            [&] {
                NewDrawingChoice choice;
                choice.model = bench::tutorialParts(tutorialFolder()).front();
                createDrawing(choice);
            },
            [&] {
                m_tutorial->check(); // where they were
                activeDrawing()->transact(tr("Move View"), [](drawing::DrawingModel& m) {
                    m.sheets.front().views.front().at.y -= 5.0;
                    return true;
                });
            },
            [&] {
                m_tutorial->check();
                activeDrawing()->transact(tr("Model View"), [](drawing::DrawingModel& m) {
                    drawing::View v = m.sheets.front().views.front();
                    v.id = QUuid::createUuid();
                    v.orientation = drawing::Orientation::Bottom;
                    v.at = {300.0, 60.0};
                    m.sheets.front().views.push_back(v);
                    return true;
                });
            },
            [&] {
                m_tutorial->check();
                activeDrawing()->transact(tr("Dimension"), [](drawing::DrawingModel& m) {
                    auto& notes = m.sheets.front().annotations;
                    drawing::Annotation copy = notes.front();
                    copy.id = QUuid::createUuid();
                    notes.push_back(copy);
                    return true;
                });
            },
            [&] { used("sheet.titleBlock"); },
            [&] { used("sheet.exportPdf"); },
            save,
        };
    }
    const bool inBetween = demo.endsWith(QLatin1String("-half")); // a picture of a step
    for (size_t i = 0; i < steps.size() && !m_tutorial->atEnd(); ++i) {
        const TutorialStep& step = m_tutorial->tutorial().steps[i];
        if (inBetween && i == steps.size() / 2) {
            return;
        }
        steps[i]();
        m_tutorial->check();
        const bool done = m_tutorial->ticked() || !step.done;
        spdlog::log(done ? spdlog::level::info : spdlog::level::err, "demo {}: {}. {} {}", demo.toStdString(), i + 1,
                    step.title.toStdString(), done ? "done" : "NOT DONE");
        if (done) {
            m_tutorial->advance();
        } else {
            return;
        }
    }
    spdlog::info("demo {}: {}", demo.toStdString(), m_tutorial->atEnd() ? "at its end" : "not at its end");
}

} // namespace bl::ui
