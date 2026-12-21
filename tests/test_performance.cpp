// Rebuild timings for larger models (PLAN.md section 11). These are loose guards: they fail only
// when an algorithm goes quadratic or hangs, not when a machine is slow. Regressions of a few
// percent are the benchmark runner's job (bench/, PLAN.md 11.3), which times the same models
// (bench/BenchModels.h) against a baseline. The times are printed so a run shows where they stand.

#include "bench/BenchModels.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"
#include "tests/TimeLimits.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>

#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <functional>
#include <numbers>

using namespace bl;

namespace {

double secondsOf(const std::function<void()>& work) {
    const auto start = std::chrono::steady_clock::now();
    work();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}

void expectAllBuilt(const doc::PartModel& m) {
    for (const doc::Feature& f : m.features) {
        EXPECT_EQ(f.state, doc::FeatureState::Ok) << f.name.toStdString() << ": " << f.message.toStdString();
    }
}

} // namespace

TEST(Performance, PatternOfHoles) {
    for (const auto& [cols, rows] : {std::pair{4, 2}, {8, 4}, {12, 6}}) {
        bench::Plate p = bench::platePattern(cols, rows);
        double full = secondsOf([&] { doc::rebuild(p.model); });
        const doc::Feature* f = p.model.feature(p.pattern);
        ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
        const double area = cols * 20.0 * rows * 20.0 - cols * rows * std::numbers::pi * 16.0;
        EXPECT_NEAR(kernel::computeStats(p.model.bodies.front().shape).volume, area * 5.0, 1e-6 * area * 5.0);
        // An edit after the pattern reuses everything before it; one before redoes it all.
        const doc::PartModel before = p.model;
        p.model.feature(p.plate)->extrude.depth = 6.0;
        const double edit = secondsOf([&] { doc::rebuild(p.model, &before); });
        std::printf("[ perf ] %2d x %d holes: full rebuild %.3f s, upstream edit %.3f s\n", cols, rows, full, edit);
        EXPECT_LT(full, test::timeLimit(30.0));
        EXPECT_LT(edit, test::timeLimit(30.0));
    }
}

TEST(Performance, PatternOfPins) {
    for (const auto& [cols, rows] : {std::pair{4, 2}, {8, 4}, {12, 6}}) {
        bench::Plate p = bench::platePattern(cols, rows, true);
        const double full = secondsOf([&] { doc::rebuild(p.model); });
        const doc::Feature* f = p.model.feature(p.pattern);
        ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
        ASSERT_EQ(p.model.bodies.size(), 1u); // every pin merged into the plate
        const double volume = cols * 20.0 * rows * 20.0 * 5.0 + cols * rows * std::numbers::pi * 16.0 * 10.0;
        EXPECT_NEAR(kernel::computeStats(p.model.bodies.front().shape).volume, volume, 1e-6 * volume);
        std::printf("[ perf ] %2d x %d pins: full rebuild %.3f s\n", cols, rows, full);
        EXPECT_LT(full, test::timeLimit(30.0));
    }
}

TEST(Performance, FilletManyEdges) {
    // Every hole's top rim rounded: one reference per edge to resolve on a body with hundreds of
    // edges and faces.
    for (const auto& [cols, rows] : {std::pair{4, 2}, {8, 4}, {12, 6}}) {
        bench::Plate p = bench::platePattern(cols, rows);
        doc::rebuild(p.model);
        std::size_t rims = 0;
        const QUuid fillet = bench::addRimFillet(p.model, 0.5, &rims);
        ASSERT_EQ(rims, static_cast<std::size_t>(cols * rows));
        const doc::PartModel before = p.model;
        p.model.feature(fillet)->fillet.radius = 0.6; // only the fillet rebuilds
        const double edit = secondsOf([&] { doc::rebuild(p.model, &before); });
        const doc::Feature* f = p.model.feature(fillet);
        ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
        std::printf("[ perf ] %2d x %d rims: fillet rebuild %.3f s\n", cols, rows, edit);
        EXPECT_LT(edit, test::timeLimit(30.0));
    }
}

TEST(Performance, SolveBigSketch) {
    // A grid of rectangles, fully defined, apart or joined into one block of equations. Solving
    // with the analysis (status, what is defined) is what every sketch edit does.
    for (const bool joined : {false, true}) {
        for (const int side : {4, 8, 12}) {
            sketch::Sketch s = bench::rectangleGrid(side, joined);
            sketch::SolveResult r;
            const double analysed = secondsOf([&] { r = sketch::solve(s); });
            ASSERT_TRUE(r.converged);
            EXPECT_EQ(r.status, sketch::SketchStatus::FullyDefined) << side << (joined ? " joined" : "");
            sketch::SolveOptions quick;
            quick.analyse = false;
            const double plain = secondsOf([&] { sketch::solve(s, quick); });
            // A side given a second, different length: the clash is found and named.
            const sketch::Id last = s.curves().back().id; // the last rectangle's left side
            const sketch::Id clash = s.addDimension(sketch::ConstraintType::Distance, {last}, 12.0);
            const double conflict = secondsOf([&] { r = sketch::solve(s); });
            EXPECT_FALSE(r.converged);
            EXPECT_NE(std::find(r.conflicting.begin(), r.conflicting.end(), clash), r.conflicting.end());
            std::printf("[ perf ] %3d rectangles%s: solve %.3f s, with analysis %.3f s, a clash %.3f s\n",
                        side * side, joined ? ", joined" : "", plain, analysed, conflict);
            EXPECT_LT(analysed, test::timeLimit(30.0));
            EXPECT_LT(conflict, test::timeLimit(30.0));
        }
    }
}

TEST(Configuration, FiftyFeaturesReuseTheUnchangedPrefix) {
    auto m = bench::fiftyFeaturePart().model;
    ASSERT_EQ(m.features.size(), 50u);
    m.configurations.push_back({"Tall", {{"Feature24.Depth", "8mm"}}});
    doc::rebuild(m);
    auto tall = m;
    tall.activeConfiguration = "Tall";
    doc::rebuild(tall, &m);
    ASSERT_TRUE(bench::allBuilt(tall));
    EXPECT_DOUBLE_EQ(tall.features.back().extrude.depth, 8);
    ASSERT_TRUE(m.features[47].after);
    EXPECT_EQ(m.features[47].after, tall.features[47].after);
    m = tall;
    m.activeConfiguration = "Default";
    doc::rebuild(m, &tall);
    EXPECT_TRUE(bench::allBuilt(m));
    EXPECT_DOUBLE_EQ(m.features.back().extrude.depth, 4);
    EXPECT_EQ(m.features[47].after, tall.features[47].after);
}

TEST(Performance, FiftyFeaturePart) {
    // PLAN.md 11.2: regenerate a 50-feature part in under a second (bl_bench tracks that budget).
    bench::FiftyFeatures part = bench::fiftyFeaturePart();
    doc::PartModel& m = part.model;
    ASSERT_EQ(m.features.size(), 50u);
    const double full = secondsOf([&] { doc::rebuild(m); });
    for (const doc::Feature& f : m.features) {
        ASSERT_EQ(f.state, doc::FeatureState::Ok) << f.name.toStdString() << ": " << f.message.toStdString();
    }
    ASSERT_EQ(m.bodies.size(), 1u);
    const double volume = 240.0 * 40.0 * 5.0 + 12 * std::numbers::pi * 9.0 * (4.0 - 5.0);
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).volume, volume, 1e-6 * volume);
    // The last feature edited: only it rebuilds. The first one: all of them.
    const doc::PartModel before = m;
    m.features.back().extrude.depth = 6.0;
    const double last = secondsOf([&] { doc::rebuild(m, &before); });
    const doc::PartModel before2 = m;
    m.feature(part.plate)->extrude.depth = 6.0;
    const double first = secondsOf([&] { doc::rebuild(m, &before2); });
    std::printf("[ perf ] 50 features: full rebuild %.3f s, last edited %.3f s, first edited %.3f s\n", full, last, first);
    EXPECT_LT(full, test::timeLimit(30.0));
}

TEST(Performance, RegionsOfLargeSketches) {
    // Finding the closed regions of a sketch runs on every sketch edit and every rebuild. Two
    // shapes of large sketch: one outline of many short lines (a traced or imported profile), and
    // a grid of many small squares (a perforated sheet).
    for (const int sides : {250, 1000, 4000}) {
        const sketch::Sketch s = bench::polygonOutline(sides);
        sketch::Contours c;
        const double seconds = secondsOf([&] { c = sketch::findRegions(s); });
        std::vector<sketch::Issue> issues;
        const double doctor = secondsOf([&] { issues = sketch::diagnose(s, 0.1); });
        std::printf("[ perf ] %d-sided outline: regions %.3f s, sketch doctor %.3f s\n", sides, seconds, doctor);
        EXPECT_TRUE(issues.empty());
        ASSERT_EQ(c.regions.size(), 1u);
        const double r = 50.0;
        const double area = 0.5 * sides * r * r * std::sin(2.0 * std::numbers::pi / sides);
        EXPECT_NEAR(c.regions[0].area, area, 1e-6 * area);
        EXPECT_LT(seconds + doctor, test::timeLimit(5.0));
    }
    for (const int n : {8, 16, 32}) {
        const sketch::Sketch s = bench::squareGrid(n);
        sketch::Contours c;
        const double seconds = secondsOf([&] { c = sketch::findRegions(s); });
        std::vector<sketch::Issue> issues;
        const double doctor = secondsOf([&] { issues = sketch::diagnose(s, 0.1); });
        std::printf("[ perf ] %d squares: regions %.3f s, sketch doctor %.3f s\n", n * n, seconds, doctor);
        EXPECT_TRUE(issues.empty());
        EXPECT_EQ(c.regions.size(), static_cast<size_t>(n * n));
        EXPECT_LT(seconds + doctor, test::timeLimit(5.0));
    }
}

TEST(Performance, AddRelationsToLargeSketches) {
    // Add Relations looks at the whole sketch at once, as after a drawing is read in: every square
    // gets its four joins and its four levels, and nothing it already has.
    for (const int n : {8, 16, 32}) {
        sketch::Sketch s = bench::bareSquares(n);
        std::vector<sketch::Id> added;
        const double seconds = secondsOf([&] { added = sketch::addFoundRelations(s); });
        std::printf("[ perf ] %d bare squares: add relations %.3f s\n", n * n, seconds);
        EXPECT_EQ(added.size(), static_cast<size_t>(8 * n * n));
        EXPECT_TRUE(sketch::addFoundRelations(s).empty());
        EXPECT_LT(seconds, test::timeLimit(5.0));
    }
}

TEST(Performance, ExtrudeSketchWithManyHoles) {
    // A perforated sheet drawn in one sketch: an outline with n x n circles inside, extruded. The
    // sketch's regions become one face with n * n holes.
    for (const int n : {8, 16, 32}) {
        doc::PartModel m = bench::perforatedSheet(n);
        const double seconds = secondsOf([&] { doc::rebuild(m); });
        expectAllBuilt(m);
        ASSERT_EQ(m.bodies.size(), 1u);
        const double volume = (100.0 * n * n - n * n * std::numbers::pi * 9.0) * 2.0;
        GProp_GProps props; // not computeStats: its validity check is quadratic in the holes of a face
        BRepGProp::VolumeProperties(m.bodies.front().shape, props);
        EXPECT_NEAR(props.Mass(), volume, 1e-6 * volume);
        std::printf("[ perf ] sheet with %d holes in one sketch: rebuild %.3f s\n", n * n, seconds);
        EXPECT_LT(seconds, test::timeLimit(5.0));
    }
}

TEST(Performance, SaveAndOpenALargeSketch) {
    // Saving runs on every save and autosave, opening on every open, solving on every sketch edit:
    // a sketch of 4,096 circles, each with its radius dimension (12,000 entities and relations).
    const int n = 64;
    const doc::PartModel m = bench::circlesSketchPart(n);
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString path = dir.filePath(QStringLiteral("large.blpart"));
    QString error;
    bool saved = false;
    const double save = secondsOf([&] { saved = doc::savePart(m, path, &error); });
    ASSERT_TRUE(saved) << error.toStdString();
    doc::LoadedPart loaded;
    const double open = secondsOf([&] { loaded = doc::loadPart(path); });
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    ASSERT_EQ(loaded.model.sketches.size(), 1u);
    EXPECT_EQ(loaded.model.sketches.front().sketch, m.sketches.front().sketch);
    sketch::Sketch solved = loaded.model.sketches.front().sketch;
    sketch::SolveResult r;
    const double solve = secondsOf([&] { r = sketch::solve(solved); });
    EXPECT_TRUE(r.converged);
    std::printf("[ perf ] sketch of %d circles: save %.3f s, open %.3f s, solve %.3f s\n", n * n, save, open, solve);
    EXPECT_LT(save + open + solve, test::timeLimit(5.0));
}
