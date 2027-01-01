// The harness view of a drawing: --smoke-demo harness-arrange. -panel: with its panel open. -compact: as a compact diagram with one
// connector pulled out. -tour: arranges it with the mouse, and writes into the log what did not do what it should.

#include "drawing/DrawingDocument.h"
#include "drawing/HarnessArrange.h"
#include "ui/DocumentView.h"
#include "ui/InteractiveCommand.h"
#include "ui/MainWindow.h"
#include "ui/PropertyPanel.h"
#include "ui/SheetView.h"
#include "ui/board/DemoHand.h"

#include <QComboBox>
#include <QFileInfo>
#include <QPushButton>

#include <spdlog/spdlog.h>

#include <algorithm>
#include <cmath>

namespace bl::ui {

using drawing::P2;

void MainWindow::runHarnessDemo(const QString& demo) {
    runScriptDemo(QStringLiteral("python-file:") + QFileInfo(QStringLiteral("tests/electrical/harness_arrange.py")).absoluteFilePath());
    SheetView* sheet = m_activeView ? m_activeView->sheets() : nullptr;
    drawing::DrawingDocument* d = activeDrawing();
    if (!sheet || !d || d->sheet().views.empty()) {
        spdlog::error("demo harness: there is no harness view");
        return;
    }
    if (demo == QLatin1String("harness-arrange")) return;
    const QUuid id = d->sheet().views.front().id;
    const auto view = [&]() -> const drawing::View& { return *d->sheet().view(id); };
    const auto sizes = [&] { return std::ranges::count(d->sheet().annotations, id, &drawing::Annotation::view); };
    const auto settle = [] { QApplication::processEvents(); };
    const auto choose = [&](const char* tool) {
        auto* box = m_panel->findChild<QComboBox*>(QStringLiteral("HarnessTool"));
        if (box) box->setCurrentIndex(box->findText(QLatin1String(tool)));
    };
    const auto pressButton = [&](const char* name) {
        if (auto* button = m_panel->findChild<QPushButton*>(QLatin1String(name))) button->click();
        settle();
    };
    const auto style = [&](const char* name) {
        for (QComboBox* box : m_panel->findChildren<QComboBox*>()) {
            if (const int at = box->findText(QLatin1String(name)); at >= 0) box->setCurrentIndex(at);
        }
        settle();
    };
    const auto place = [&](const std::string& node) { return view().toSheet(view().picture->nodes.at(node).at); };
    // What the tour pulls at: the end of a straight run, and a connector away from the trunk's start.
    std::string run, from, to, connector;
    for (const auto& [name, r] : view().picture->runs) {
        const std::string &start = r.reverse ? r.to : r.from, &end = r.reverse ? r.from : r.to;
        const auto kind = view().picture->nodes.at(end).kind;
        if (kind == route::flat::Node::Connector) connector = end;
        if (view().picture->angles.at(name).bend || kind == route::flat::Node::Junction || kind == route::flat::Node::Splice) continue;
        run = name, from = start, to = end;
    }
    if (run.empty() || connector.empty()) {
        spdlog::error("demo harness: no straight run with a free end, or no connector");
        return;
    }
    editSheetItem(id);
    settle();
    if (demo.endsWith(QLatin1String("-panel"))) return;

    int steps = 0, wrong = 0;
    const auto expect = [&](bool isRight, const char* what) {
        ++steps;
        if (isRight) return;
        ++wrong;
        spdlog::error("demo harness: {}", what);
    };
    const auto turned = [](P2 about, P2 at, double degrees) {
        const double a = degrees * 3.14159265358979 / 180.0;
        const P2 v = at - about;
        return about + P2{v.x * std::cos(a) - v.y * std::sin(a), v.x * std::sin(a) + v.y * std::cos(a)};
    };
    const auto before = view();
    const double length = before.picture->runs.at(run).drawn;
    if (demo.endsWith(QLatin1String("-compact"))) {
        style("Compact diagram");
        expect(view().harness.compact, "the style did not change");
        const P2 a = place(from), b = place(to);
        hand::drag(sheet, b, b + (b - a) * 0.4);
        settle();
        expect(view().picture->runs.at(run).drawn > 0, "the run is gone");
        expect(sizes() == 5, "a dimension is gone");
        spdlog::info("demo harness: {} steps, {} wrong", steps, wrong);
        return;
    }

    const auto had = sizes();
    pressButton("HarnessDimensions");
    expect(sizes() == had, "dimensions were made twice");

    P2 a = place(from), b = place(to);
    const double was = before.picture->angles.at(run).angle;
    hand::drag(sheet, b, turned(a, b, 29));
    settle();
    const double now = view().picture->angles.at(run).angle;
    expect(std::abs(now - was) > 0.3, "the branch did not turn with the mouse");
    expect(std::abs(std::remainder(now, 3.14159265358979 / 12)) < 1e-6, "it did not snap to 15 degrees");
    expect(std::abs(view().picture->runs.at(run).drawn - length) < 1e-6, "its true length changed");
    expect(m_command && m_command->canUndo(), "there is nothing to take back");
    m_command->undo();
    settle();
    expect(std::abs(view().picture->angles.at(run).angle - was) < 1e-9, "undo did not turn it back");
    m_command->redo();
    settle();
    expect(std::abs(view().picture->angles.at(run).angle - now) < 1e-9, "redo did not turn it again");

    choose("Flip Branches");
    const auto angle = view().picture->angles.at(run).angle;
    a = place(from), b = place(to);
    hand::click(sheet, a + (b - a) * 0.25);
    settle();
    expect(std::abs(view().picture->angles.at(run).angle - angle) > 0.01, "the branches did not change places");

    choose("Bend");
    a = place(from), b = place(to);
    const P2 middle = a + (b - a) * 0.45;
    P2 across = P2{-(b - a).y, (b - a).x} * 0.2;
    const P2 other = place(connector) - a; // there is no room towards the other branch
    if (across.x * other.x + across.y * other.y > 0) across = across * -1.0;
    hand::drag(sheet, middle, middle + across);
    settle();
    expect(view().picture->angles.at(run).bend.has_value(), "the run has no bend");
    expect(std::abs(view().picture->runs.at(run).drawn - length) < 1e-6, "a bend changed the true length");

    choose("Turn Connector");
    b = place(connector);
    hand::drag(sheet, b, b + P2{0, 30});
    settle();
    expect(view().harness.edits && view().harness.edits->rotations.contains(connector), "the connector did not turn");

    pressButton("HarnessAgain");
    expect(!view().harness.edits || (view().harness.edits->branches.empty() && view().harness.edits->rotations.empty()),
           "something is still arranged by hand");
    m_command->undo();
    settle();
    expect(view().harness.edits && !view().harness.edits->branches.empty(), "the arrangement did not come back");

    pressButton("HarnessDimensions");
    finishCommand(true);
    settle();
    expect(view().picture->angles.at(run).bend.has_value(), "the bend is gone after OK");
    expect(sizes() == had, "dimensions were lost");
    d->undo();
    settle();
    expect(std::abs(view().picture->angles.at(run).angle - was) < 1e-9 && !view().picture->angles.at(run).bend, "one undo did not take all of it back");
    d->redo();
    settle();
    spdlog::info("demo harness: {} steps, {} wrong", steps, wrong);
}

} // namespace bl::ui
