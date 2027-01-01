// Texts, logos and marks on a board: --smoke-demo board-marks. -text, -logo, -dots: one of them follows the pointer. -below: seen
// from below. -tour: goes through the tools with the mouse, and writes into the log what did not do what it should.

#include "board/Marks.h"
#include "core/Settings.h"
#include "ui/CommandRegistry.h"
#include "ui/DocumentView.h"
#include "ui/InteractiveCommand.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"
#include "ui/board/BoardPage.h"
#include "ui/board/DemoHand.h"
#include "ui/board/LayoutView.h"
#include "ui/board/MarkTools.h"

#include <QComboBox>
#include <QFile>
#include <QFileInfo>
#include <QLineEdit>
#include <QTemporaryDir>

#include <spdlog/spdlog.h>

#include <algorithm>

namespace bl::ui {

using namespace hand;
using planar::Point;

void MainWindow::runMarkDemo(const QString& demo) {
    constexpr planar::Length mm = planar::kPerMm;
    Settings::global().set("ui.previewBoards", true);
    offerPreviews();
    runScriptDemo(QStringLiteral("python-file:") + QFileInfo(QStringLiteral("tests/electrical/board_marks.py")).absoluteFilePath());
    LayoutView* view = activeLayout();
    if (!view) {
        spdlog::error("demo marks: no board is shown");
        return;
    }
    board::BoardDocument* d = view->document();
    view->setSnapping({});
    view->changeLook([&](board::Look& look) {
        board::show(board::LayoutPreset::All, look);
        look.active.reset();
        look.fromBelow = demo.endsWith(QLatin1String("-below"));
    });
    QApplication::processEvents();
    const auto run = [this](const char* id) {
        updateBoardCommands();
        m_registry->action(QString::fromLatin1(id))->trigger();
        QApplication::processEvents();
    };
    const auto write = [this](const QString& words) {
        if (auto* line = m_panel->findChild<QLineEdit*>(QStringLiteral("MarkWords"))) line->setText(words);
    };
    const auto choose = [this](const char* what) { // in the list of marks
        for (QComboBox* box : m_panel->findChildren<QComboBox*>()) {
            if (const int at = box->findText(QString::fromLatin1(what)); at >= 0) {
                box->setCurrentIndex(at);
                emit box->activated(at);
            }
        }
        QApplication::processEvents();
    };
    QTemporaryDir folder;
    const QString file = folder.filePath(QStringLiteral("drop.svg"));
    if (QFile f(file); f.open(QIODevice::WriteOnly)) {
        f.write(R"(<svg xmlns="http://www.w3.org/2000/svg" width="10mm" height="12mm" viewBox="0 0 10 12"><path d="M5 0C8 4 10 6 10 8A5 4 0 0 1 0 8C0 6 2 4 5 0Z"/><circle cx="5" cy="8" r="2"/></svg>)");
    }
    const auto logo = [&] {
        run("board.logo");
        if (auto* tool = qobject_cast<MarkCommand*>(m_command.get())) tool->open(file);
    };

    if (demo.endsWith(QLatin1String("-text"))) {
        run("board.text");
        write(QStringLiteral("Gr\u00F6\u00DFe 5 \u03BCF {date}"));
        mouse(view, {36 * mm, 30 * mm}, QEvent::MouseMove);
    } else if (demo.endsWith(QLatin1String("-logo"))) {
        logo();
        mouse(view, {52 * mm, 34 * mm}, QEvent::MouseMove);
    } else if (demo.endsWith(QLatin1String("-dots"))) {
        run("board.marks");
        choose("Alignment Marks");
        choose("Bottom");
        click(view, {6 * mm, 12 * mm});
        click(view, {66 * mm, 12 * mm});
        mouse(view, {66 * mm, 38 * mm}, QEvent::MouseMove);
    } else if (demo.endsWith(QLatin1String("-tour"))) {
        int steps = 0, wrong = 0;
        const auto expect = [&](bool isRight, const char* what) {
            QApplication::processEvents();
            ++steps;
            if (!isRight) {
                ++wrong;
                spdlog::error("demo marks: {}", what);
            }
        };
        const auto count = [&] { return d->design().layout.drawings.size(); };
        const auto before = d->design().layout;
        const auto only = [&]() -> const board::Drawing* { // what is selected
            const QSet<QUuid> ids = view->selected();
            return ids.size() == 1 ? d->design().layout.drawings.find(*ids.begin()) : nullptr;
        };

        run("board.text");
        write(QString());
        click(view, {36 * mm, 30 * mm});
        expect(count() == before.drawings.size(), "an empty text is put on the board");
        write(QStringLiteral("{name} 7"));
        mouse(view, {36 * mm, 30 * mm}, QEvent::MouseMove);
        expect(view->layout().draft && view->layout().draft->rings.size() > 5, "the text does not follow the pointer");
        click(view, {36 * mm, 30 * mm});
        const board::Drawing* made = only();
        const auto* text = made ? std::get_if<board::PrintText>(&made->print.shape) : nullptr;
        expect(text && text->displayed == QLatin1String("DRIVE 7") && text->at == Point{36 * mm, 30 * mm}, "the text is not where it was clicked");
        click(view, {36 * mm, 27 * mm});
        expect(count() == before.drawings.size() + 2, "a second click does not make a second text");
        write(QStringLiteral("\u6F22"));
        click(view, {36 * mm, 33 * mm});
        expect(count() == before.drawings.size() + 2, "a letter the pen does not know is taken");
        if (m_command) m_command->undo();
        if (m_command) m_command->undo();
        expect(d->design().layout == before, "undo does not take the texts away");
        finishCommand(false);
        expect(!view->layout().draft, "the text still follows the pointer when the tool is gone");

        logo();
        mouse(view, {52 * mm, 34 * mm}, QEvent::MouseMove);
        expect(view->layout().draft && view->layout().draft->rings.size() == 2, "the logo has lost its hole");
        click(view, {52 * mm, 34 * mm});
        finishCommand(false);
        made = only();
        expect(made && std::abs(board::areaOf(made->print).area() / 1e12 - 54.0) < 12.0, "the logo has not the size it should");
        QString why;
        if (made) {
            const QUuid id = made->id;
            d->transact(QStringLiteral("Move"), [&](board::Design& now) { return board::setProperty(now, {id}, QStringLiteral("at.x"), QVariant::fromValue<qint64>(20 * mm), &why); });
            const auto box = board::areaOf(d->design().layout.drawings.find(id)->print).bounds();
            expect(std::abs((box.low.x + box.high.x) / 2 - 20 * mm) < 1000, "the logo cannot be moved by its place");
            d->undo();
            view->setSelection({id});
        }
        eraseOnBoard();
        expect(d->design().layout == before, "the key Delete does not take the logo away");
        d->undo();
        d->undo();

        run("board.marks");
        choose("Alignment Marks");
        choose("Bottom");
        click(view, {6 * mm, 12 * mm});
        click(view, {23 * mm, 22 * mm}); // on a part: that is its top, and the bottom is free
        if (m_command) m_command->deletePressed();
        click(view, {66 * mm, 12 * mm});
        expect(count() == before.drawings.size() && m_command && m_command->canUndo(), "two places are marks already");
        click(view, {66 * mm, 38 * mm});
        expect(count() == before.drawings.size() + 3, "three places do not make three marks");
        click(view, {6 * mm, 12 * mm});
        expect(m_command && !m_command->escapePressed(), "a mark may stand on another");
        if (m_command) m_command->undo();
        expect(d->design().layout == before, "one undo does not take three marks away");

        choose("Tooling Hole");
        const auto holes = [&] { return d->design().form.shape->holes.size(); };
        const auto were = holes();
        click(view, {66 * mm, 12 * mm});
        expect(holes() == were + 1, "a click does not make a hole");
        click(view, {90 * mm, 12 * mm});
        expect(holes() == were + 1, "a hole beside the board is made");
        if (m_command) m_command->undo();
        for (const char* what : {"Name of a Layer", "Table of Layers", "Table of Drills", "Dimensions of the Outline"}) {
            choose(what);
            const auto had = count();
            click(view, {-20 * mm, 20 * mm});
            expect(count() > had, what);
            if (m_command) m_command->undo();
        }
        finishCommand(false);
        expect(d->design().layout == before, "the board is not what it was");
        expect(!view->layout().draft, "a mark still follows the pointer when the tool is gone");

        run("board.labels");
        finishCommand(true);
        expect(std::ranges::all_of(d->design().layout.placements, [](const board::Placement& p) { return p.referenceText && p.valueText; }), "a part has no labels");
        spdlog::info("demo marks: {} steps, {} wrong", steps, wrong);
    }
}

} // namespace bl::ui
