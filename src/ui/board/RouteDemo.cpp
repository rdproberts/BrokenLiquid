// Tracks drawn and dragged by hand on a small board: --smoke-demo hand-routing. -stop: what is in the way stops the track.
// -drag: a piece is being dragged. -broken: a track drawn with the rules switched off. -tour: goes through all commands with
// the mouse and the keys, and writes into the log what did not do what it should.

#include "board/HandRoute.h"
#include "core/Settings.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/InteractiveCommand.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"
#include "ui/board/LayoutView.h"

#include <QApplication>
#include <QCheckBox>
#include <QComboBox>
#include <QFileInfo>
#include <QKeyEvent>
#include <QMouseEvent>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace bl::ui {
namespace {

using planar::Point;

constexpr planar::Length mm = planar::kPerMm;

void mouse(LayoutView* view, Point at, QEvent::Type type) {
    const QPointF pixel = view->toPixel({planar::toMm(at.x), planar::toMm(at.y)});
    QMouseEvent e(type, pixel, view->mapToGlobal(pixel), type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                  type == QEvent::MouseButtonPress || type == QEvent::MouseButtonDblClick ? Qt::LeftButton : Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(view, &e);
}
void click(LayoutView* view, Point at) {
    for (const auto type : {QEvent::MouseMove, QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) mouse(view, at, type);
}
void drag(LayoutView* view, Point from, Point to) {
    mouse(view, from, QEvent::MouseMove);
    mouse(view, from, QEvent::MouseButtonPress);
    mouse(view, {(from.x + to.x) / 2, (from.y + to.y) / 2}, QEvent::MouseMove);
    mouse(view, to, QEvent::MouseMove);
    mouse(view, to, QEvent::MouseButtonRelease);
}
void press(LayoutView* view, int key) {
    QKeyEvent down(QEvent::KeyPress, key, Qt::NoModifier), up(QEvent::KeyRelease, key, Qt::NoModifier);
    QApplication::sendEvent(view, &down);
    QApplication::sendEvent(view, &up);
}

} // namespace

void MainWindow::runRouteDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    runScriptDemo(QStringLiteral("python-file:") + QFileInfo(QStringLiteral("tests/electrical/hand_routing.py")).absoluteFilePath());
    LayoutView* view = activeLayout();
    if (!view) {
        spdlog::error("demo routing: no board is shown");
        return;
    }
    board::BoardDocument* d = view->document();
    view->setSnapping({}); // and not as the last demo left it
    view->changeLook([](board::Look& look) {
        board::show(board::LayoutPreset::All, look);
        look.active = board::sceneLayer(board::Layer{});
        look.fromBelow = false;
    });
    QApplication::processEvents();
    const auto run = [this](const char* id) {
        updateBoardCommands();
        m_registry->action(QString::fromLatin1(id))->trigger();
        QApplication::processEvents();
    };
    const auto set = [this](const char* name, bool on) {
        if (auto* box = m_panel->findChild<QCheckBox*>(QString::fromLatin1(name))) box->setChecked(on);
    };
    const auto track = [&](const QUuid& id) {
        const board::Track* t = d->design().layout.tracks.find(id);
        return t ? *t : board::Track();
    };
    const Point drive{6 * mm, 8 * mm}, last{32 * mm, 6 * mm}; // the pads that are not joined yet
    const auto straight = [&] { // the long piece of GND on the top, which has a round corner at one end
        board::Track found;
        for (const board::Track& t : d->design().layout.tracks) {
            if (!t.over && !t.layer.bottom && board::lengthOf(t.to - t.from) > board::lengthOf(found.to - found.from)) found = t;
        }
        return found;
    };
    const auto middle = [](const board::Track& t) { return Point{(t.from.x + t.to.x) / 2, (t.from.y + t.to.y) / 2}; };

    if (demo == QLatin1String("hand-routing")) {
        run("board.track");
        click(view, drive);
        press(view, Qt::Key_Tab);
        click(view, {10 * mm, 4 * mm});
        press(view, Qt::Key_V);
        mouse(view, {27 * mm, 5 * mm}, QEvent::MouseMove);
    } else if (demo.endsWith(QLatin1String("-stop"))) {
        run("board.track");
        click(view, drive);
        mouse(view, {12 * mm, 16 * mm}, QEvent::MouseMove);
        mouse(view, {20 * mm, 9 * mm}, QEvent::MouseMove);
    } else if (demo.endsWith(QLatin1String("-drag"))) {
        run("board.track.drag");
        const board::Track piece = straight();
        mouse(view, middle(piece), QEvent::MouseMove);
        mouse(view, middle(piece), QEvent::MouseButtonPress);
        mouse(view, middle(piece) + Point{-mm / 2, mm / 2}, QEvent::MouseMove);
    } else if (demo.endsWith(QLatin1String("-broken"))) {
        run("board.track");
        set("RouteRules", false);
        click(view, drive);
        press(view, Qt::Key_Tab);
        click(view, {22 * mm, 14 * mm});
        mouse(view, {22 * mm, 14 * mm}, QEvent::MouseButtonDblClick);
        finishCommand(false);
        const auto marked = std::ranges::count_if(d->design().layout.tracks, &board::Track::overrideRule);
        spdlog::info("demo routing: {} pieces are marked", marked);
    } else if (demo.endsWith(QLatin1String("-tour"))) {
        int steps = 0, wrong = 0;
        const auto expect = [&](bool isRight, const char* what) {
            QApplication::processEvents();
            ++steps;
            if (!isRight) {
                ++wrong;
                spdlog::error("demo routing: {}", what);
            }
        };
        const auto pieces = [&] { return d->design().layout.tracks.size(); };
        const auto vias = [&] { return d->design().layout.vias.size(); };
        const auto open = [&] { return d->continuity().open().size(); };
        const auto before = d->design().layout;

        updateBoardCommands();
        QHash<QKeySequence, QString> keys;
        for (const QAction* action : view->actions()) {
            if (action->isEnabled() && !action->shortcut().isEmpty()) {
                expect(!keys.contains(action->shortcut()), ("one key for two commands: " + action->shortcut().toString()).toUtf8().constData());
                keys.insert(action->shortcut(), action->text());
            }
        }

        run("board.track");
        click(view, {46 * mm, 15 * mm});
        press(view, Qt::Key_Backspace);
        expect(m_command && !m_command->canRedo() && pieces() == before.tracks.size(), "a click beside all copper begins a track");
        click(view, drive);
        press(view, Qt::Key_Tab);
        click(view, {10 * mm, 4 * mm});
        press(view, Qt::Key_V);
        press(view, Qt::Key_V); // and back to the top, without one more via
        click(view, {20 * mm, 4 * mm});
        expect(pieces() == before.tracks.size() && vias() == before.vias.size(), "the board is changed before the track is finished");
        press(view, Qt::Key_Backspace);
        click(view, {24 * mm, 4 * mm});
        click(view, last);
        expect(open() == 0, "a click on the last pad does not finish the track");
        expect(vias() == before.vias.size() + 1, "V does not put one via");
        expect(m_command && m_command->id() == QLatin1String("board.track"), "the tool is gone after one track");
        expect(std::ranges::none_of(d->design().layout.tracks, &board::Track::overrideRule), "a track breaks a rule");
        if (m_command) m_command->undo();
        expect(d->design().layout == before, "one undo does not take the whole track away");
        if (m_command) m_command->redo();
        expect(open() == 0, "redo does not bring it back");
        if (m_command) m_command->undo();

        click(view, drive);
        mouse(view, {20 * mm, 9 * mm}, QEvent::MouseMove); // a pad of the other net is in the way
        const auto text = view->layout().route ? view->layout().route->text : QString();
        expect(!text.isEmpty(), "nothing says why the track stops");
        expect(m_command && m_command->escapePressed() && m_command && !m_command->escapePressed(), "Esc does not give up the track first and then the tool");
        click(view, drive);
        click(view, {6 * mm, 20 * mm});
        expect(m_command && m_command->enterPressed() && pieces() == before.tracks.size() + 1, "Enter does not end the track");
        finishCommand(false);
        d->undo();

        // A piece with a round corner at its end.
        run("board.track.drag");
        const board::Track piece = straight();
        const qsizetype bends = std::ranges::count_if(d->design().layout.tracks, [](const board::Track& t) { return t.over.has_value(); });
        drag(view, middle(piece), middle(piece) + Point{-mm / 2, mm / 2});
        const board::Track slid = track(piece.id);
        expect(slid.from != piece.from && slid.to != piece.to, "a piece is not dragged");
        const Point a = piece.to - piece.from, b = slid.to - slid.from;
        expect(std::abs(double(a.x) * double(b.y) - double(a.y) * double(b.x)) < 20.0 * board::lengthOf(a), "a piece turns while it is slid");
        expect(std::ranges::count_if(d->design().layout.tracks, [](const board::Track& t) { return t.over.has_value(); }) == bends, "a round corner is lost");
        expect(open() == 1, "dragging opens a connection");
        if (m_command) m_command->undo();
        expect(d->design().layout == before, "undo does not bring the piece back");
        const board::Via via = *d->design().layout.vias.begin();
        drag(view, via.at, {22 * mm, 20 * mm});
        expect(d->design().layout.vias.find(via.id)->at == Point{22 * mm, 20 * mm} && open() == 1, "a via does not take its tracks along");
        const auto moved = d->design().layout;
        drag(view, {22 * mm, 20 * mm}, drive);
        expect(d->design().layout == moved, "a via goes onto another net");
        finishCommand(false);
        d->undo();

        view->setSelection({straight().id});
        run("board.track.trim");
        expect(pieces() == 0 && vias() == 0 && open() == 2, "Delete to Branch does not go from pad to pad");
        d->undo();
        view->setSelection({straight().id});
        run("board.track.remove");
        expect(pieces() == 0 && vias() == 0, "Delete Whole Track leaves something");
        d->undo();
        view->setSelection({straight().id});
        eraseOnBoard();
        expect(pieces() == before.tracks.size() - 1, "the key Delete does not take a track away");
        d->undo();
        expect(d->design().layout == before, "the board is not what it was");
        spdlog::info("demo routing: {} steps, {} wrong", steps, wrong);
    }
}

} // namespace bl::ui
