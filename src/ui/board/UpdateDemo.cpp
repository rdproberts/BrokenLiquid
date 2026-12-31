// The layout follows the circuit: --smoke-demo layout-update. A board with copper, and a circuit that has been worked on since:
// parts are new, gone, changed and numbered again, and a net has been parted. The dialog is open, with the pins of the parted net
// looked at. -new: with the new parts looked at. -gone: a part that is gone, and its tracks are to be taken away. -compare: only the
// list. -bar: before the dialog, with the line in the status bar. -done: after the update, with what was left unclear selected.
// -30 and -300: so many new parts beside the board. -again: 30 more, where 30 are waiting already. -tour: works the dialog and the
// line of the status bar, and writes into the log what did not do what it should.

#include "bench/ExampleBoard.h"
#include "bench/UpdateFixture.h"
#include "board/BoardDocument.h"
#include "board/CopperFill.h"
#include "board/LayoutUpdate.h"
#include "core/Settings.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"
#include "ui/board/BoardPage.h"
#include "ui/board/LayoutView.h"
#include "ui/board/UpdateDialog.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QPushButton>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <functional>

namespace bl::ui {
namespace {

UpdateDialog* openDialog() {
    for (QWidget* widget : QApplication::topLevelWidgets()) {
        if (auto* shown = qobject_cast<UpdateDialog*>(widget); shown && shown->isVisible()) {
            return shown;
        }
    }
    return nullptr;
}

// Everything the dialog can do, by its own widgets. `button` is the one in the status bar.
void tourOfUpdate(board::BoardDocument& d, QToolButton* button, const std::function<void(bool)>& command) {
    int steps = 0, wrong = 0;
    const auto expect = [&](bool good, const char* what) {
        ++steps;
        if (!good) {
            ++wrong;
            spdlog::error("demo update tour: {}", what);
        }
    };
    const auto during = [&](const std::function<void(UpdateDialog&)>& act) { // done once the dialog is there
        QTimer::singleShot(0, button, [&expect, act] {
            UpdateDialog* dialog = openDialog();
            expect(dialog != nullptr, "no dialog");
            if (dialog) {
                act(*dialog);
            }
        });
    };
    const auto line = [](UpdateDialog& dialog, const char* start) -> QTreeWidgetItem* {
        const auto found = dialog.findChild<QTreeWidget*>()->findItems(QString::fromLatin1(start), Qt::MatchStartsWith | Qt::MatchRecursive);
        return found.isEmpty() ? nullptr : found.front();
    };
    const auto press = [](UpdateDialog& dialog, const char* text) {
        for (QPushButton* one : dialog.findChildren<QPushButton*>()) {
            if (one->text().remove(QLatin1Char('&')) == QString::fromUtf8(text) && one->isEnabled()) {
                one->click();
                return true;
            }
        }
        return false;
    };
    const auto valueOnBoard = [&](const char* reference) {
        const auto& all = d.design().layout.placements;
        const auto p = std::ranges::find_if(all, [&](const board::Placement& one) { return one.taken->reference == QLatin1String(reference); });
        return p == all.end() ? QString() : p->taken->value;
    };
    const board::Layout before = d.design().layout;
    const auto count = d.comparison().list.size();
    const auto shown = [&] { return button->isVisible() ? button->text() : QString(); };
    expect(shown() == QStringLiteral("Layout: %1 differences").arg(count), "the status bar does not say how many");

    during([&](UpdateDialog& dialog) {
        expect(d.design().layout.placements.size() != before.placements.size(), "the board does not show what would come");
        expect(press(dialog, "Cancel"), "no Cancel");
    });
    button->click();
    expect(d.design().layout == before && !d.previewing(), "Cancel left something behind");

    during([&](UpdateDialog& dialog) {
        expect(d.design().layout == before, "the comparison changes the board");
        during([&](UpdateDialog& next) { next.reject(); });
        expect(press(dialog, "Update…"), "no Update…");
    });
    command(true);
    expect(d.design().layout == before, "the comparison left something behind");

    during([&](UpdateDialog& dialog) {
        QTreeWidgetItem* value = line(dialog, "R3: ");
        expect(value != nullptr, "no line about R3");
        if (value) {
            value->setCheckState(0, Qt::Unchecked);
            QApplication::processEvents();
            expect(value->parent()->checkState(0) == Qt::PartiallyChecked, "the heading does not show that one is out");
        }
        expect(valueOnBoard("R3") == QLatin1String("10k") && valueOnBoard("R16") == QLatin1String("100R"), "the board does not follow the ticks");
        expect(press(dialog, "Update"), "no Update");
    });
    command(false);
    const board::Layout most = d.design().layout;
    expect(valueOnBoard("R3") == QLatin1String("10k") && valueOnBoard("R16") == QLatin1String("100R"), "not what was ticked");
    expect(!d.comparison().agrees() && d.comparison().list.front().text.startsWith(QLatin1String("R3: ")), "R3 is not asked again");
    d.undo();
    expect(d.design().layout == before, "it was more than one step");
    d.redo();
    expect(d.design().layout == most, "not the same again");

    during([&](UpdateDialog& dialog) {
        dialog.takeTracks(true);
        expect(press(dialog, "Update"), "no Update for the last line");
    });
    command(false);
    expect(valueOnBoard("R3") == QLatin1String("4k7"), "R3 did not follow");
    expect(d.comparison().list.size() == 1 && shown() == QLatin1String("Layout: 1 difference"), "more is left than the track between two nets");
    d.undo();
    d.undo();
    expect(d.design().layout == before && shown() == QStringLiteral("Layout: %1 differences").arg(count), "undo did not bring all back");
    spdlog::info("demo update tour: {} steps, {} wrong", steps, wrong);
}

} // namespace

void MainWindow::runUpdateDemo(const QString& demo) {
    Settings::global().set("ui.previewBoards", true);
    Settings::global().set("board.fill.auto", true);
    offerPreviews();
    board::BoardDocument* d = newBoard();
    const auto is = [&](const char* end) { return demo.endsWith(QLatin1String(end)); };
    const int fresh = is("-300") ? 300 : is("-30") || is("-again") ? 30 : 0;
    d->transact(tr("Example"), [&](board::Design& now) {
        now = fresh > 0 ? bench::withoutLast(28 + fresh, 28) : bench::exampleBoard();
        return true;
    });
    LayoutView* view = m_activeView->board()->layout();
    view->changeLook([&](board::Look& look) { // and not as the last demo left it
        board::show(board::LayoutPreset::All, look);
        look.fromBelow = false;
        for (board::LayerLook& layer : look.layers) {
            if (layer.layer == board::sceneLayer(board::Extra::OpenLines)) layer.visible = fresh == 0 && is("-done");
        }
    });
    QElapsedTimer clock;
    clock.start();
    if (fresh == 0) {
        d->transact(tr("Work on the circuit"), [](board::Design& now) {
            bench::workOn(now);
            return true;
        });
    } else if (is("-again")) { // the first 30 are waiting beside the board already
        d->transact(tr("Example"), [&](board::Design& now) {
            now = board::LayoutUpdate(now).apply({}).design;
            bench::addParts(now, 30);
            return true;
        });
    }
    m_activeView->board()->showLayout(true);
    d->copper().fill();
    QApplication::processEvents();
    clock.restart();
    const board::LayoutUpdate update(d->design());
    const double compared = static_cast<double>(clock.nsecsElapsed()) / 1e6;
    clock.restart();
    const auto result = update.apply({});
    spdlog::info("demo update: {} differences found in {:.1f} ms, {} done in {:.1f} ms, {} placed, {} pieces of copper unclear", update.comparison().list.size(), compared,
                 result.done.size(), static_cast<double>(clock.nsecsElapsed()) / 1e6, result.placed.size(), result.unclear.size());
    for (const board::LayoutDifference& one : update.comparison().list) {
        spdlog::info("demo update: {}", one.text.toStdString());
    }
    if (is("-tour")) {
        tourOfUpdate(*d, m_statusLayout, [this](bool onlyLook) { updateFromSchematic(onlyLook); });
        return;
    }
    if (is("-bar")) {
        view->fit();
        return;
    }
    QTimer::singleShot(0, this, [this, demo, is, d] {
        UpdateDialog* dialog = openDialog();
        if (!dialog) {
            spdlog::error("demo update: no dialog");
            return;
        }
        using Kind = board::LayoutDifference::Kind;
        dialog->takeTracks(is("-gone"));
        const Kind kind = is("-new") || is("-30") || is("-300") || is("-again") ? Kind::NewPart : is("-gone") ? Kind::GonePart : Kind::Pins;
        if (!dialog->goTo(kind)) {
            spdlog::error("demo update: no line of that kind");
        }
        d->copper().fill();
        if (is("-done")) {
            dialog->accept();
        }
    });
    updateFromSchematic(is("-compare"));
    if (is("-done")) {
        d->copper().fill();
        QApplication::processEvents();
    }
}

} // namespace bl::ui
