// Linear and Circular Pattern: where the copies go, copying cuts and bosses, copying bodies,
// directions from edges and faces, following upstream edits, and saving.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"
#include "tests/TimeLimits.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepBndLib.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_Box.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <mutex>
#include <numbers>

using namespace bl;
using sketch::P2;

namespace {

constexpr double kPi = std::numbers::pi;

int namedWith(const kernel::NamedShape& shape, const std::string& prefix) {
    int n = 0;
    for (const auto& [face, name] : shape.faces) {
        n += name.rfind(prefix, 0) == 0 ? 1 : 0;
    }
    return n;
}

double volumeOf(const doc::Body& b) { return kernel::computeStats(b.shape).volume; }

QUuid addSketch(doc::PartModel& m, const std::function<void(sketch::Sketch&)>& draw) {
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch%1").arg(m.sketches.size() + 1);
    s.plane = doc::standardPlane(0);
    draw(s.sketch);
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    m.features.push_back(entry);
    m.sketches.push_back(std::move(s));
    return entry.id;
}

QUuid addExtrude(doc::PartModel& m, const QUuid& sketch, double depth, bool cut) {
    doc::Feature f;
    f.type = doc::FeatureType::Extrude;
    f.name = cut ? QStringLiteral("Cut") : QStringLiteral("Boss");
    if (!cut) {
        f.body = QUuid::createUuid();
    }
    f.extrude.sketch = sketch;
    f.extrude.depth = depth;
    f.extrude.cut = cut;
    m.features.push_back(f);
    return f.id;
}

QUuid addPattern(doc::PartModel& m, const doc::PatternParams& p) {
    doc::Feature f;
    f.type = doc::FeatureType::Pattern;
    f.name = QStringLiteral("Pattern1");
    f.pattern = p;
    m.features.push_back(f);
    doc::rebuild(m);
    return f.id;
}

// A plate (x0..x1, y0..y1, 10 thick) with a hole of radius 3 cut through it at (hx, hy).
struct Plate {
    doc::PartModel m;
    QUuid plate, cut;
};
Plate makePlate(P2 a, P2 b, P2 hole) {
    Plate p;
    p.plate = addExtrude(p.m, addSketch(p.m, [&](sketch::Sketch& s) { sketch::addRectangle(s, a, b); }), 10.0, false);
    p.cut = addExtrude(p.m, addSketch(p.m, [&](sketch::Sketch& s) { s.addCircle(hole.x, hole.y, 3.0); }), 10.0, true);
    return p;
}

double holeVolume(double depth = 10.0) { return kPi * 9.0 * depth; }

doc::AxisRef modelAxis(int which) {
    doc::AxisRef r;
    r.standard = which;
    return r;
}

} // namespace

TEST(Pattern, KernelMove) {
    const kernel::NamedShape box = kernel::namedImport(BRepPrimAPI_MakeBox(10.0, 20.0, 5.0).Shape(), "Box");
    gp_Trsf move;
    move.SetTranslation(gp_Vec(100, 0, 0));
    std::string error;
    const kernel::NamedShape r =
        kernel::transformed(box, move, [](const std::string& name) { return "P/1/" + name; }, &error);
    ASSERT_FALSE(r.isNull()) << error;
    EXPECT_NEAR(kernel::computeStats(r.shape).volume, 1000.0, 1e-6);
    Bnd_Box bounds;
    BRepBndLib::Add(r.shape, bounds);
    EXPECT_NEAR(bounds.CornerMin().X(), 100.0, 1e-6);
    EXPECT_EQ(namedWith(r, "P/1/Box/"), 6);
}

TEST(Pattern, MovesLinearAndCircular) {
    doc::PatternParams p;
    p.direction = modelAxis(0);
    p.spacing = 15.0;
    p.count = 3;
    p.useDirection2 = true;
    p.direction2 = modelAxis(1);
    p.reverse2 = true;
    p.count2 = 2;
    p.skip = {4};
    const auto moves = doc::patternMoves(p, doc::BuildState{});
    ASSERT_TRUE(moves);
    ASSERT_EQ(moves->size(), 4u); // 6 places, less the original and the skipped one
    std::vector<int> numbers;
    for (const auto& [n, t] : *moves) {
        numbers.push_back(n);
    }
    EXPECT_EQ(numbers, (std::vector<int>{1, 2, 3, 5}));
    const gp_Pnt last = gp_Pnt(0, 0, 0).Transformed(moves->back().second);
    EXPECT_NEAR(last.X(), 30.0, 1e-9);
    EXPECT_NEAR(last.Y(), -10.0, 1e-9);

    doc::PatternParams c;
    c.type = doc::PatternType::Circular;
    c.direction = modelAxis(2);
    c.count = 4;
    const auto round = doc::patternMoves(c, doc::BuildState{});
    ASSERT_TRUE(round);
    ASSERT_EQ(round->size(), 3u);
    const gp_Pnt quarter = gp_Pnt(10, 0, 0).Transformed(round->front().second);
    EXPECT_NEAR(quarter.X(), 0.0, 1e-9);
    EXPECT_NEAR(quarter.Y(), 10.0, 1e-9);
    c.angle = 90.0;
    c.count = 3; // 0, 45 and 90 degrees
    const auto part = doc::patternMoves(c, doc::BuildState{});
    ASSERT_TRUE(part);
    const gp_Pnt end = gp_Pnt(10, 0, 0).Transformed(part->back().second);
    EXPECT_NEAR(end.X(), 0.0, 1e-9);
    EXPECT_NEAR(end.Y(), 10.0, 1e-9);

    c.count = 1;
    QString why;
    EXPECT_FALSE(doc::patternMoves(c, doc::BuildState{}, &why));
    EXPECT_FALSE(why.isEmpty());
}

TEST(Pattern, LinearCopiesOfAHole) {
    Plate p = makePlate(P2{0, 0}, P2{100, 40}, P2{10, 20});
    doc::PatternParams params;
    params.features = {p.cut};
    params.direction = modelAxis(0);
    params.spacing = 20.0;
    params.count = 4;
    const QUuid id = addPattern(p.m, params);
    const doc::Feature* f = p.m.feature(id);
    ASSERT_EQ(f->state, doc::FeatureState::Ok) << f->message.toStdString();
    ASSERT_EQ(p.m.bodies.size(), 1u);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 100.0 * 40.0 * 10.0 - 4 * holeVolume(), 1e-3);
    const std::string key = doc::namingKey(id);
    for (int n = 1; n <= 3; ++n) {
        EXPECT_GT(namedWith(p.m.bodies.front().named, key + "/" + std::to_string(n) + "/"), 0) << n;
    }

    // Upstream edits: a shallower cut makes shallower copies.
    p.m.feature(p.cut)->extrude.depth = 5.0;
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(id)->state, doc::FeatureState::Ok);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 100.0 * 40.0 * 10.0 - 4 * holeVolume(5.0), 1e-3);
}

TEST(Pattern, CopiesThatMissWarn) {
    Plate p = makePlate(P2{0, 0}, P2{100, 40}, P2{10, 20});
    doc::PatternParams params;
    params.features = {p.cut};
    params.direction = modelAxis(0);
    params.spacing = 40.0;
    params.count = 4; // the last one, at x = 130, is off the plate
    const QUuid id = addPattern(p.m, params);
    const doc::Feature* f = p.m.feature(id);
    EXPECT_EQ(f->state, doc::FeatureState::Warning);
    EXPECT_FALSE(f->message.isEmpty());
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 100.0 * 40.0 * 10.0 - 3 * holeVolume(), 1e-3);
}

TEST(Pattern, TwoDirectionsAndSkips) {
    Plate p = makePlate(P2{0, 0}, P2{100, 40}, P2{10, 10});
    doc::PatternParams params;
    params.features = {p.cut};
    params.direction = modelAxis(0);
    params.spacing = 20.0;
    params.count = 3;
    params.useDirection2 = true;
    params.direction2 = modelAxis(1);
    params.spacing2 = 20.0;
    params.count2 = 2;
    const QUuid id = addPattern(p.m, params);
    ASSERT_EQ(p.m.feature(id)->state, doc::FeatureState::Ok) << p.m.feature(id)->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 100.0 * 40.0 * 10.0 - 6 * holeVolume(), 1e-3);

    p.m.feature(id)->pattern.skip = {4};
    doc::rebuild(p.m);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 100.0 * 40.0 * 10.0 - 5 * holeVolume(), 1e-3);
}

TEST(Pattern, CircularCopiesOfAHole) {
    Plate p = makePlate(P2{-30, -30}, P2{30, 30}, P2{20, 0});
    doc::PatternParams params;
    params.type = doc::PatternType::Circular;
    params.features = {p.cut};
    params.direction = modelAxis(2);
    params.count = 6;
    const QUuid id = addPattern(p.m, params);
    ASSERT_EQ(p.m.feature(id)->state, doc::FeatureState::Ok) << p.m.feature(id)->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 60.0 * 60.0 * 10.0 - 6 * holeVolume(), 1e-3);

    // Over 90 degrees only: three holes, 45 degrees apart.
    p.m.feature(id)->pattern.angle = 90.0;
    p.m.feature(id)->pattern.count = 3;
    doc::rebuild(p.m);
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 60.0 * 60.0 * 10.0 - 3 * holeVolume(), 1e-3);
}

TEST(Pattern, AxisFromAFaceOrAnEdge) {
    // A plate with a hole of radius 5 at (50, 0): copies of the small hole at (35, 0) go round it.
    Plate p;
    p.plate = addExtrude(p.m, addSketch(p.m, [](sketch::Sketch& s) {
                             sketch::addRectangle(s, P2{20, -30}, P2{80, 30});
                             s.addCircle(50.0, 0.0, 5.0);
                         }),
                         10.0, false);
    p.cut = addExtrude(p.m, addSketch(p.m, [](sketch::Sketch& s) { s.addCircle(35.0, 0.0, 3.0); }), 10.0, true);
    doc::rebuild(p.m);
    ASSERT_EQ(p.m.bodies.size(), 1u);
    const doc::Body body = p.m.bodies.front(); // the plate before the pattern
    TopoDS_Face bore;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        if (BRepAdaptor_Surface(TopoDS::Face(it.Current())).GetType() == GeomAbs_Cylinder &&
            std::abs(BRepAdaptor_Surface(TopoDS::Face(it.Current())).Cylinder().Radius() - 5.0) < 1e-6) {
            bore = TopoDS::Face(it.Current());
        }
    }
    ASSERT_FALSE(bore.IsNull());
    // The bore of the plate's own feature (it is there before the cut, so its name is stable).
    doc::PatternParams params;
    params.type = doc::PatternType::Circular;
    params.features = {p.cut};
    params.direction.face = kernel::referenceTo(body.named, bore);
    params.count = 4;
    const QUuid id = addPattern(p.m, params);
    ASSERT_EQ(p.m.feature(id)->state, doc::FeatureState::Ok) << p.m.feature(id)->message.toStdString();
    const double plate = 60.0 * 60.0 * 10.0 - kPi * 25.0 * 10.0;
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), plate - 4 * holeVolume(), 1e-3);

    // Linear along the plate's long edge (y = -30, along X): one copy 30 mm on, clear of the bore.
    TopoDS_Edge edge;
    for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
        BRepAdaptor_Curve c(TopoDS::Edge(it.Current()));
        if (c.GetType() == GeomAbs_Line && std::abs(c.Line().Direction().X()) > 0.999 &&
            std::abs(c.Value(c.FirstParameter()).Y() + 30.0) < 1e-6) {
            edge = TopoDS::Edge(it.Current());
            break;
        }
    }
    ASSERT_FALSE(edge.IsNull());
    doc::Feature& f = *p.m.feature(id);
    f.pattern.type = doc::PatternType::Linear;
    f.pattern.direction = {};
    f.pattern.direction.edge = kernel::edgeReferenceTo(body.named, edge);
    f.pattern.spacing = 30.0;
    f.pattern.count = 2;
    const gp_Dir along = doc::resolveAxis(f.pattern.direction, *p.m.features[3].after)->Direction();
    if (along.X() < 0) {
        f.pattern.reverse = true; // the edge may run either way
    }
    doc::rebuild(p.m);
    ASSERT_EQ(p.m.feature(id)->state, doc::FeatureState::Ok) << p.m.feature(id)->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), plate - 2 * holeVolume(), 1e-3);
}

TEST(Pattern, CopiesOfABoss) {
    // A 10 x 10 x 10 block, its boss copied along X: apart, the copies are bodies of their own.
    doc::PartModel m;
    const QUuid boss =
        addExtrude(m, addSketch(m, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, 0}, P2{10, 10}); }), 10.0,
                   false);
    doc::PatternParams params;
    params.features = {boss};
    params.direction = modelAxis(0);
    params.spacing = 20.0;
    params.count = 3;
    const QUuid id = addPattern(m, params);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    ASSERT_EQ(m.bodies.size(), 3u);
    const QUuid second = m.bodies[1].id;
    doc::rebuild(m);
    EXPECT_EQ(m.bodies[1].id, second); // same id every rebuild

    // Touching (10 mm apart): merged into one.
    m.feature(id)->pattern.spacing = 10.0;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    EXPECT_NEAR(volumeOf(m.bodies.front()), 3000.0, 1e-6);
}

TEST(Pattern, CopiesOfBodies) {
    doc::PartModel m;
    addExtrude(m, addSketch(m, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, 0}, P2{10, 10}); }), 10.0,
               false);
    doc::PatternParams params; // no features: all bodies
    params.direction = modelAxis(1);
    params.spacing = 10.0;
    params.count = 4;
    const QUuid id = addPattern(m, params);
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    ASSERT_EQ(m.bodies.size(), 1u); // touching copies merge
    EXPECT_NEAR(volumeOf(m.bodies.front()), 4000.0, 1e-6);

    m.feature(id)->pattern.merge = false;
    doc::rebuild(m);
    EXPECT_EQ(m.bodies.size(), 4u);

    m.feature(id)->pattern.bodies = {QUuid::createUuid()}; // gone
    doc::rebuild(m);
    EXPECT_EQ(m.feature(id)->state, doc::FeatureState::Error);
}

TEST(Pattern, CopiesOnlyEarlierFeatures) {
    Plate p = makePlate(P2{0, 0}, P2{100, 40}, P2{10, 20});
    doc::PatternParams params;
    params.features = {p.cut};
    params.direction = modelAxis(0);
    params.count = 2;
    const QUuid id = addPattern(p.m, params);
    ASSERT_EQ(p.m.feature(id)->state, doc::FeatureState::Ok);
    // Moved before the cut it copies: an error, not a crash.
    std::rotate(p.m.features.begin() + 3, p.m.features.begin() + 4, p.m.features.end());
    ASSERT_EQ(p.m.features[3].id, id);
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(id)->state, doc::FeatureState::Error);
}

TEST(Pattern, SavesAndLoads) {
    Plate p = makePlate(P2{0, 0}, P2{100, 40}, P2{10, 10});
    doc::PatternParams params;
    params.features = {p.cut};
    params.direction = modelAxis(0);
    params.spacing = 20.0;
    params.count = 3;
    params.useDirection2 = true;
    params.direction2 = modelAxis(1);
    params.reverse2 = false;
    params.spacing2 = 20.0;
    params.skip = {2};
    const QUuid id = addPattern(p.m, params);
    p.m.linearPatternCount = 1;
    p.m.circularPatternCount = 2;
    const double volume = volumeOf(p.m.bodies.front());

    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("pattern.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(p.m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    const doc::Feature* f = loaded.model.feature(id);
    ASSERT_NE(f, nullptr);
    EXPECT_EQ(f->type, doc::FeatureType::Pattern);
    EXPECT_TRUE(f->pattern == p.m.feature(id)->pattern);
    EXPECT_EQ(f->state, doc::FeatureState::Ok);
    EXPECT_EQ(loaded.model.linearPatternCount, 1);
    EXPECT_EQ(loaded.model.circularPatternCount, 2);
    EXPECT_NEAR(volumeOf(loaded.model.bodies.front()), volume, 1e-6);
}

TEST(Pattern, OverlappingCopies) {
    // Copies closer than their size overlap each other, not just the body: the booleans must
    // still give the union of them.
    {
        Plate p = makePlate(P2{0, 0}, P2{100, 40}, P2{10, 20});
        doc::PatternParams params;
        params.features = {p.cut};
        params.direction = modelAxis(0);
        params.spacing = 4.0; // holes of radius 3, 4 apart
        params.count = 4;
        const QUuid id = addPattern(p.m, params);
        ASSERT_EQ(p.m.feature(id)->state, doc::FeatureState::Ok) << p.m.feature(id)->message.toStdString();
        ASSERT_EQ(p.m.bodies.size(), 1u);
        // Four circles in a row, each overlapping the next by a lens.
        const double r = 3.0, d = 4.0;
        const double lens = 2 * r * r * std::acos(d / (2 * r)) - d / 2 * std::sqrt(4 * r * r - d * d);
        const double slot = 4 * kPi * r * r - 3 * lens;
        EXPECT_TRUE(kernel::checkGeometry(p.m.bodies.front().shape).valid);
        EXPECT_NEAR(volumeOf(p.m.bodies.front()), 100.0 * 40.0 * 10.0 - slot * 10.0, 1e-3);
    }
    {
        doc::PartModel m;
        const QUuid boss =
            addExtrude(m, addSketch(m, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, 0}, P2{10, 10}); }),
                       10.0, false);
        doc::PatternParams params;
        params.features = {boss};
        params.direction = modelAxis(0);
        params.spacing = 4.0; // blocks 10 wide, 4 apart: one block 22 long
        params.count = 4;
        const QUuid id = addPattern(m, params);
        ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
        ASSERT_EQ(m.bodies.size(), 1u);
        EXPECT_TRUE(kernel::checkGeometry(m.bodies.front().shape).valid);
        EXPECT_NEAR(volumeOf(m.bodies.front()), 22.0 * 10.0 * 10.0, 1e-6);
    }
    {
        doc::PartModel m;
        addExtrude(m, addSketch(m, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{0, 0}, P2{10, 10}); }), 10.0,
                   false);
        doc::PatternParams params; // copies of the body
        params.direction = modelAxis(1);
        params.spacing = 3.0;
        params.count = 5;
        const QUuid id = addPattern(m, params);
        ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
        ASSERT_EQ(m.bodies.size(), 1u);
        EXPECT_TRUE(kernel::checkGeometry(m.bodies.front().shape).valid);
        EXPECT_NEAR(volumeOf(m.bodies.front()), 10.0 * 10.0 * 22.0, 1e-6);
    }
}

TEST(Pattern, KernelFuseInPairs) {
    // Twelve copies of a box turned about an axis through it, all overlapping one another: joined in
    // pairs they make the same solid as one union of them all, with the names of every copy.
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(gp_Pnt(-20, -5, 0), gp_Pnt(20, 5, 10)).Shape();
    std::vector<kernel::NamedShape> copies;
    BRepAlgoAPI_Fuse once;
    NCollection_List<TopoDS_Shape> arguments, tools;
    for (int k = 0; k < 12; ++k) {
        gp_Trsf turn;
        turn.SetRotation(gp::OX(), 2.0 * kPi * k / 12);
        const TopoDS_Shape copy = BRepBuilderAPI_Transform(box, turn, true).Shape();
        copies.push_back(kernel::namedImport(copy, "C" + std::to_string(k)));
        (k == 0 ? arguments : tools).Append(copy);
    }
    once.SetArguments(arguments);
    once.SetTools(tools);
    once.Build();
    ASSERT_TRUE(once.IsDone());
    std::string error;
    const kernel::NamedShape joined = kernel::fuseInPairs(copies, &error);
    ASSERT_FALSE(joined.isNull()) << error;
    EXPECT_TRUE(kernel::checkGeometry(joined.shape).valid);
    const double expected = kernel::computeStats(once.Shape()).volume;
    EXPECT_NEAR(kernel::computeStats(joined.shape).volume, expected, 1e-6 * expected);
    for (int k = 0; k < 12; ++k) {
        EXPECT_GT(namedWith(joined, "C" + std::to_string(k) + "/"), 0) << k;
    }

    // Twice as many are crowded (276 overlaps). Rows and grids of neighbours are not: 4 x 3 boxes,
    // each overlapping those round it.
    std::vector<kernel::NamedShape> star;
    for (int k = 0; k < 24; ++k) {
        gp_Trsf turn;
        turn.SetRotation(gp::OX(), 2.0 * kPi * k / 24);
        star.push_back(kernel::namedImport(BRepBuilderAPI_Transform(box, turn, true).Shape(), "S"));
    }
    EXPECT_TRUE(kernel::crowded(star));
    std::vector<kernel::NamedShape> grid;
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 3; ++j) {
            grid.push_back(kernel::namedImport(BRepPrimAPI_MakeBox(gp_Pnt(8.0 * i, 8.0 * j, 0), 10.0, 10.0, 10.0).Shape(), "G"));
        }
    }
    EXPECT_FALSE(kernel::crowded(grid));
}

TEST(Pattern, FuseInPairsIsOneOperationToStop) {
    // Its steps are short, but the stop check is asked the seconds since the whole began, so that Esc
    // stops it once it has run a second (LongOperations.cpp): near the end, nearly all of its time.
    // Counted from the start of each step they stayed under the longest step: 0.06 s of 0.46 s.
    static std::mutex lock;
    static std::vector<double> asked;
    asked.clear();
    struct Reset {
        ~Reset() { kernel::setStopCheck(nullptr); }
    } reset;
    kernel::setStopCheck([](double seconds) {
        const std::lock_guard<std::mutex> hold(lock);
        asked.push_back(seconds);
        return false;
    });
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(gp_Pnt(-20, -5, 0), gp_Pnt(20, 5, 10)).Shape();
    std::vector<kernel::NamedShape> copies;
    for (int k = 0; k < 24; ++k) {
        gp_Trsf turn;
        turn.SetRotation(gp::OX(), 2.0 * kPi * k / 24);
        copies.push_back(kernel::namedImport(BRepBuilderAPI_Transform(box, turn, true).Shape(), "C"));
    }
    std::string error;
    const auto start = std::chrono::steady_clock::now();
    ASSERT_FALSE(kernel::fuseInPairs(copies, &error).isNull()) << error;
    const double took = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    kernel::setStopCheck(nullptr);
    ASSERT_FALSE(asked.empty());
    const double latest = *std::max_element(asked.begin(), asked.end());
    EXPECT_GT(latest, 0.6 * took) << took;

    // After it, a join on its own counts from its own start again.
    asked.clear();
    kernel::setStopCheck([](double seconds) {
        const std::lock_guard<std::mutex> hold(lock);
        asked.push_back(seconds);
        return false;
    });
    ASSERT_FALSE(kernel::fuse(copies[0], copies[1], &error).isNull());
    const double first = asked.empty() ? 1.0 : *std::min_element(asked.begin(), asked.end());
    EXPECT_LT(first, latest);
}

TEST(Pattern, CrowdedCopiesOfABody) {
    // 60 copies of a body turned about an axis along its bottom face all overlap one another. One
    // union of them all took 13 s; joined in pairs about 1 s. Together they nearly fill the solid
    // the body sweeps turning round, a cylinder as long as the body and as wide as its far corners:
    // all of it but gaps between the far corners, outside the body's far face (radius 10).
    doc::PartModel m;
    addExtrude(m, addSketch(m, [](sketch::Sketch& s) { sketch::addRectangle(s, P2{-20, -5}, P2{20, 5}); }), 10.0, false);
    doc::PatternParams params; // copies of the body, about the X axis
    params.type = doc::PatternType::Circular;
    params.direction = modelAxis(0);
    params.count = 60;
    const auto start = std::chrono::steady_clock::now();
    const QUuid id = addPattern(m, params);
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
    ASSERT_EQ(m.feature(id)->state, doc::FeatureState::Ok) << m.feature(id)->message.toStdString();
    ASSERT_EQ(m.bodies.size(), 1u);
    EXPECT_TRUE(kernel::checkGeometry(m.bodies.front().shape).valid);
    EXPECT_LT(seconds, test::timeLimit(8.0));
    const double swept = 40.0 * kPi * (5.0 * 5.0 + 10.0 * 10.0);
    EXPECT_LT(volumeOf(m.bodies.front()), swept);
    EXPECT_GT(volumeOf(m.bodies.front()), 0.975 * swept);
}

TEST(Pattern, EachSeedsMissesCount) {
    // Two holes copied along X: the first one's copies all land on the plate, the second one's
    // last copy (x = 110) is off it. The miss must not hide behind the other hole's copy 2.
    Plate p = makePlate(P2{0, 0}, P2{100, 40}, P2{10, 20});
    const QUuid second =
        addExtrude(p.m, addSketch(p.m, [](sketch::Sketch& s) { s.addCircle(30, 10, 3.0); }), 10.0, true);
    doc::PatternParams params;
    params.features = {p.cut, second};
    params.direction = modelAxis(0);
    params.spacing = 40.0;
    params.count = 3;
    const QUuid id = addPattern(p.m, params);
    EXPECT_EQ(p.m.feature(id)->state, doc::FeatureState::Warning) << p.m.feature(id)->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m.bodies.front()), 100.0 * 40.0 * 10.0 - 5 * holeVolume(), 1e-3);
}
