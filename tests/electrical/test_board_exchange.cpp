#include "bench/IdfModel.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Dxf.h"
#include "sketch/Operations.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::board {
namespace {
using doc::BoardShape;
constexpr int64_t mm = 1'000'000;

QString input(const QString& name = "trial.emn") {
    return QFileInfo(__FILE__).absoluteDir().filePath("data/" + name);
}

TEST(BoardExchange, TrueSizeDxfAndLayerNames) {
    auto board = *fromFile(input());
    OutlineOptions options;
    options.layers = {"Perimeter", "Windows", "Drills", "Clear"};
    options.origin = {2 * mm, 3 * mm};
    const auto data = outlineDxf(board, options);
    for (const auto& layer : options.layers)
        EXPECT_TRUE(data.contains("8\r\n" + layer.toUtf8() + "\r\n")) << layer.toStdString();
    sketch::Sketch read;
    const auto result = sketch::addDxf(read, data.toStdString());
    ASSERT_TRUE(result.error.empty()) << result.error;
    EXPECT_TRUE(result.unitSaid);
    EXPECT_EQ(result.lines, 6);
    EXPECT_EQ(result.arcs, 15);
    int count = 0;
    for (const auto& c : read.curves()) {
        if (c.type != sketch::CurveType::Arc || sketch::radiusOf(read, c) < 9) continue;
        ++count;
        auto at = sketch::centerOf(read, c);
        if (at.x > 30) {
            EXPECT_NEAR(at.x, 38, .001);
            EXPECT_NEAR(at.y, 7, .001);
            EXPECT_NEAR(sketch::arcSweep(read, c), std::numbers::pi, .00001);
            EXPECT_NEAR(sketch::radiusOf(read, c), 10, .001);
        } else {
            EXPECT_NEAR(at.x, -2 - std::sqrt(300.), .001);
            EXPECT_NEAR(at.y, 7, .001);
            EXPECT_NEAR(sketch::arcSweep(read, c), std::numbers::pi / 3, .00001);
        }
    }
    EXPECT_EQ(count, 2);
    options.layers[2] = "windows";
    EXPECT_THROW(outlineDxf(board, options), std::runtime_error);
    options.layers[2] = "Holes\n0";
    EXPECT_THROW(outlineDxf(board, options), std::runtime_error);
}

TEST(BoardExchange, SketchHolesStayCirclesAndArcsStayArcs) {
    sketch::Sketch s;
    s.addLine(0, 0, 40, 0);
    s.addArc(40, 10, 40, 0, 40, 20);
    s.addLine(40, 20, 0, 20);
    s.addLine(0, 20, 0, 0);
    s.addCircle(10, 7, 2);
    auto from = outlineOfSketch(s);
    ASSERT_EQ(from.holes.size(), 1u);
    sketch::Sketch back;
    const auto imported = sketch::addDxf(back, outlineDxf(s).toStdString());
    EXPECT_EQ(imported.arcs, 2);
    const auto next = outlineOfSketch(back);
    ASSERT_EQ(next.holes.size(), 1u);
    EXPECT_EQ(next.holes[0].at, from.holes[0].at);
    EXPECT_EQ(next.holes[0].diameter, 4 * mm);
    ASSERT_EQ(next.outline.size(), from.outline.size());
    for (const auto& edge : from.outline) {
        const auto match = std::ranges::find(next.outline, edge.start, &BoardShape::Edge::start);
        ASSERT_NE(match, next.outline.end());
        EXPECT_EQ(match->end, edge.end);
        EXPECT_EQ(match->via, edge.via);
    }
    s.addLine(3, 3, 4, 5);
    EXPECT_THROW(outlineOfSketch(s), std::runtime_error);
}

TEST(BoardExchange, EllipseUsesTheSketchWriterAtTheChosenOrigin) {
    sketch::Sketch source, back;
    source.addEllipse({12, 8}, {20, 8}, 4);
    const auto data = outlineDxf(source, {{2 * mm, 5 * mm}});
    const auto imported = sketch::addDxf(back, data.toStdString());
    ASSERT_EQ(imported.ellipses, 1);
    const auto at = sketch::pointOf(back, back.curves().front().center);
    EXPECT_NEAR(at.x, 10, .001);
    EXPECT_NEAR(at.y, 3, .001);
}

TEST(BoardExchange, LocalSketchSurvivesReloadSaveOpenAndBothIdfUnits) {
    QTemporaryDir dir;
    doc::Document part(doc::DocumentType::Part, "Areas");
    const auto source = fromFile(input());
    const auto id = applyBoard(part, source);
    ASSERT_EQ(part.model().bodies.size(), 3u);
    EXPECT_NEAR(kernel::shapeVolume(part.model().bodies[1].named.shape), 2.54 * 2.54 * 5.08, 1e-6);
    EXPECT_NEAR(kernel::shapeVolume(part.model().bodies[2].named.shape), std::numbers::pi * 1.8 * 1.8 * 2.1, 1e-6);
    doc::SketchFeature sketch;
    sketch.sketch.addCircle(0, 0, 2);
    sketch.plane.SetLocation({10, 7, 0});
    sketch.name = "Area";
    part.transact("Sketch", [&](doc::PartModel& model) {
        model.sketches.push_back(sketch);
        auto& f = model.features.emplace_back();
        f.id = sketch.id;
        f.type = doc::FeatureType::Sketch;
        return true;
    });
    auto areas = source->areas;
    ASSERT_EQ(areas.size(), 3u);
    auto& local = areas.emplace_back();
    local.sketch = sketch.id;
    local.bottom = true;
    local.height = 5 * mm;
    editAreas(part, id, areas, false);
    EXPECT_TRUE(part.model().feature(id)->board->areas.back().boundary.empty());
    applyBoard(part, previewReload(part.model(), id), id);
    const auto saved = dir.filePath("test.blpart");
    ASSERT_TRUE(doc::savePart(part.model(), saved));
    auto opened = doc::loadPart(saved);
    ASSERT_TRUE(opened.ok) << opened.error.toStdString();
    doc::rebuild(opened.model);
    auto live = resolvedBoard(opened.model, id);
    EXPECT_FALSE(live.showAreas);
    ASSERT_EQ(live.areas.size(), 4u);
    ASSERT_EQ(live.areas.back().boundary.size(), 2u);
    EXPECT_EQ(live.areas.back().boundary.front().start.x, 12 * mm);
    for (bool thou : {false, true}) {
        auto output = dir.filePath(thou ? "test.bdf" : "test.emn");
        exportIdf(live, output, thou);
        const auto read = fromFile(output);
        EXPECT_EQ(read->thickness, source->thickness);
        ASSERT_EQ(read->areas.size(), live.areas.size());
        for (size_t i = 0; i < live.areas.size(); ++i) {
            EXPECT_EQ(read->areas[i].kind, live.areas[i].kind);
            EXPECT_EQ(read->areas[i].height, live.areas[i].height);
            EXPECT_EQ(read->areas[i].bottom, live.areas[i].bottom);
            EXPECT_EQ(read->areas[i].both, live.areas[i].both);
        }
        EXPECT_EQ(read->placements.at(0).offset, 750'000);
        EXPECT_EQ(read->placements.at(0).height, 5'830'000);
        EXPECT_EQ(read->outline, source->outline);
    }
}

TEST(BoardExchange, LibraryOnlyRevisionAndUndo) {
    QTemporaryDir dir;
    auto path = dir.filePath("test.emn");
    auto library = pairedLibrary(path);
    ASSERT_TRUE(QFile::copy(input(), path));
    ASSERT_TRUE(QFile::copy(input("trial.emp"), library));
    doc::Document d(doc::DocumentType::Part, "Card");
    const auto id = applyBoard(d, fromFile(path));
    auto design = idf::open(path.toStdWString(), library.toStdWString());
    design.library.components.front().height = 6 * mm;
    idf::save(design, path.toStdWString(), library.toStdWString());
    EXPECT_TRUE(sourceStatus(*d.model().feature(id)->board).contains("library"));
    const auto next = previewReload(d.model(), id);
    EXPECT_TRUE(messages(*next).contains("J1 shape changed"));
    applyBoard(d, next, id);
    EXPECT_EQ(d.model().feature(id)->board->placements.front().height, 6'750'000);
    d.undo();
    EXPECT_EQ(d.model().feature(id)->board->placements.front().height, 5'830'000);
    ASSERT_TRUE(QFile::remove(library));
    EXPECT_THROW(previewReload(d.model(), id), std::runtime_error);
}

TEST(BoardExchange, FiveHundredDrills) {
    EXPECT_TRUE(bench::outlineWritten(outlineDxf(bench::exchangeOutline())));
}
} // namespace
} // namespace bl::board
