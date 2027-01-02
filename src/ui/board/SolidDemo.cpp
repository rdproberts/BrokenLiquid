// A board in three dimensions: --smoke-demo board-3d. -below: its underside. -near: close to a few parts. -bare: without copper and
// print. -section: cut through a socket. -colors: white, and the dialog for that. -box: in the assembly of a small case, with a
// screw mated to each of its holes. -box-moved: the same after a socket has moved in the layout. -drawing: a drawing of that assembly.
// -many: 500 parts and 20,000 tracks, and how long showing it, a frame and a change take. -tour: goes through the commands, and
// writes into the log what did not do what it should.

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyRebuild.h"
#include "bench/SolidFixture.h"
#include "board/BoardDocument.h"
#include "board/Filling.h"
#include "board/SolidDocument.h"
#include "board/Taken.h"
#include "core/Settings.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "drawing/AutoDrawing.h"
#include "drawing/DrawingDocument.h"
#include "kernel/ShapeInfo.h"
#include "python/Host.h"
#include "render/OcctViewer.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/DrawingDialogs.h"
#include "ui/InteractiveCommand.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/BoardPrints.h"
#include "ui/board/ComponentFiles.h"
#include "ui/board/FinishDialogs.h"
#include "ui/board/LayoutView.h"
#include "ui/board/SolidPage.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>

#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QListWidget>
#include <QMouseEvent>
#include <QTemporaryDir>
#include <QTimer>

#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

using namespace board;
constexpr Length mm = planar::kPerMm;

// A card with parts of many kinds in rows, all of them joined.
Design exampleCard() {
    Design d = bench::boardOf(36);
    // The circuit has parts with two pins and with sixteen: those with two get several kinds of bodies.
    struct Kind {
        QString footprint, value, description;
        Package package;
    };
    const Kind kinds[]{{"0603", "10k", "Resistor 0603", bench::resistor0603()}, {"1206", "220R", "Resistor 1206", bench::resistor1206()},
                       {"SMA", "1 A", "Diode", bench::sma()}, {"C-6.3", "47u", "Capacitor 6.3 x 11", bench::upright(6.3, 11.0, 2.5, 0.5)},
                       {"Socket", "2 pins", "Pin header", bench::header(2)}, {"R-0207", "1M", "Film resistor", bench::film0207()}};
    int next = 0;
    for (Component& c : d.circuit.components) {
        if (c.footprint == QLatin1String("0603")) {
            const Kind& kind = kinds[next++ % static_cast<int>(std::size(kinds))];
            c.footprint = kind.footprint, c.value = kind.value;
        } else {
            c.value = QStringLiteral("8 x 2");
        }
    }
    const auto give = [&](const QString& footprint, const QString& description, const Package& package) {
        bench::givePackage(d, footprint, description, package);
        LibraryPart part = *d.parts.value(description);
        part.description = description;
        d.parts.insert(description, std::make_shared<const LibraryPart>(part));
    };
    give("SO-16", "Driver", bench::soic16());
    for (const Kind& kind : kinds) {
        give(kind.footprint, kind.description, kind.package);
    }
    settle(d);
    takeAll(d);
    bench::route(d, 500);
    const auto footprints = d.footprints;
    bench::dress(d);
    d.footprints = footprints; // it prints a frame and a name round some of them, and these have theirs
    // A hole for a screw in each corner.
    Footprint screw;
    screw.name = QStringLiteral("Screw M3");
    screw.pads = {{.number = "1", .shape = PadShape::Circle, .size = {6 * mm, 6 * mm}, .hole = Hole{3'200'000, 3'200'000, true}}};
    d.keep(screw);
    settle(d);
    takeAll(d);
    const planar::Bounds edge = d.form.shape->board.bounds();
    int number = 0;
    for (const Point at : {edge.low + Point{4 * mm, 4 * mm}, Point{edge.high.x - 4 * mm, edge.low.y + 4 * mm}, edge.high - Point{4 * mm, 4 * mm}, Point{edge.low.x + 4 * mm, edge.high.y - 4 * mm}}) {
        Component c{.id = QUuid::createUuid(), .reference = QStringLiteral("MH%1").arg(++number), .footprint = screw.name};
        c.doNotFit = true; // a hole is not bought
        d.circuit.components.append(c);
        d.layout.placements.put({.id = QUuid::createUuid(), .component = c.id, .place = {at, 0}});
    }
    settle(d);
    fillAll(d);
    return d;
}

QString savedShape(const TopoDS_Shape& shape, const QString& name, const QColor& color, const QString& folder) {
    doc::PartModel part;
    part.color = color;
    doc::addImport(part, shape, name, {});
    doc::rebuild(part);
    const QString path = folder + QLatin1Char('/') + name + QStringLiteral(".blpart");
    QString error;
    if (!doc::savePart(part, path, &error)) {
        spdlog::error("demo board-3d: {}", error.toStdString());
    }
    return path;
}

} // namespace

void MainWindow::runSolidDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    showPrint({}); // and not as the last demo left it
    const auto is = [&](const char* ending) { return demo.endsWith(QLatin1String(ending)); };
    const bool many = is("-many");
    BoardDocument* d = newBoard();
    Design example = many ? bench::solidBoard(500, 20'000) : exampleCard();
    if (is("-check") || is("-fit")) {
        const auto placed = example.layout.placements.sorted();
        const auto place = placed.front()->place;
        example.layout.placements.edit(placed.back()->id, [&](Placement& p) { p.place = place; });
    }
    d->transact(tr("Example"), [&](Design& now) {
        now = example;
        return true;
    });
    QApplication::processEvents();
    if (is("-fit") || is("-export")) { // the windows themselves
        QTimer::singleShot(0, this, [this, d, fit = is("-fit")] {
            if (fit) {
                m_registry->trigger("board.fit");
                return;
            }
            QTimer::singleShot(200, this, [] {
                if (const QWidget* dialog = QApplication::activeModalWidget()) {
                    for (QCheckBox* box : dialog->findChildren<QCheckBox*>()) {
                        box->setChecked(true);
                    }
                }
            });
            assembly::AssemblyExport whole;
            prepareFinishedExport(this, d, nullptr, kernel::ExportFormat::Step, false, whole);
        });
        return;
    }
    if (is("-check")) {
        const auto before = d->problems().size();
        int rows = 0;
        QTimer dismiss;
        dismiss.setSingleShot(true);
        connect(&dismiss, &QTimer::timeout, this, [&rows] {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget())) {
                if (auto* list = dialog->findChild<QListWidget*>()) rows = list->count();
                dialog->accept();
            }
        });
        dismiss.start(100);
        m_registry->trigger("board.fit");
        assembly::AssemblyExport whole;
        dismiss.start(100);
        if (!prepareFinishedExport(this, d, nullptr, kernel::ExportFormat::Glb, false, whole)) {
            spdlog::error("demo board-3d-check: no board export");
            return;
        }
        QTemporaryDir dir;
        const auto out = kernel::exportAssembly("Board", whole.parts, whole.instances,
                                                dir.filePath("example.glb").toStdWString(), kernel::ExportFormat::Glb);
        spdlog::info("demo board-3d-check: {} rows, {} new problems, {} bodies in GLB, {}", rows,
                     d->problems().size() - before, out.bodies, out.ok ? "written" : out.error);
        return;
    }
    QElapsedTimer clock;
    clock.start();
    m_registry->trigger("board.solid");
    QApplication::processEvents();
    SolidPage* page = m_activeView->board()->solidPage();
    DocumentView* view = page->view();
    render::OcctViewer* viewer = view->viewer();
    viewer->timeFrames(1, 0.0);
    const auto since = [&] { return static_cast<double>(clock.nsecsElapsed()) / 1e6; };
    std::size_t triangles = 0;
    for (const doc::PrintLayer& layer : d->solid().model().prints.front().print->layers()) {
        triangles += layer.shape.triangles.size() / 3;
    }
    spdlog::info("demo board-3d: {} bodies, {} tracks, {} triangles of copper and print, shown in {:.0f} ms", d->solid().model().bodies.size(), example.layout.tracks.size(),
                 triangles, since());
    if (many) {
        const auto frames = viewer->timeFrames(60, 3.0);
        double all = 0.0;
        for (const double frame : frames) {
            all += frame;
        }
        spdlog::info("demo board-3d: {:.1f} ms a frame while turning", 1000.0 * all / static_cast<double>(std::max<std::size_t>(1, frames.size())));
        const auto change = [&](const char* what, const std::function<bool(Design&)>& edit) {
            clock.restart();
            d->transact(tr("Example"), edit);
            const double followed = since();
            QApplication::processEvents();
            viewer->timeFrames(1, 0.0);
            spdlog::info("demo board-3d: {} in {:.1f} ms, drawn after {:.1f} ms", what, followed, since());
        };
        const QUuid part = example.layout.placements.sorted()[7]->id, track = example.layout.tracks.sorted()[7]->id;
        change("one part moved", [&](Design& now) { return now.layout.placements.edit(part, [](Placement& p) { p.place.at.x += mm; }); });
        change("one track changed", [&](Design& now) { return now.layout.tracks.edit(track, [](Track& t) { t.width *= 2; }); });
        return;
    }
    if (is("-tour")) {
        int steps = 0, wrong = 0;
        const auto expect = [&](bool isRight, const char* what) {
            QApplication::processEvents();
            ++steps;
            if (!isRight) {
                ++wrong;
                spdlog::error("demo board-3d: {}", what);
            }
        };
        const auto run = [this](const char* id) {
            m_registry->action(QString::fromLatin1(id))->trigger();
            QApplication::processEvents();
        };
        const Placement placed = *example.layout.placements.sorted()[7];
        const auto along = [&] { // where its body is
            const doc::Body* body = d->solid().model().body(doc::boardPartId(solidFeature(), solidKey(placed.path, placed.component)));
            return body ? body->shape.Location().Transformation().TranslationPart().X() : 0.0;
        };
        const auto hidden = [this] { return !m_registry->action(QStringLiteral("board.solid"))->isVisible(); };

        const double start = along();
        const auto moved = [&](double by) { return std::abs(along() - start - by) < 1e-6; };
        d->transact(tr("Move"), [&](Design& now) { return now.layout.placements.edit(placed.id, [](Placement& p) { p.place.at.x += 3 * mm; }); });
        expect(moved(3), "a part moved in the layout does not move here");
        run("edit.undo");
        expect(moved(0), "undo does not take it back");
        run("edit.redo");
        expect(moved(3), "redo does not move it again");

        const QPointF middle = QRectF(viewer->rect()).center();
        for (const auto type : {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            const bool press = type == QEvent::MouseButtonPress;
            QMouseEvent e(type, middle, viewer->mapToGlobal(middle), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton, press ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
            QApplication::sendEvent(viewer, &e);
            QApplication::processEvents();
        }
        expect(viewer->selection().size() == 1, "a click in the middle of the board picks nothing");
        expect(page->pick(placed.component) && page->picked() == placed.component, "a part cannot be picked");
        run("board.solid.reveal");
        expect(!page->isVisible() && m_activeView->board()->layout()->selection() == QList<QUuid>{placed.id}, "the layout does not show the picked part");
        d->transact(tr("Move"), [&](Design& now) { return now.layout.placements.edit(placed.id, [](Placement& p) { p.place.at.x += 2 * mm; }); });
        run("board.solid");
        expect(page->isVisible() && moved(5), "coming back does not show what has changed in between");

        run("board.solid.copper");
        expect(!printShown().copper, "the copper is not switched off");
        run("board.solid.copper");
        expect(printShown().copper, "the copper is not switched on again");
        run("evaluate.measure");
        expect(m_command && page->isVisible(), "nothing can be measured");
        finishCommand(false);
        run("view.section");
        expect(m_command != nullptr, "the section view does not start");
        finishCommand(true);
        expect(view->section().has_value(), "the board is not cut");
        run("view.section");
        expect(!view->section(), "the cut stays");

        static const QTemporaryDir folder; // removed when the app closes
        const QString card = folder.filePath(QStringLiteral("card.blpcb"));
        expect(python::writeDocument(*d, card, nullptr), "it is not saved");
        assembly::AssemblyDocument* box = newAssembly();
        insertComponent(card);
        finishCommand(false);
        expect(box->model().components.size() == 1 && box->model().components.front().part->bodies.size() == d->solid().model().bodies.size(), "the board does not go into an assembly");
        run("edit.undo");
        expect(box->model().components.empty(), "undo does not take the board out");
        run("edit.redo");
        expect(box->model().components.size() == 1, "redo does not put the board back");

        expect(!hidden() && modelFilter().contains(QLatin1String("*.blpcb")), "boards are not offered");
        Settings::global().set("ui.previewBoards", false);
        offerPreviews();
        expect(hidden() && !modelFilter().contains(QLatin1String("*.blpcb")), "boards are offered with their preview switched off");
        Settings::global().set("ui.previewBoards", true);
        offerPreviews();
        NewDrawingChoice choice;
        choice.model = card;
        drawing::DrawingDocument* drawn = createDrawing(choice);
        expect(drawn && drawn->model().sheets.front().views.size() >= 3, "no drawing is made of it");
        spdlog::info("demo board-3d: {} steps, {} wrong", steps, wrong);
    } else if (is("-below")) {
        lookAtBoard(*viewer, true);
    } else if (is("-near")) {
        viewer->zoomBy(4.0);
    } else if (is("-bare")) {
        for (const char* id : {"board.solid.copper", "board.solid.print"}) {
            m_registry->trigger(QString::fromLatin1(id));
        }
    } else if (is("-section")) {
        doc::SectionSpec cut;
        cut.reference = doc::SectionSpec::Top;
        cut.flip = true; // the back half stays
        for (const Component& c : example.circuit.components) {
            for (const Placement* p : example.layout.placements.sorted()) {
                if (p->component == c.id && c.footprint == QLatin1String("Socket") && !p->place.bottom && cut.offset == 0.0) {
                    cut.offset = planar::toMm(p->place.at.y);
                }
            }
        }
        view->setSection(cut);
        viewer->fitAll();
        viewer->zoomBy(1.8);
    } else if (is("-colors")) {
        d->transact(tr("Solder Mask and Print"), [](Design& now) {
            now.layout.stack.openVias = true;
            now.layout.stack.maskColor = QColor(0xf2, 0xf2, 0xee);
            now.layout.stack.printColor = QColor(0x18, 0x18, 0x1a);
            return true;
        });
        QTimer::singleShot(0, this, [this] { m_registry->trigger("board.colors"); });
    } else if (is("-box") || is("-box-moved") || is("-drawing")) {
        static const QTemporaryDir folder; // removed when the app closes
        const QString card = folder.filePath(QStringLiteral("card.blpcb")), file = folder.filePath(QStringLiteral("box.blasm"));
        QString error;
        if (!python::writeDocument(*d, card, &error)) {
            spdlog::error("demo board-3d: {}", error.toStdString());
            return;
        }
        const planar::Bounds edge = example.form.shape->board.bounds();
        const double x0 = planar::toMm(edge.low.x), y0 = planar::toMm(edge.low.y), x1 = planar::toMm(edge.high.x), y1 = planar::toMm(edge.high.y);
        constexpr double kUnder = 6, kWall = 2, kHigh = 24;
        // A tray with a post below each hole of the board.
        TopoDS_Shape tray = BRepAlgoAPI_Cut(BRepPrimAPI_MakeBox(gp_Pnt(x0 - 1 - kWall, y0 - 1 - kWall, -kUnder - kWall), gp_Pnt(x1 + 1 + kWall, y1 + 1 + kWall, kHigh - kUnder)).Shape(),
                                            BRepPrimAPI_MakeBox(gp_Pnt(x0 - 1, y0 - 1, -kUnder), gp_Pnt(x1 + 1, y1 + 1, kHigh)).Shape()).Shape();
        for (const gp_Pnt2d at : {gp_Pnt2d(x0 + 4, y0 + 4), gp_Pnt2d(x1 - 4, y0 + 4), gp_Pnt2d(x1 - 4, y1 - 4), gp_Pnt2d(x0 + 4, y1 - 4)}) {
            const gp_Ax2 post(gp_Pnt(at.X(), at.Y(), -kUnder), gp::DZ());
            tray = BRepAlgoAPI_Fuse(tray, BRepPrimAPI_MakeCylinder(post, 3.2, kUnder)).Shape();
            tray = BRepAlgoAPI_Cut(tray, BRepPrimAPI_MakeCylinder(post, 1.25, kUnder)).Shape();
        }
        const TopoDS_Shape screw = BRepAlgoAPI_Fuse(BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, -6), gp::DZ()), 1.25, 6.0).Shape(), BRepPrimAPI_MakeCylinder(2.75, 2.5).Shape()).Shape();
        assembly::AssemblyModel model;
        assembly::PartCache cache;
        const auto put = [&](const QString& path) -> assembly::Component& {
            assembly::Component c;
            c.file = path;
            c.name = assembly::componentName(model, path);
            model.components.push_back(c);
            return model.components.back();
        };
        put(savedShape(tray, QStringLiteral("tray"), QColor(0x5b, 0x6b, 0x7c), folder.path())).fixed = true;
        put(card).fixed = true;
        const QString screwFile = savedShape(screw, QStringLiteral("screw"), QColor(0xc8, 0xcc, 0xd2), folder.path());
        for (int i = 0; i < 4; ++i) {
            put(screwFile).placement.position = gp_XYZ(30.0 * i, -30, 20);
        }
        assembly::rebuild(model, cache, folder.path());
        // Each screw goes into a hole of the board and lies on its top.
        const auto face = [&](std::size_t component, const std::function<bool(const TopoDS_Face&, const std::string&)>& pick) {
            for (const doc::Body& body : model.components[component].part->bodies) {
                for (const auto& [shape, name] : body.named.faces) {
                    if (pick(shape, name)) {
                        return assembly::MateRef{.kind = assembly::MateRef::Kind::Face, .component = model.components[component].id, .face = kernel::referenceTo(body.named, shape)};
                    }
                }
            }
            return assembly::MateRef{};
        };
        const auto flatAt = [](double z, double way) {
            return [=](const TopoDS_Face& f, const std::string&) {
                const auto plane = kernel::planeOfFace(f);
                return plane && std::abs(plane->Location().Z() - z) < 1e-6 && plane->Axis().Direction().Z() * way > 0.9;
            };
        };
        for (std::size_t i = 0; i < 4; ++i) {
            const auto hole = solidKey({}, example.circuit.components[example.circuit.components.size() - 4 + static_cast<qsizetype>(i)].id);
            const auto join = [&](assembly::MateType type, const assembly::MateRef& a, const assembly::MateRef& b) {
                assembly::Mate m;
                m.type = type;
                m.name = assembly::mateName(model, type);
                m.refs = {a, b};
                assembly::orient(model, m);
                model.mates.push_back(m);
            };
            join(assembly::MateType::Concentric, face(2 + i, [](const TopoDS_Face& f, const std::string&) { return !kernel::planeOfFace(f); }),
                 face(1, [&](const TopoDS_Face&, const std::string& name) { return kernel::boardRole(name) == hole; }));
            join(assembly::MateType::Coincident, face(2 + i, flatAt(0, -1)), face(1, [](const TopoDS_Face&, const std::string& name) { return kernel::boardRole(name) == "top"; }));
        }
        assembly::rebuild(model, cache, folder.path());
        for (const assembly::Mate& m : model.mates) {
            if (m.state != assembly::MateState::Ok) {
                spdlog::error("demo board-3d: {}: {}", m.name.toStdString(), m.message.toStdString());
            }
        }
        if (!assembly::saveAssembly(model, file, &error)) {
            spdlog::error("demo board-3d: {}", error.toStdString());
            return;
        }
        DocumentView* board = m_activeView;
        openFile(file);
        if (is("-box-moved")) { // two screws' holes and a socket elsewhere; the assembly follows when the board is saved
            d->transact(tr("Move"), [&](Design& now) {
                for (const Placement* p : example.layout.placements.sorted()) {
                    const Component* c = board::component(now.circuit, p->component);
                    if (c && (c->footprint == QLatin1String("Socket") || c->reference == QLatin1String("MH3"))) {
                        now.layout.placements.edit(p->id, [](Placement& moved) { moved.place.at = moved.place.at + Point{-6 * mm, -2 * mm}; });
                    }
                }
                return true;
            });
            saveDocument(board, false);
        } else if (is("-drawing")) {
            NewDrawingChoice choice;
            choice.model = file;
            if (drawing::DrawingDocument* made = createDrawing(choice)) { // with what is on the board in its list of parts
                made->transact(tr("Bill of Materials"), [](drawing::DrawingModel& m) {
                    drawing::Sheet& sheet = m.sheets.front();
                    QUuid of;
                    std::erase_if(sheet.annotations, [&](const drawing::Annotation& a) {
                        const bool list = a.type == drawing::AnnotationType::Table && a.bom;
                        of = list ? a.view : of;
                        return list || a.type == drawing::AnnotationType::Balloon;
                    });
                    drawing::addBom(m, sheet, of, assembly::BomKind::WithBoards);
                    drawing::autoBalloons(m, sheet, of);
                    return true;
                });
            }
        }
        if (activeAssembly()) {
            render::OcctViewer* shown = m_activeView->viewer();
            lookAtBoard(*shown);
        }
    }
}

} // namespace bl::ui
