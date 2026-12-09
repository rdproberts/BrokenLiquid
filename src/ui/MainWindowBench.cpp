// The app's --bench mode (PLAN.md 11.3): measures what only the running app shows (startup,
// memory, viewport frame rate, feature previews) and writes the numbers as bl_bench results
// (bench/main.cpp), which scripts/bench.ps1 merges with the runner's and compares with the
// baseline.

#include "ui/MainWindow.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyFile.h"
#include "bench/BenchAssemblies.h"
#include "bench/BenchModels.h"
#include "core/ProcessInfo.h"
#include "doc/Document.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "drawing/DrawingDocument.h"
#include "sketch/Operations.h"
#include "ui/DocumentView.h"
#include "ui/DrawingDialogs.h"
#include "ui/EdgeFeatureCommand.h"
#include "ui/ExtrudeCommand.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <BRep_Tool.hxx>
#include <NCollection_IndexedMap.hxx>
#include <Poly_Triangulation.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <gp_Ax2.hxx>
#include <gp_Vec.hxx>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <QApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QScreen>
#include <QSettings>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QTimer>
#include <QWindow>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <thread>
#include <utility>
#include <vector>

namespace bl::ui {

namespace {

using nlohmann::json;

// Runs `then` once, the first time `target` gets an event of `type` (after it is handled).
class EventHook : public QObject {
public:
    EventHook(QObject* target, QEvent::Type type, std::function<void()> then)
        : QObject(target), m_type(type), m_then(std::move(then)) {
        target->installEventFilter(this);
    }

protected:
    bool eventFilter(QObject* watched, QEvent* event) override {
        if (event->type() == m_type && m_then) {
            watched->removeEventFilter(this);
            QTimer::singleShot(0, parent(), std::exchange(m_then, {}));
            deleteLater();
        }
        return false;
    }

private:
    QEvent::Type m_type;
    std::function<void()> m_then;
};

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    return n == 0 ? 0.0 : (n % 2 != 0) ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

std::size_t trianglesOf(const TopoDS_Shape& shape) {
    std::size_t count = 0;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        TopLoc_Location where;
        if (const Handle(Poly_Triangulation) mesh = BRep_Tool::Triangulation(TopoDS::Face(it.Current()), where)) {
            count += static_cast<std::size_t>(mesh->NbTriangles());
        }
    }
    return count;
}

// A plate with a 20 x 20 grid of pins standing on it, meshed to about `target` triangles: the
// viewport's load (PLAN.md 11.2: 500k triangles).
TopoDS_Compound triangleScene(std::size_t target, std::size_t* triangles) {
    BRep_Builder builder;
    TopoDS_Compound scene;
    builder.MakeCompound(scene);
    const int n = 20;
    builder.Add(scene, BRepPrimAPI_MakeBox(gp_Pnt(0, 0, -3), n * 12.0, n * 12.0, 3.0).Shape());
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            builder.Add(scene, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(6.0 + 12.0 * i, 6.0 + 12.0 * j, 0), gp::DZ()), 4.0,
                                                        10.0)
                                   .Shape());
        }
    }
    // Round faces: segments go as 1 / sqrt(deflection), so triangles as well.
    double deflection = 0.01;
    for (int i = 0; i < 10; ++i) {
        BRepTools::Clean(scene);
        BRepMesh_IncrementalMesh(scene, deflection, false, 0.5, true);
        *triangles = trianglesOf(scene);
        const double ratio = static_cast<double>(*triangles) / static_cast<double>(target);
        if (ratio >= 1.0 && ratio < 1.15) {
            break;
        }
        deflection *= std::clamp(ratio * ratio * (ratio < 1.0 ? 0.95 : 1.0), 0.01, 100.0);
    }
    return scene;
}

// Nothing the mouse and keyboard do: someone may be using the PC while the tests run. What a demo
// sends itself gets through, it is not spontaneous.
class NoInput : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject*, QEvent* event) override {
        if (!event->spontaneous()) {
            return false;
        }
        switch (event->type()) {
        case QEvent::ShortcutOverride: event->accept(); return true; // or the shortcut would still run
        case QEvent::MouseButtonPress:
        case QEvent::MouseButtonRelease:
        case QEvent::MouseButtonDblClick:
        case QEvent::MouseMove:
        case QEvent::Wheel:
        case QEvent::KeyPress:
        case QEvent::KeyRelease:
        case QEvent::ContextMenu:
        case QEvent::Enter:
        case QEvent::TouchBegin:
        case QEvent::TouchUpdate:
        case QEvent::TouchEnd:
        case QEvent::DragEnter:
        case QEvent::Drop: return true;
        default: return false;
        }
    }
};

json measured(double value, const char* unit, const char* better, const std::string& what, double budget = 0.0) {
    json m = {{"value", value}, {"unit", unit}, {"better", better}, {"runs", 1}, {"what", what}};
    if (budget > 0.0) {
        m["budget"] = budget;
    }
    return m;
}

} // namespace

void MainWindow::startTesting() {
    m_testing = true;
    qApp->installEventFilter(new NoInput(this));
}

void MainWindow::runBenchmark(const QString& jsonPath, double splashSeconds) {
    startTesting();
    struct State {
        json metrics = json::object();
        json info = json::object();
        std::string gpu; // read while a view is open
    };
    auto state = std::make_shared<State>();
    if (splashSeconds > 0.0) {
        state->metrics["app.startup.splash-first-paint"] =
            measured(splashSeconds * 1000.0, "ms", "lower", "From launch to the splash screen's first frame", 400.0);
        // A cold start: the disk cache and the virus scanner move it between 100 and 400 ms from run to run.
        state->metrics["app.startup.splash-first-paint"]["noise"] = 150.0;
    }
    // A fixed window size, so the frame rate is measured on the same number of pixels each run; also
    // when the window was maximized when it was last closed (restoreLayout).
    setWindowState(Qt::WindowNoState);
    resize(1600, 900);

    // A hang guard. The AddressSanitizer build (scripts/asan.ps1) runs up to ten times slower.
#if defined(__SANITIZE_ADDRESS__)
    constexpr int kTimeLimitMs = 900000;
#else
    constexpr int kTimeLimitMs = 120000;
#endif
    QTimer::singleShot(kTimeLimitMs, this, [] {
        spdlog::error("benchmark timed out");
        QApplication::exit(3);
    });

    auto write = [this, state, jsonPath] {
        const QSettings cpu(QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"),
                            QSettings::NativeFormat);
        json machine = {{"cpu", cpu.value(QStringLiteral("ProcessorNameString")).toString().trimmed().toStdString()},
                        {"threads", std::thread::hardware_concurrency()},
                        {"os", QSysInfo::prettyProductName().toStdString()}};
        if (!state->gpu.empty()) {
            machine["gpu"] = state->gpu;
        }
        const json results = {{"schema", 1},
                              {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString()},
                              {"machine", machine},
                              {"info", state->info},
                              {"metrics", state->metrics}};
        QDir().mkpath(QFileInfo(jsonPath).absolutePath());
        std::ofstream out(std::filesystem::path(jsonPath.toStdWString()));
        out << results.dump(2) << '\n';
        const bool ok = static_cast<bool>(out);
        spdlog::info("benchmark results -> {} ({})", jsonPath.toStdString(), ok ? "saved" : "FAILED");
        QApplication::exit(ok ? 0 : 2);
    };

    // 7. Parts opened, built, shown, saved, drawn and closed, again and again: what each leaves
    // behind (a leak shows here). The first few warm up caches, fonts and shaders. The part is saved
    // to the same file each time, so the cache of parts that drawings use keeps one.
    auto churn = [this, state, write] {
        for (DocumentView* view : views()) {
            removeDocument(view);
        }
        // Private bytes wander by tens of MB from round to round (the heap, the graphics driver), so
        // the median of the first rounds counted is compared with the median of the last ones.
        constexpr int kWarm = 3;
        constexpr int kRounds = 30;
        constexpr int kSamples = 5;
        auto done = std::make_shared<int>(0);
        auto samples = std::make_shared<std::vector<double>>();
        auto folder = std::make_shared<QTemporaryDir>();
        auto* timer = new QTimer(this);
        timer->setInterval(100); // closed views go between the rounds
        connect(timer, &QTimer::timeout, this, [this, state, write, done, samples, timer, folder] {
            if (*done >= kWarm) {
                samples->push_back(process::memoryUse().privateMB);
            }
            if (*done == kWarm + kRounds) {
                timer->stop();
                timer->deleteLater();
                const double first = median(std::vector<double>(samples->begin(), samples->begin() + kSamples));
                const double last = median(std::vector<double>(samples->end() - kSamples, samples->end()));
                const auto between = static_cast<double>(samples->size() - kSamples); // rounds from middle to middle
                state->metrics["app.memory.per-closed-part"] =
                    measured((last - first) / between, "MB", "lower",
                             "Private bytes left behind by each part opened, built, shown, saved, drawn and closed", 2.0);
                write();
                return;
            }
            newPart();
            doc::Document* d = activeDocument();
            if (!d || !m_activeView) {
                spdlog::error("benchmark: no part to open and close");
                timer->stop();
                timer->deleteLater();
                write();
                return;
            }
            const bench::Plate plate = bench::platePattern(6, 4);
            d->transact(QStringLiteral("Benchmark model"), [&plate](doc::PartModel& m) {
                m = plate.model;
                return true;
            });
            m_activeView->viewer()->timeFrames(2, 3.0);
            NewDrawingChoice choice;
            choice.model = folder->filePath(QStringLiteral("churn.blpart"));
            if (!doc::savePart(d->model(), choice.model) || !createDrawing(choice) || activeDrawing()->sheet().views.empty()) {
                spdlog::error("benchmark: the part was not saved and drawn");
            }
            if (m_activeView) {
                m_activeView->repaint();
            }
            for (DocumentView* view : views()) {
                removeDocument(view);
            }
            ++*done;
        });
        timer->start();
    };

    // 6. Assemblies: 200 components opened until the first frame shows them, then one of them dragged.
    auto assemblies = [this, state, write, churn] {
        QTemporaryDir folder;
        const QString path = folder.filePath(QStringLiteral("large.blasm"));
        const bench::BenchAssembly large = bench::largeAssembly(folder.path(), 200);
        if (!large.problems.empty() || !assembly::saveAssembly(large.model, path)) {
            spdlog::error("benchmark: the assembly was not made");
            write();
            return;
        }
        const auto start = std::chrono::steady_clock::now();
        openAssembly(path);
        assembly::AssemblyDocument* a = activeAssembly();
        if (!a || !m_activeView || a->model().components.size() < 200) {
            spdlog::error("benchmark: the assembly did not open");
            write();
            return;
        }
        m_activeView->viewer()->timeFrames(1, 0.0);
        const double openMs = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() * 1000.0;
        state->metrics["app.assembly.open-200"] =
            measured(openMs, "ms", "lower", "Open an assembly of 200 components, until its first frame", 10000.0);

        const assembly::Component pin = a->model().components.at(101);
        const gp_Pnt grabbed(4, 15, 0);
        const gp_Pnt from = grabbed.Transformed(pin.placement.trsf());
        std::vector<double> ms;
        for (int i = 0; i < 40; ++i) {
            const auto frame = std::chrono::steady_clock::now();
            a->drag({pin.id, grabbed, from.Translated(gp_Vec(0, 0, 0.2 * i)), std::nullopt});
            m_activeView->viewer()->timeFrames(1, 0.0);
            if (i >= 5) { // the first ones warm up
                ms.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - frame).count() * 1000.0);
            }
        }
        a->cancelDrag();
        state->metrics["app.assembly.drag-200"] =
            measured(median(ms), "ms", "lower", "A frame while a component of that assembly is dragged");
        churn();
    };

    // 5. Feature previews: from a changed value to the frame that shows the new preview.
    auto previews = [this, state, assemblies] {
        doc::Document* d = activeDocument();
        DocumentView* view = m_activeView;
        if (!d || !view) {
            spdlog::error("benchmark: no part to preview on");
            assemblies();
            return;
        }
        bench::Plate plate = bench::platePattern(12, 6);
        doc::SketchFeature top;
        top.name = top.planeName = QStringLiteral("Sketch%1").arg(plate.model.sketches.size() + 1);
        top.plane = doc::standardPlane(0);
        top.plane.Translate(gp_Vec(0, 0, 5));
        sketch::addRectangle(top.sketch, {25, 25}, {95, 75});
        doc::Feature entry;
        entry.id = top.id;
        entry.type = doc::FeatureType::Sketch;
        plate.model.features.push_back(entry);
        plate.model.sketches.push_back(std::move(top));
        d->transact(QStringLiteral("Benchmark model"), [&plate](doc::PartModel& m) {
            m = plate.model;
            return true;
        });
        auto timePreview = [view](const std::function<void(int)>& change) {
            std::vector<double> ms;
            for (int i = 0; i < 18; ++i) {
                const auto start = std::chrono::steady_clock::now();
                change(i);
                view->viewer()->timeFrames(1, 0.0);
                if (i >= 3) { // the first ones warm up
                    ms.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count() * 1000.0);
                }
            }
            return median(ms);
        };
        startExtrude(true);
        if (auto* x = dynamic_cast<ExtrudeCommand*>(m_command.get())) {
            const double ms = timePreview([x](int i) { x->setDepth(1.0 + 0.25 * (i % 4)); });
            state->metrics["app.preview.extrude-cut"] =
                measured(ms, "ms", "lower", "Extrude Cut preview on the plate of 12 x 6 holes, depth changed", 150.0);
            finishCommand(false, true);
        } else {
            spdlog::error("benchmark: the extrude cut did not start");
        }
        startEdgeFeature(doc::FeatureType::Fillet);
        auto* fillet = dynamic_cast<EdgeFeatureCommand*>(m_command.get());
        const doc::Body* body = d->model().bodies.empty() ? nullptr : &d->model().bodies.front();
        if (fillet && body) {
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
            TopExp::MapShapes(body->shape, TopAbs_EDGE, edges);
            for (int i = 1; i <= edges.Extent(); ++i) {
                const BRepAdaptor_Curve c(TopoDS::Edge(edges(i)));
                if (c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Location().Z() - 5.0) < 1e-6 &&
                    std::abs(c.Circle().Location().Y() - 10.0) < 1e-6) {
                    fillet->pickEdge(body->id, TopoDS::Edge(edges(i)));
                }
            }
            const double ms = timePreview([fillet](int i) { fillet->setSize(0.5 + 0.1 * (i % 4)); });
            state->metrics["app.preview.fillet-12-rims"] =
                measured(ms, "ms", "lower", "Fillet preview on 12 hole rims of the plate, radius changed", 150.0);
            finishCommand(false, true);
        } else {
            spdlog::error("benchmark: the fillet did not start");
        }
        assemblies();
    };

    // 4. Viewport: frames of a scene of 500k triangles, the view turning 3 degrees a frame.
    auto viewport = [this, state, previews] {
        DocumentView* view = m_activeView;
        if (!view) {
            previews();
            return;
        }
        std::size_t triangles = 0;
        doc::Body scene;
        scene.id = QUuid::createUuid();
        scene.name = QStringLiteral("Benchmark scene");
        scene.shape = triangleScene(500000, &triangles);
        view->setBodiesOverride(std::vector<doc::Body>{scene});
        view->viewer()->setStandardView(render::StandardView::Isometric);
        view->viewer()->fitAll();
        view->viewer()->timeFrames(10, 3.0); // warm up: buffers uploaded, shaders compiled
        for (const QString& line : view->viewer()->glInfo().split(QLatin1Char('\n'))) {
            if (line.startsWith(QLatin1String("GLdevice:"))) {
                state->gpu = line.mid(9).trimmed().toStdString();
            }
        }
        // An idle graphics card runs at a fraction of its speed: give it time to notice the work.
        QElapsedTimer warming;
        warming.start();
        while (warming.elapsed() < 1500) {
            view->viewer()->timeFrames(120, 3.0);
        }
        const std::vector<double> frames = view->viewer()->timeFrames(240, 3.0);
        const double frameMs = median(frames) * 1000.0;
        state->info["viewport.triangles"] = trianglesOf(scene.shape);
        state->info["viewport.pixels"] = {std::lround(view->viewer()->width() * view->viewer()->devicePixelRatioF()),
                                          std::lround(view->viewer()->height() * view->viewer()->devicePixelRatioF())};
        if (!frames.empty()) {
            state->metrics["app.viewport.frame-500k"] =
                measured(frameMs, "ms", "lower", "Median frame, 500k triangles shaded with edges, view turning");
            state->metrics["app.viewport.fps-500k"] =
                measured(1000.0 / frameMs, "fps", "higher", "Frames a second from that median frame", 60.0);
        } else {
            spdlog::error("benchmark: OpenGL is not ready");
        }
        view->setBodiesOverride(std::nullopt);
        QTimer::singleShot(300, this, previews);
    };

    // 3. Memory with one empty part open, once the view has drawn and settled.
    auto emptyPart = [this, state, viewport] {
        newPart();
        auto once = std::make_shared<QMetaObject::Connection>();
        auto settled = [this, state, viewport] {
            QTimer::singleShot(1500, this, [state, viewport] {
                const process::MemoryUse use = process::memoryUse();
                state->metrics["app.memory.empty-part"] =
                    measured(use.workingSetMB, "MB", "lower", "Working set with one empty part open, settled", 400.0);
                state->metrics["app.memory.empty-part-private"] =
                    measured(use.privateMB, "MB", "lower", "Private bytes with one empty part open, settled");
                viewport();
            });
        };
        if (m_firstFrame) {
            settled();
        } else {
            *once = connect(this, &MainWindow::ready, this, [once, settled] {
                disconnect(*once);
                settled();
            });
        }
    };

    // 2. Home screen up: launch -> usable, then memory on the Home screen.
    auto homeUsable = [this, state, emptyPart] {
        state->metrics["app.startup.home-usable"] =
            measured(process::secondsSinceStart() * 1000.0, "ms", "lower",
                   "From launch to the Home screen drawn and taking input", 3000.0);
        QTimer::singleShot(1500, this, [state, emptyPart] {
            const process::MemoryUse use = process::memoryUse();
            state->metrics["app.memory.home"] = measured(use.workingSetMB, "MB", "lower", "Working set on the Home screen");
            emptyPart();
        });
    };

    // 1. Wait for the window to be shown and drawn.
    new EventHook(this, QEvent::Show, [this, homeUsable] {
        QWindow* window = windowHandle();
        if (!window || window->isExposed()) {
            homeUsable();
        } else {
            new EventHook(window, QEvent::Expose, homeUsable);
        }
    });
}

} // namespace bl::ui
