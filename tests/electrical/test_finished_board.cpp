#include "BoardHand.h"
#include "board/DesignFile.h"
#include "board/FinishedBoard.h"
#include "board/FitCheck.h"
#include "kernel/ShapeInfo.h"
#include "web/Model.h"

#include <BRepCheck_Analyzer.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Tool.hxx>
#include <QElapsedTimer>
#include <QFileInfo>
#include <TopoDS.hxx>
#include <numbers>
#include <set>

namespace bl::board {
namespace {

using namespace byhand;
using kernel::ExportFormat;

Design populated() {
    Hand hand;
    hand.add("J1", bench::header(2), {at(30, 20)});
    hand.add("R12", bench::resistor0603(), {at(12, 8)});
    hand.add("R13", bench::resistor0603(), {at(12, 21), 90, true});
    settle(hand.d);
    return hand.d;
}

kernel::StepAssembly readStep(const QString& path) {
    auto step = kernel::importFile(path.toStdWString());
    EXPECT_TRUE(step.ok) << step.error;
    return kernel::assemblyOf(step);
}

TEST(BoardFinished, StepNamesColoursAndPlacedCopies) {
    QTemporaryDir dir;
    const auto path = dir.filePath("parts.step");
    const auto d = populated();
    auto result = exportBoard(d, path.toStdWString(), ExportFormat::Step);
    ASSERT_TRUE(result.ok) << result.error;
    const auto step = readStep(path);
    ASSERT_EQ(step.instances.size(), 4u);
    EXPECT_EQ(step.parts.size(), 3u);
    std::set<std::string> names;
    for (const auto& use : step.instances) {
        names.insert(use.name);
        const auto& part = step.parts.at(use.part);
        EXPECT_FALSE(part.colors.empty()) << use.name;
        if (use.name == "R13") {
            EXPECT_LT(kernel::shapeBounds(part.shape.Moved(TopLoc_Location(use.at)))[2], -0.3);
        }
    }
    EXPECT_TRUE(names.contains("J1") && names.contains("R12") && names.contains("R13"));
    EXPECT_EQ(finishedBoard(d, false, {.minHeight = 1.0}).instances.size(), 2u);
    EXPECT_THROW(finishedBoard(d, false, {.minHeight = -1}), std::runtime_error);
    EXPECT_THROW(finishedBoard(Design{}, false), std::runtime_error);
}

TEST(BoardFinished, FinishedBoresAndViasAreOpen) {
    Hand hand;
    hand.add("H1", drilled("Bolt", {hole(0, 0, 2, false)}), {at(15, 15)});
    hand.add("H2", drilled("Eyelet", {hole(0, 0, 1)}), {at(30, 15)});
    hand.d.layout.vias.put({.id = QUuid::createUuid(), .at = at(10, 10), .size = mm, .hole = mm / 2});
    settle(hand.d);
    QTemporaryDir dir;
    int colors = 0;
    for (const bool plated : {true, false}) {
        const auto path = dir.filePath(plated ? "gold.step" : "plain.step");
        const auto result =
            exportBoard(hand.d, path.toStdWString(), ExportFormat::Step, {.parts = false, .plated = plated});
        ASSERT_TRUE(result.ok) << result.error;
        const auto step = readStep(path);
        ASSERT_EQ(step.instances.size(), 1u);
        const auto& plate = step.parts.at(step.instances.front().part);
        EXPECT_NEAR(kernel::shapeVolume(plate.shape), (2400. - std::numbers::pi * (1 + 0.25 + 0.0625)) * 1.6,
                    1.e-4);
        const int painted = static_cast<int>(plate.colors.faces.size());
        if (plated)
            colors = painted;
        else
            EXPECT_EQ(painted + 2, colors);
    }
}

TEST(BoardFinished, JoinedByNetAndLayerWithRealThickness) {
    Hand hand;
    hand.d.layout.stack = stackOf(4);
    auto pad = drilled("Test", {{.size = at(4, 2)}});
    hand.add("TP1", pad, {at(4, 4)});
    hand.add("TP2", pad, {at(6, 4)});
    const auto signal = QUuid::createUuid();
    for (int i = 0; i < 2; ++i) {
        hand.d.layout.tracks.put({.id = QUuid::createUuid(),
                                  .net = signal,
                                  .layer = {LayerKind::Copper, false, 1},
                                  .width = mm,
                                  .from = at(10, 20),
                                  .to = at(20, 20)});
    }
    settle(hand.d);
    QTemporaryDir dir;
    const auto path = dir.filePath("copper.step");
    const auto result = exportBoard(hand.d, path.toStdWString(), ExportFormat::Step, {.copper = true});
    ASSERT_TRUE(result.ok) << result.error;
    const auto step = readStep(path);
    ASSERT_EQ(step.instances.size(), 3u);
    int layers = 0;
    for (const auto& use : step.instances) {
        const auto& body = step.parts.at(use.part);
        if (use.name.starts_with("top-copper")) {
            ++layers;
            EXPECT_NEAR(kernel::shapeVolume(body.shape), 12 * 0.035, 1.e-6);
            EXPECT_NEAR(kernel::shapeBounds(body.shape)[2], 1.6 - 0.010 - 0.035, 1.e-5);
        } else if (use.name.starts_with("inner-1")) {
            ++layers;
            // The round ends are made of chords.
            EXPECT_NEAR(kernel::shapeVolume(body.shape), (10 + std::numbers::pi / 4) * 0.0175, 0.0002);
            EXPECT_NEAR(kernel::shapeBounds(body.shape)[5], 1.6 - 0.010 - 0.035 - 0.200, 1.e-5);
        }
    }
    EXPECT_EQ(layers, 2);
    // On the plate, and not in it.
    const auto& plate = step.parts.at(step.instances.front().part);
    const auto box = kernel::shapeBounds(plate.shape);
    EXPECT_NEAR(box[2], 0.010 + 0.035, 1.e-5);
    EXPECT_NEAR(box[5], 1.6 - 0.010 - 0.035, 1.e-5);
    EXPECT_FALSE(plate.colors.empty());
}

TEST(BoardFinished, AssemblyUsesItsSnapshotAndKeepsPlacement) {
    bench::needFonts();
    auto d = populated();
    assembly::AssemblyModel model;
    auto& card = model.components.emplace_back();
    card.name = "Card";
    card.part = solidOf(d);
    card.placement.position = gp_XYZ(20, 0, 0);
    card.part->prints.front().print->layers();
    auto out = finishedAssembly(model, false, false, {.parts = false, .copper = true});
    ASSERT_GT(out.instances.size(), 1u);
    EXPECT_DOUBLE_EQ(out.instances.front().at.TranslationPart().X(), 20.0);
    ASSERT_EQ(out.groups.size(), 2u);
    EXPECT_TRUE(out.groups.back().uses.front().group);
    for (const auto& instance : out.instances)
        EXPECT_FALSE(instance.name.ends_with("J1"));
}

TEST(BoardFinished, WebViewerAndPrintMeshes) {
    QTemporaryDir dir;
    for (auto format : {ExportFormat::Glb, ExportFormat::ThreeMf, ExportFormat::Stl}) {
        const auto path = dir.filePath(QString("board.") + kernel::exportExtension(format));
        auto result = exportBoard(populated(), path.toStdWString(), format);
        ASSERT_TRUE(result.ok) << result.error;
        EXPECT_GT(result.triangles, 0u);
        if (format != ExportFormat::Glb)
            continue;
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::ReadOnly));
        auto data = file.readAll().toStdString();
        const auto model = web::decode(data);
        EXPECT_EQ(model.nodes.size(), 4u);
        ASSERT_FALSE(model.bodies.empty());
        TopLoc_Location where;
        EXPECT_FALSE(BRep_Tool::Triangulation(TopoDS::Face(model.bodies.front().shape), where).IsNull());
        data.pop_back();
        EXPECT_THROW(web::decode(data), std::exception);
    }
}

// A mesh has one colour for each body: of a chip the black of its case, not the grey of a part without any.
TEST(BoardFinished, MeshesHaveTheColourOfTheCase) {
    Hand hand;
    hand.add("U1", bench::soic16(), {at(30, 20)});
    settle(hand.d);
    const auto whole = finishedBoard(hand.d, true, {});
    const auto chip = std::ranges::find_if(whole.parts, [](const auto& part) { return part.bodies.front().name.starts_with("U1"); });
    ASSERT_NE(chip, whole.parts.end());
    for (const double c : chip->bodies.front().color) {
        EXPECT_LT(c, 0.3);
    }
}

TEST(BoardFinished, FiveHundredParts) {
    QTemporaryDir dir;
    const auto path = dir.filePath("row.step").toStdWString();
    const auto result = exportBoard(bench::stepBoard500(), path, ExportFormat::Step);
    ASSERT_TRUE(result.ok) << result.error;
    EXPECT_EQ(result.bodies, 501u);
    EXPECT_LT(result.shapes, 501u);
    EXPECT_EQ(readStep(QString::fromStdWString(path)).instances.size(), 501u);
}

// Tracks with bends, vias and an area with openings round all of it: what a routed board has.
TEST(BoardFinished, CopperOfARoutedBoard) {
    Hand hand;
    hand.add("J1", bench::header(2), {at(30, 20)});
    const auto signal = QUuid::createUuid(), ground = QUuid::createUuid();
    for (int i = 0; i < 6; ++i) {
        const double y = 5 + 2. * i;
        for (const auto& [from, to] : {std::pair(at(5, y), at(15, y)), {at(15, y), at(18, y + 3)}}) {
            hand.d.layout.tracks.put({.id = QUuid::createUuid(), .net = signal, .layer = {LayerKind::Copper}, .from = from, .to = to});
        }
        hand.d.layout.vias.put({.id = QUuid::createUuid(), .net = signal, .at = at(18, y + 3)});
        hand.d.layout.vias.put({.id = QUuid::createUuid(), .net = ground, .at = at(50, y)});
    }
    for (const bool bottom : {false, true}) {
        hand.d.layout.areas.put({.id = QUuid::createUuid(), .net = ground, .layer = {LayerKind::Copper, bottom},
                                 .outline = {at(2, 2), at(58, 2), at(58, 38), at(2, 38)}});
    }
    settle(hand.d);
    QTemporaryDir dir;
    const auto path = dir.filePath("routed.step");
    const auto result = exportBoard(hand.d, path.toStdWString(), ExportFormat::Step, {.copper = true});
    ASSERT_TRUE(result.ok) << result.error;
    const auto step = readStep(path);
    EXPECT_EQ(step.instances.size(), result.bodies);
    int areas = 0;
    for (const auto& use : step.instances) {
        const auto& body = step.parts.at(use.part);
        EXPECT_TRUE(BRepCheck_Analyzer(body.shape).IsValid()) << use.name;
        const double volume = kernel::shapeVolume(body.shape);
        EXPECT_GT(volume, 0) << use.name;
        if (use.name.find("copper") != std::string::npos && volume > 1500 * 0.035) {
            ++areas; // all but the gaps of 56 x 36 mm
            EXPECT_LT(volume, 56 * 36 * 0.035);
        }
    }
    EXPECT_EQ(areas, 2);
}

TEST(BoardFinished, LongRunsOfCopper) {
    bench::needFonts();
    Hand hand(120, 120);
    for (int row = 0; row < 200; ++row) {
        const QUuid net = QUuid::createUuid();
        const double y = 5. + 0.5 * row;
        for (int i = 0; i < 100; ++i) {
            hand.d.layout.tracks.put({.id = QUuid::createUuid(),
                                      .net = net,
                                      .layer = {LayerKind::Copper, row % 2 == 1},
                                      .from = at(i + 5, y),
                                      .to = at(i + 6, y)});
        }
    }
    settle(hand.d);
    ASSERT_EQ(hand.d.layout.tracks.size(), 20000);
    QTemporaryDir dir;
    const auto path = dir.filePath("lines.step");
    QElapsedTimer clock;
    clock.start();
    const auto result = exportBoard(hand.d, path.toStdWString(), ExportFormat::Step, {.copper = true});
    ASSERT_TRUE(result.ok) << result.error;
    std::cout << "20000 tracks in 200 straight runs: " << clock.elapsed() << " ms, " << QFileInfo(path).size()
              << " bytes\n";
    EXPECT_EQ(result.bodies, 201u);
}

TEST(BoardFinished, IntersectionsAndExceptionsFollowPlacements) {
    Hand hand;
    hand.add("R1", bench::resistor0603(), {at(15, 20)});
    hand.add("R2", bench::resistor0603(), {at(15.1, 20)});
    BoardDocument doc("Fit", hand.d);
    const auto before = doc.problems().size();
    const auto hits = checkFit(doc, 0);
    ASSERT_EQ(hits.size(), 1);
    EXPECT_GT(hits.front().volume, 0);
    EXPECT_EQ(doc.problems().size(), before + 1);
    const auto a = hits.front().first, b = hits.front().second;
    EXPECT_THROW(allowFit(doc, a, b, "  "), std::runtime_error);
    allowFit(doc, b, a, "Paired parts");
    EXPECT_EQ(checkFit(doc, 0).front().reason, "Paired parts");
    EXPECT_EQ(doc.problems().size(), before);
    QTemporaryDir dir;
    auto path = dir.filePath("parts.blpcb");
    ASSERT_TRUE(saveDesign(doc.design(), path));
    auto loaded = loadDesign(path);
    ASSERT_TRUE(loaded.ok);
    EXPECT_EQ(loaded.design.fits, doc.design().fits);
    restoreFit(doc, a, b);
    EXPECT_EQ(checkFit(doc, 0).front().reason, "");
    doc.undo();
    EXPECT_EQ(checkFit(doc, 0).front().reason, "Paired parts");
}

TEST(BoardFinished, LidOverlapAndClearanceBoundary) {
    Hand hand;
    hand.add("R1", bench::resistor0603(), {at(15, 20)});
    BoardDocument doc("Fit", hand.d);
    const auto top = kernel::shapeBounds(solidOf(doc.design())->bodies.back().shape)[5];
    QTemporaryDir dir;
    const auto path = dir.filePath("lid.step");
    const auto lid = [&](double gap) {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(stepOf(BRepPrimAPI_MakeBox(gp_Pnt(0, 0, top + gap), 60, 40, 2).Shape()));
    };
    lid(-0.2);
    auto hits = checkFit(doc, 0, path);
    ASSERT_EQ(hits.size(), 1);
    EXPECT_TRUE(hits.front().second.isNull());
    EXPECT_GT(hits.front().volume, 0);
    lid(0.5);
    EXPECT_TRUE(checkFit(doc, 0.5, path).empty());
    hits = checkFit(doc, 0.51, path);
    ASSERT_EQ(hits.size(), 1);
    ASSERT_TRUE(hits.front().gap);
    EXPECT_NEAR(*hits.front().gap, 0.5, 1.e-5);
    EXPECT_THROW(checkFit(doc, -1, path), std::runtime_error);
    EXPECT_THROW(checkFit(doc, 0.51, path, [](int, int) { return false; }), std::runtime_error);

    // The plate may lie on the housing, but not stand in its wall.
    const auto wall = [&](const gp_Pnt& corner, double wide, double high) {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(stepOf(BRepPrimAPI_MakeBox(corner, wide, 40, high).Shape()));
    };
    wall(gp_Pnt(0, 0, -2), 60, 2);
    EXPECT_TRUE(checkFit(doc, 0.5, path).empty());
    wall(gp_Pnt(-1, 0, -2), 2, 10);
    hits = checkFit(doc, 0, path);
    ASSERT_EQ(hits.size(), 1);
    EXPECT_TRUE(hits.front().first.isNull() && hits.front().second.isNull());
    EXPECT_TRUE(hits.front().text.startsWith("The board and Housing (lid.step) overlap"));
    EXPECT_TRUE(std::ranges::any_of(doc.problems(), [&](const Finding& f) { return f.text == hits.front().text; }));
}

} // namespace
} // namespace bl::board
