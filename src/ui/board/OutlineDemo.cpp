// The outline of a board as a sketch: --smoke-demo board-outline. The layout with its holes, a keep-out, a limit for the
// height, and a part and a track over the edge. -sketch: the outline open in the sketch editor, with the parts behind it.
// -keepout: a keep-out open there. -faults: what is wrong with an outline. -start, -start-dxf, -start-face: the
// quick starts. -many: 2,000 parts, and how long opening the sketch and moving the edge take. -steps: edits, Cancel, Exit
// Sketch and Undo one after the other, with what came of each in the log.

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyRebuild.h"
#include "bench/LayoutFixture.h"
#include "board/BoardDocument.h"
#include "board/FormEdit.h"
#include "core/Settings.h"
#include "drawing/Output.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/SketchEditor.h"
#include "ui/board/BoardPage.h"
#include "ui/board/LayoutView.h"
#include "ui/board/OutlineDialog.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>

#include <QApplication>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QTimer>

#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

using sketch::ConstraintType;

std::shared_ptr<sketch::Sketch> shared(sketch::Sketch s) { return std::make_shared<sketch::Sketch>(std::move(s)); }

sketch::Sketch box(double x0, double y0, double x1, double y1) {
    sketch::Sketch s;
    const auto [bottom, right, top, left] = sketch::addRectangle(s, {x0, y0}, {x1, y1});
    const sketch::Id across = s.addDimension(ConstraintType::Distance, {left, right}, x1 - x0), up = s.addDimension(ConstraintType::Distance, {bottom, top}, y1 - y0);
    s.constraint(across)->labelX = (x0 + x1) / 2, s.constraint(across)->labelY = y0 - 2.0;
    s.constraint(up)->labelX = x1 + 3.0, s.constraint(up)->labelY = (y0 + y1) / 2;
    sketch::solve(s);
    return s;
}

} // namespace

void MainWindow::runOutlineDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    const bool many = demo.endsWith(QLatin1String("-many"));
    constexpr planar::Length mm = planar::kPerMm;
    board::BoardDocument* d = newBoard();
    board::Design design = bench::boardOf(many ? 2'000 : 24);
    bench::route(design, many ? 20'000 : 60);
    bench::dress(design);
    const planar::Point aside{16 * mm, 9 * mm};
    d->transact(tr("Example"), [&](board::Design& now) {
        now.circuit = design.circuit;
        now.symbols = design.symbols;
        now.footprints = design.footprints;
        for (const board::Placement& p : design.layout.placements) {
            board::Placement moved = p;
            moved.place.at = p.place.at + aside;
            now.layout.placements.put(moved);
        }
        QSet<QUuid> longWays; // nets that would only cross the picture
        for (const board::Track& t : design.layout.tracks) {
            if (!many && std::hypot(planar::toMm(t.to.x - t.from.x), planar::toMm(t.to.y - t.from.y)) > 6.0) {
                longWays.insert(t.net);
            }
        }
        for (board::Track t : design.layout.tracks) {
            if (longWays.contains(t.net)) {
                continue;
            }
            t.from = t.from + aside;
            t.to = t.to + aside;
            if (t.over) {
                t.over = *t.over + aside;
            }
            now.layout.tracks.put(t);
        }
        for (board::Via v : design.layout.vias) {
            if (longWays.contains(v.net)) {
                continue;
            }
            v.at = v.at + aside;
            now.layout.vias.put(v);
        }
        return true;
    });
    planar::Bounds parts;
    for (const board::Placement& p : d->design().layout.placements) {
        parts.add(p.place.at);
    }
    // The last column stands half over the edge.
    const board::RectangleForm form{.width = many ? parts.high.x + 16 * mm : parts.high.x + 1'500'000, .height = parts.high.y + 14 * mm, .radius = 4 * mm};
    sketch::Sketch outline = board::rectangleOf(form);
    const double height = planar::toMm(form.height);
    sketch::addSlot(outline, {6.0, 0.35 * height}, {6.0, 0.65 * height}, 1.5);
    if (demo.endsWith(QLatin1String("-faults"))) {
        outline.addCircle(planar::toMm(form.width) - 1.0, 0.83 * height, 1.6); // over the edge
        outline.addLine(38, height - 10, 52, height - 10);                    // a cut-out that is not closed
        outline.addLine(52, height - 10, 52, height - 3);
        outline.addLine(52, height - 3, 40, height - 3);
    }
    QString why;
    if (!board::startForm(*d, tr("Example"), {.sketch = shared(std::move(outline))}, &why)) {
        spdlog::error("demo outline: {}", why.toStdString());
    }
    board::KeepOut noCopper;
    noCopper.name = QStringLiteral("Antenna");
    noCopper.parts = false;
    const QUuid antenna = board::putKeepOut(*d, noCopper, shared(box(14, height - 9, 34, height - 1)), &why);
    board::KeepOut low;
    low.name = QStringLiteral("Below the cover");
    low.tracks = low.vias = low.areas = false;
    low.height = 3 * mm;
    board::setSide(low, QStringLiteral("top"));
    const QUuid cover = board::putKeepOut(*d, low, shared(box(22, 3, 46, 26)), &why);
    if (antenna.isNull() || cover.isNull()) {
        spdlog::error("demo outline: {}", why.toStdString());
    }
    BoardPage* page = m_activeView->board();
    LayoutView* view = page->layout();
    view->changeLook([](board::Look& look) {
        board::show(board::LayoutPreset::All, look);
        look.fromBelow = false;
        for (board::LayerLook& l : look.layers) { // not all of it is joined here
            l.visible = l.visible && l.layer != board::sceneLayer(board::Extra::OpenLines);
        }
    });
    page->showLayout(true);
    QApplication::processEvents();
    view->fit();
    for (const board::Finding& f : d->problems()) {
        spdlog::info("demo outline: {}", f.text.toStdString());
    }
    if (many) {
        QElapsedTimer clock;
        clock.start();
        d->form().transact(tr("Example"), [&](doc::PartModel& m) {
            sketch::Sketch& s = m.sketch(d->design().form.outline)->sketch;
            for (const sketch::Constraint c : s.constraints()) {
                if (c.type == ConstraintType::Distance && std::abs(c.value - planar::toMm(form.width)) < 1e-6) {
                    s.constraint(c.id)->value -= 30.0;
                    break;
                }
            }
            sketch::solve(s);
            return true;
        });
        QApplication::processEvents();
        spdlog::info("demo outline: the edge moved in {:.1f} ms, {} now outside", static_cast<double>(clock.nsecsElapsed()) / 1e6, d->outside().size());
        clock.restart();
        editForm(d->design().form.outline);
        QApplication::processEvents();
        spdlog::info("demo outline: the sketch opened in {:.1f} ms", static_cast<double>(clock.nsecsElapsed()) / 1e6);
        return;
    }
    if (demo.endsWith(QLatin1String("-steps"))) {
        const auto check = [](const char* what, bool good) {
            good ? spdlog::info("demo outline: {}: ok", what) : spdlog::error("demo outline: {}: WRONG", what);
        };
        QTemporaryDir folder;
        const QString circle = folder.filePath(QStringLiteral("circle.dxf"));
        if (QFile file(circle); file.open(QIODevice::WriteOnly)) {
            file.write("0\nSECTION\n2\nENTITIES\n0\nCIRCLE\n8\n0\n10\n30\n20\n40\n40\n1.5\n0\nENDSEC\n0\nEOF\n");
        }
        // In the editor, as with the buttons: its first view begins only when its graphics are there.
        const auto draw = [&](const std::function<void()>& begin, bool something) {
            begin();
            QElapsedTimer clock;
            clock.start();
            while (!sketchEditor() && clock.elapsed() < 5000) {
                QApplication::processEvents(QEventLoop::AllEvents, 50);
            }
            return sketchEditor() && page->sketching() && (!something || sketchEditor()->insertOutline(circle));
        };
        const auto holes = [&] { return d->design().form.shape->holes.size(); };
        const auto edit = [&] { editForm(d->design().form.outline); };
        const qsizetype before = holes();
        const qsizetype keepOuts = d->design().layout.keepOuts.size();
        const quint64 revision = d->revision();
        check("the outline opens", draw(edit, true));
        finishCommand(false, true);
        check("Cancel changes nothing", holes() == before && d->revision() == revision && !page->sketching() && !m_command);
        check("the outline opens again", draw(edit, true));
        finishCommand(true);
        check("Exit Sketch keeps the new hole", holes() == before + 1 && !page->sketching());
        d->undo();
        check("one Undo takes it away", holes() == before);
        d->redo();
        check("Redo brings it back", holes() == before + 1);
        check("a keep-out begins", draw([&] { newKeepOut(false); }, false));
        finishCommand(true);
        check("with nothing drawn there is none", d->design().layout.keepOuts.size() == keepOuts && !page->sketching());
        check("a keep-out begins again", draw([&] { newKeepOut(true); }, true));
        finishCommand(true);
        const bool made = d->design().layout.keepOuts.size() == keepOuts + 1;
        const auto sketches = [&] { return static_cast<qsizetype>(d->design().form.sketches->sketches.size()); };
        check("drawn it is there, with its sketch", made && sketches() == keepOuts + 2 && view->selected().size() == 1);
        d->undo();
        check("one Undo takes both away", d->design().layout.keepOuts.size() == keepOuts && sketches() == keepOuts + 1);
        d->undo();
        check("and the next one the hole", holes() == before);
    } else if (demo.endsWith(QLatin1String("-sketch"))) {
        editForm(d->design().form.outline);
    } else if (demo.endsWith(QLatin1String("-keepout"))) {
        editForm(cover);
    } else if (demo.contains(QLatin1String("-start"))) {
        doc::PartModel plate; // with a round hole and one with corners
        plate.bodies.push_back({.name = tr("Cover"), .shape = BRepAlgoAPI_Cut(BRepAlgoAPI_Cut(BRepPrimAPI_MakeBox(gp_Pnt(200, 30, 5), 64.0, 82.0, 3.0).Shape(),
                                                                                              BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(210, 40, 0), gp::DZ()), 2.5, 20.0).Shape()).Shape(),
                                                                             BRepPrimAPI_MakeBox(gp_Pnt(225, 60, 0), 22.0, 14.0, 20.0).Shape()).Shape()});
        auto* dialog = new OutlineDialog(d->design(), {{tr("Cover"), OutlineDialog::flatSides(plate)}}, this);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        if (demo.endsWith(QLatin1String("-dxf"))) {
            QTemporaryDir folder;
            const QString path = folder.filePath(QStringLiteral("front panel.dxf"));
            if (QFile file(path); file.open(QIODevice::WriteOnly)) {
                file.write(drawing::dxfOf(d->design().form.sketch(d->design().form.outline)->sketch));
            }
            dialog->begin(OutlineDialog::From::Dxf, path);
        } else if (demo.endsWith(QLatin1String("-face"))) {
            dialog->begin(OutlineDialog::From::Face);
        }
        dialog->show();
    } else if (!demo.endsWith(QLatin1String("-faults"))) {
        view->setSelection({cover});
    }
}

// The board of an assembly edited in its place: "edit" in 3D, "sketch" its outline, "links" what follows what.
void MainWindow::outlineInPlaceExample(const QString& what) {
    for (auto* view : views()) {
        if (view->assembly()) {
            m_documents->setCurrentWidget(view);
            break;
        }
    }
    const auto* assembly = m_activeView ? m_activeView->assembly() : nullptr;
    if (!assembly) {
        return;
    }
    for (const auto& c : assembly->model().components) {
        if (assembly::partReaderFor(c.file)) {
            editComponent(c.id, false);
            break;
        }
    }
    if (activeBoard() && what == QLatin1String("sketch")) {
        editForm(activeBoard()->design().form.outline);
    } else if (activeBoard() && what == QLatin1String("links")) {
        QTimer::singleShot(0, this, &MainWindow::externalReferences);
    }
}

} // namespace bl::ui
