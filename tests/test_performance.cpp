// Rebuild timings for larger models (PLAN.md section 11, performance budgets). The budgets here
// are loose, to catch an algorithm going quadratic rather than a slow machine; the times are
// printed so a run shows where they stand.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Vec.hxx>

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

struct Plate {
    doc::PartModel m;
    QUuid plate, cut, pattern;

    // A plate cols x rows x 5 mm (20 mm a cell) with a round hole cut at (10, 10), or a pin
    // standing there, patterned in a grid.
    Plate(int cols, int rows, bool pins = false) {
        doc::SketchFeature base;
        base.name = base.planeName = QStringLiteral("Sketch1");
        base.plane = doc::standardPlane(0);
        sketch::addRectangle(base.sketch, {0, 0}, {cols * 20.0, rows * 20.0});
        const QUuid baseId = base.id;
        add(doc::FeatureType::Sketch, baseId);
        m.sketches.push_back(std::move(base));
        doc::Feature extrude;
        extrude.type = doc::FeatureType::Extrude;
        extrude.name = QStringLiteral("Extrude1");
        extrude.body = QUuid::createUuid();
        extrude.extrude.sketch = baseId;
        extrude.extrude.depth = 5.0;
        plate = extrude.id;
        m.features.push_back(extrude);

        doc::SketchFeature hole;
        hole.name = hole.planeName = QStringLiteral("Sketch2");
        hole.plane = doc::standardPlane(0);
        if (pins) {
            hole.plane.Translate(gp_Vec(0, 0, 5)); // on the plate's top
        }
        hole.sketch.addCircle(10, 10, 4);
        const QUuid holeId = hole.id;
        add(doc::FeatureType::Sketch, holeId);
        m.sketches.push_back(std::move(hole));
        doc::Feature c;
        c.type = doc::FeatureType::Extrude;
        c.name = QStringLiteral("Cut1");
        c.extrude.sketch = holeId;
        c.extrude.cut = !pins;
        c.extrude.end = pins ? doc::EndCondition::Blind : doc::EndCondition::ThroughAll;
        c.extrude.depth = 10.0;
        c.body = QUuid::createUuid();
        cut = c.id;
        m.features.push_back(c);

        doc::Feature p;
        p.type = doc::FeatureType::Pattern;
        p.name = QStringLiteral("Pattern1");
        p.pattern.features = {cut};
        p.pattern.direction.standard = 0;
        p.pattern.spacing = 20.0;
        p.pattern.count = cols;
        p.pattern.useDirection2 = true;
        p.pattern.direction2.standard = 1;
        p.pattern.spacing2 = 20.0;
        p.pattern.count2 = rows;
        pattern = p.id;
        m.features.push_back(p);
    }
    void add(doc::FeatureType type, const QUuid& id) {
        doc::Feature f;
        f.id = id;
        f.type = type;
        m.features.push_back(f);
    }
};

} // namespace

TEST(Performance, PatternOfHoles) {
    for (const auto& [cols, rows] : {std::pair{4, 2}, {8, 4}, {12, 6}}) {
        Plate p(cols, rows);
        double full = secondsOf([&] { doc::rebuild(p.m); });
        const doc::Feature* f = p.m.feature(p.pattern);
        ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
        const double area = cols * 20.0 * rows * 20.0 - cols * rows * std::numbers::pi * 16.0;
        EXPECT_NEAR(kernel::computeStats(p.m.bodies.front().shape).volume, area * 5.0, 1e-6 * area * 5.0);
        // An edit after the pattern reuses everything before it; one before redoes it all.
        const doc::PartModel before = p.m;
        p.m.feature(p.plate)->extrude.depth = 6.0;
        const double edit = secondsOf([&] { doc::rebuild(p.m, &before); });
        std::printf("[ perf ] %2d x %d holes: full rebuild %.3f s, upstream edit %.3f s\n", cols, rows, full, edit);
        EXPECT_LT(full, 30.0);
        EXPECT_LT(edit, 30.0);
    }
}

TEST(Performance, PatternOfPins) {
    for (const auto& [cols, rows] : {std::pair{4, 2}, {8, 4}, {12, 6}}) {
        Plate p(cols, rows, true);
        const double full = secondsOf([&] { doc::rebuild(p.m); });
        const doc::Feature* f = p.m.feature(p.pattern);
        ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
        ASSERT_EQ(p.m.bodies.size(), 1u); // every pin merged into the plate
        const double volume = cols * 20.0 * rows * 20.0 * 5.0 + cols * rows * std::numbers::pi * 16.0 * 10.0;
        EXPECT_NEAR(kernel::computeStats(p.m.bodies.front().shape).volume, volume, 1e-6 * volume);
        std::printf("[ perf ] %2d x %d pins: full rebuild %.3f s\n", cols, rows, full);
        EXPECT_LT(full, 30.0);
    }
}

TEST(Performance, FilletManyEdges) {
    // Every hole's top rim rounded: one reference per edge to resolve on a body with hundreds of
    // edges and faces.
    for (const auto& [cols, rows] : {std::pair{4, 2}, {8, 4}, {12, 6}}) {
        Plate p(cols, rows);
        doc::rebuild(p.m);
        const kernel::NamedShape& body = p.m.bodies.front().named;
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
        TopExp::MapShapes(body.shape, TopAbs_EDGE, edges);
        std::vector<kernel::EdgeRef> rims;
        for (int i = 1; i <= edges.Extent(); ++i) {
            const BRepAdaptor_Curve c(TopoDS::Edge(edges(i)));
            if (c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Location().Z() - 5.0) < 1e-6) {
                rims.push_back(kernel::edgeReferenceTo(body, TopoDS::Edge(edges(i))));
            }
        }
        ASSERT_EQ(rims.size(), static_cast<size_t>(cols * rows));
        doc::Feature fillet;
        fillet.type = doc::FeatureType::Fillet;
        fillet.name = QStringLiteral("Fillet1");
        fillet.fillet.radius = 0.5;
        fillet.fillet.edges = rims;
        p.m.features.push_back(fillet);
        const doc::PartModel before = p.m;
        p.m.features.back().fillet.radius = 0.6; // only the fillet rebuilds
        const double edit = secondsOf([&] { doc::rebuild(p.m, &before); });
        const doc::Feature* f = p.m.feature(fillet.id);
        ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
        std::printf("[ perf ] %2d x %d rims: fillet rebuild %.3f s\n", cols, rows, edit);
        EXPECT_LT(edit, 30.0);
    }
}

TEST(Performance, SolveBigSketch) {
    // A grid of rectangles, each with its relations and two dimensions: a fully defined sketch that
    // grows. Apart, each rectangle's corner is fixed; joined, each corner is dimensioned from the
    // rectangle before it, so the whole sketch is one block of equations. Solving with the analysis
    // (status, what is defined) is what every sketch edit does.
    using sketch::ConstraintType;
    for (const bool joined : {false, true}) {
        for (const int side : {4, 8, 12}) {
            sketch::Sketch s;
            std::vector<sketch::Id> corners;
            for (int i = 0; i < side; ++i) {
                for (int j = 0; j < side; ++j) {
                    const auto lines =
                        sketch::addRectangle(s, {i * 20.0, j * 20.0}, {i * 20.0 + 10.0, j * 20.0 + 10.0});
                    s.addDimension(ConstraintType::Distance, {lines[0]});
                    s.addDimension(ConstraintType::Distance, {lines[1]});
                    const sketch::Id corner = s.curve(lines[0])->p1;
                    corners.push_back(corner);
                    if (!joined || (i == 0 && j == 0)) {
                        s.addRelation(ConstraintType::Fix, {corner});
                    } else if (j > 0) {
                        const sketch::Id below = corners[corners.size() - 2];
                        s.addRelation(ConstraintType::Vertical, {below, corner});
                        s.addDimension(ConstraintType::VerticalDistance, {below, corner});
                    } else {
                        const sketch::Id left = corners[corners.size() - 1 - static_cast<size_t>(side)];
                        s.addRelation(ConstraintType::Horizontal, {left, corner});
                        s.addDimension(ConstraintType::HorizontalDistance, {left, corner});
                    }
                }
            }
            sketch::SolveResult r;
            const double analysed = secondsOf([&] { r = sketch::solve(s); });
            ASSERT_TRUE(r.converged);
            EXPECT_EQ(r.status, sketch::SketchStatus::FullyDefined) << side << (joined ? " joined" : "");
            sketch::SolveOptions quick;
            quick.analyse = false;
            const double plain = secondsOf([&] { sketch::solve(s, quick); });
            // A side given a second, different length: the clash is found and named.
            const sketch::Id last = s.curves().back().id; // the last rectangle's left side
            const sketch::Id clash = s.addDimension(ConstraintType::Distance, {last}, 12.0);
            const double conflict = secondsOf([&] { r = sketch::solve(s); });
            EXPECT_FALSE(r.converged);
            EXPECT_NE(std::find(r.conflicting.begin(), r.conflicting.end(), clash), r.conflicting.end());
            std::printf("[ perf ] %3d rectangles%s: solve %.3f s, with analysis %.3f s, a clash %.3f s\n",
                        side * side, joined ? ", joined" : "", plain, analysed, conflict);
            EXPECT_LT(analysed, 30.0);
            EXPECT_LT(conflict, 30.0);
        }
    }
}

TEST(Performance, FiftyFeaturePart) {
    // PLAN.md 11.2: regenerate a 50-feature part in under a second. A plate, then 24 sketches each
    // with a hole cut through or a pin standing on the top, in turn: 50 features, each one a
    // boolean on a body with more faces than the last.
    doc::PartModel m;
    auto addSketch = [&m](double z, const std::function<void(sketch::Sketch&)>& draw) {
        doc::SketchFeature s;
        s.name = s.planeName = QStringLiteral("Sketch%1").arg(m.sketches.size() + 1);
        s.plane = doc::standardPlane(0);
        s.plane.Translate(gp_Vec(0, 0, z));
        draw(s.sketch);
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        m.sketches.push_back(std::move(s));
        return entry.id;
    };
    const QUuid base = addSketch(0.0, [](sketch::Sketch& s) { sketch::addRectangle(s, {0, 0}, {240, 40}); });
    doc::Feature plate;
    plate.type = doc::FeatureType::Extrude;
    plate.name = QStringLiteral("Extrude1");
    plate.body = QUuid::createUuid();
    plate.extrude.sketch = base;
    plate.extrude.depth = 5.0;
    m.features.push_back(plate);
    for (int i = 0; i < 24; ++i) {
        const bool pin = i % 2 == 1;
        const QUuid sk = addSketch(pin ? 5.0 : 0.0, [i](sketch::Sketch& s) { s.addCircle(5.0 + 10.0 * i, 20.0, 3.0); });
        doc::Feature f;
        f.type = doc::FeatureType::Extrude;
        f.name = QStringLiteral("Feature%1").arg(i + 1);
        f.extrude.sketch = sk;
        f.extrude.cut = !pin;
        f.extrude.end = pin ? doc::EndCondition::Blind : doc::EndCondition::ThroughAll;
        f.extrude.depth = 4.0;
        f.body = QUuid::createUuid();
        m.features.push_back(f);
    }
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
    m.feature(plate.id)->extrude.depth = 6.0;
    const double first = secondsOf([&] { doc::rebuild(m, &before2); });
    std::printf("[ perf ] 50 features: full rebuild %.3f s, last edited %.3f s, first edited %.3f s\n", full, last, first);
    EXPECT_LT(full, 30.0);
}

TEST(Performance, RegionsOfLargeSketches) {
    // Finding the closed regions of a sketch runs on every sketch edit and every rebuild. Two
    // shapes of large sketch: one outline of many short lines (a traced or imported profile), and
    // a grid of many small squares (a perforated sheet).
    for (const int sides : {250, 1000, 4000}) {
        sketch::Sketch s;
        const double r = 50.0;
        auto at = [&](int i) {
            const double a = 2.0 * std::numbers::pi * i / sides;
            return std::pair{r * std::cos(a), r * std::sin(a)};
        };
        for (int i = 0; i < sides; ++i) {
            const auto [x1, y1] = at(i);
            const auto [x2, y2] = at(i + 1);
            s.addLine(x1, y1, x2, y2);
        }
        sketch::Contours c;
        const double seconds = secondsOf([&] { c = sketch::findRegions(s); });
        std::vector<sketch::Issue> issues;
        const double doctor = secondsOf([&] { issues = sketch::diagnose(s, 0.1); });
        std::printf("[ perf ] %d-sided outline: regions %.3f s, sketch doctor %.3f s\n", sides, seconds, doctor);
        EXPECT_TRUE(issues.empty());
        ASSERT_EQ(c.regions.size(), 1u);
        const double area = 0.5 * sides * r * r * std::sin(2.0 * std::numbers::pi / sides);
        EXPECT_NEAR(c.regions[0].area, area, 1e-6 * area);
        EXPECT_LT(seconds + doctor, 5.0);
    }
    for (const int n : {8, 16, 32}) {
        sketch::Sketch s;
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                sketch::addRectangle(s, {10.0 * i, 10.0 * j}, {10.0 * i + 5.0, 10.0 * j + 5.0});
            }
        }
        sketch::Contours c;
        const double seconds = secondsOf([&] { c = sketch::findRegions(s); });
        std::vector<sketch::Issue> issues;
        const double doctor = secondsOf([&] { issues = sketch::diagnose(s, 0.1); });
        std::printf("[ perf ] %d squares: regions %.3f s, sketch doctor %.3f s\n", n * n, seconds, doctor);
        EXPECT_TRUE(issues.empty());
        EXPECT_EQ(c.regions.size(), static_cast<size_t>(n * n));
        EXPECT_LT(seconds + doctor, 5.0);
    }
}

TEST(Performance, ExtrudeSketchWithManyHoles) {
    // A perforated sheet drawn in one sketch: an outline with n x n circles inside, extruded. The
    // sketch's regions become one face with n * n holes.
    for (const int n : {8, 16, 32}) {
        doc::PartModel m;
        doc::SketchFeature sk;
        sk.name = sk.planeName = QStringLiteral("Sketch1");
        sk.plane = doc::standardPlane(0);
        sketch::addRectangle(sk.sketch, {0, 0}, {10.0 * n, 10.0 * n});
        for (int i = 0; i < n; ++i) {
            for (int j = 0; j < n; ++j) {
                sk.sketch.addCircle(5.0 + 10.0 * i, 5.0 + 10.0 * j, 3.0);
            }
        }
        doc::Feature entry;
        entry.id = sk.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        doc::Feature extrude;
        extrude.type = doc::FeatureType::Extrude;
        extrude.name = QStringLiteral("Extrude1");
        extrude.body = QUuid::createUuid();
        extrude.extrude.sketch = sk.id;
        extrude.extrude.depth = 2.0;
        m.sketches.push_back(std::move(sk));
        m.features.push_back(extrude);
        const double seconds = secondsOf([&] { doc::rebuild(m); });
        for (const doc::Feature& f : m.features) {
            ASSERT_EQ(f.state, doc::FeatureState::Ok) << f.name.toStdString() << ": " << f.message.toStdString();
        }
        ASSERT_EQ(m.bodies.size(), 1u);
        const double volume = (100.0 * n * n - n * n * std::numbers::pi * 9.0) * 2.0;
        GProp_GProps props; // not computeStats: its validity check is quadratic in the holes of a face
        BRepGProp::VolumeProperties(m.bodies.front().shape, props);
        EXPECT_NEAR(props.Mass(), volume, 1e-6 * volume);
        std::printf("[ perf ] sheet with %d holes in one sketch: rebuild %.3f s\n", n * n, seconds);
        EXPECT_LT(seconds, 5.0);
    }
}


TEST(Performance, SaveAndOpenALargeSketch) {
    // Saving runs on every save and autosave, opening on every open, solving on every sketch edit:
    // a sketch of 4,096 circles, each with its radius dimension (12,000 entities and relations).
    const int n = 64;
    doc::PartModel m;
    doc::SketchFeature sk;
    sk.name = sk.planeName = QStringLiteral("Sketch1");
    sk.plane = doc::standardPlane(0);
    sketch::addRectangle(sk.sketch, {0, 0}, {10.0 * n, 10.0 * n});
    for (int i = 0; i < n; ++i) {
        for (int j = 0; j < n; ++j) {
            const sketch::Id c = sk.sketch.addCircle(5.0 + 10.0 * i, 5.0 + 10.0 * j, 3.0);
            sk.sketch.addDimension(sketch::ConstraintType::Radius, {c});
        }
    }
    doc::Feature entry;
    entry.id = sk.id;
    entry.type = doc::FeatureType::Sketch;
    m.features.push_back(entry);
    m.sketches.push_back(std::move(sk));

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
    EXPECT_LT(save + open + solve, 5.0);
}
