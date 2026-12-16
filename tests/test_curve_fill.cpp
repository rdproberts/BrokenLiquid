#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/PatternLayout.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bl;

namespace {

using Type = doc::FeatureType;
using Layout = doc::FillLayout;
constexpr double pi = std::numbers::pi;

doc::PatternParams& addCurve(doc::PartModel& m, const sketch::Sketch& path) {
    auto& block = m.features.emplace_back();
    block.type = Type::Primitive;
    block.body = QUuid::createUuid();
    block.primitive.x = 10;
    block.primitive.width = 4;
    block.primitive.depth = 2;
    block.primitive.height = 3;
    const auto id = block.body;
    auto& sk = m.sketches.emplace_back();
    sk.sketch = path;
    auto& entry = m.features.emplace_back();
    entry.type = Type::Sketch;
    entry.id = sk.id;
    auto& f = m.features.emplace_back();
    f.type = Type::Pattern;
    f.name = QStringLiteral("CurvePattern1");
    f.pattern.type = doc::PatternType::Curve;
    f.pattern.bodies = {id};
    f.pattern.sketch = sk.id;
    f.pattern.merge = false;
    return f.pattern;
}

void checkCopy(const doc::Body& copy, double x, double y, bool turned) {
    const auto props = kernel::computeStats(copy.shape);
    EXPECT_NEAR((props.bbox[0] + props.bbox[3]) / 2, x, 1e-4);
    EXPECT_NEAR((props.bbox[1] + props.bbox[4]) / 2, y, 1e-4);
    EXPECT_NEAR(props.bbox[3] - props.bbox[0], turned ? 2 : 4, 1e-4);
}

doc::PartModel fillPlate(bool round, Layout layout) {
    doc::PartModel m;
    auto& base = m.features.emplace_back();
    base.type = Type::Primitive;
    base.primitive.width = base.primitive.depth = base.primitive.diameter = 50.4;
    base.primitive.height = 10;
    if (round) {
        base.primitive.kind = doc::PrimitiveKind::Cylinder;
    }
    const auto cap = doc::namingKey(base.id) + "/EndCap";
    auto& hole = m.features.emplace_back();
    hole.type = Type::Primitive;
    hole.primitive.kind = doc::PrimitiveKind::Cylinder;
    hole.primitive.diameter = 4;
    hole.primitive.cut = true;
    const auto seed = hole.id;
    doc::rebuild(m);
    const auto& body = m.bodies.front().named;
    const auto face = kernel::referenceTo(body, body.find(cap).at(0));
    auto& f = m.features.emplace_back();
    f.type = Type::Pattern;
    f.name = QStringLiteral("FillPattern1");
    f.pattern.type = doc::PatternType::Fill;
    f.pattern.features = {seed};
    f.pattern.face = face;
    f.pattern.layout = layout;
    f.pattern.spacing = 10;
    f.pattern.margin = 3;
    f.pattern.angle = 0;
    return m;
}

} // namespace

TEST(CurveFill, BenchmarkModel) {
    auto m = bench::curveFillPlate();
    doc::rebuild(m);
    EXPECT_TRUE(bench::allBuilt(m));
    ASSERT_EQ(m.bodies.size(), 5u);
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).volume, 48000 - 35 * 40 * pi, 1e-4);
}

TEST(CurveFill, WholeLineAndFixedSpacingSkip) {
    doc::PartModel m;
    sketch::Sketch path;
    path.addLine(10, 0, 70, 0);
    auto& p = addCurve(m, path);
    p.count = 4;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 4u);
    checkCopy(m.bodies[1], 30, 0, false);
    checkCopy(m.bodies[3], 70, 0, false);
    p.equal = false;
    p.spacing = 12;
    p.skip = {2};
    p.turn = true;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 3u);
    checkCopy(m.bodies[2], 46, 0, false);
}

TEST(CurveFill, ArcAndClosedSplineFollowTangent) {
    for (bool closed : {false, true}) {
        sketch::Sketch path;
        if (closed) {
            path.addSpline({{10, 0}, {0, 10}, {-10, 0}, {0, -10}}, true, 3, true);
        } else {
            path.addArc(0, 0, 10, 0, -10, 0);
        }
        doc::PartModel m;
        auto& p = addCurve(m, path);
        p.count = closed ? 4 : 3;
        for (bool turn : {false, true}) {
            p.turn = turn;
            doc::rebuild(m);
            ASSERT_EQ(m.bodies.size(), static_cast<size_t>(p.count)) << m.features.back().message.toStdString();
            checkCopy(m.bodies[1], 0, 10, turn);
            checkCopy(m.bodies[2], -10, 0, false);
            if (closed) {
                checkCopy(m.bodies[3], 0, -10, turn);
            }
        }
    }
}

TEST(CurveFill, TwoEdgesOfOneFace) {
    doc::PartModel m;
    auto& block = m.features.emplace_back();
    block.type = Type::Primitive;
    block.primitive.width = block.primitive.depth = 20;
    doc::rebuild(m);
    const auto& body = m.bodies.front().named;
    doc::PatternParams p;
    p.type = doc::PatternType::Curve;
    p.count = 5;
    for (gp_Pnt midpoint : {gp_Pnt(0, -10, 20), gp_Pnt(10, 0, 20)}) {
        for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
            auto ref = kernel::edgeReferenceTo(body, TopoDS::Edge(it.Current()));
            if (ref.signature.middle.IsEqual(midpoint, 1e-5)) {
                p.edges.push_back(ref);
                break;
            }
        }
    }
    ASSERT_EQ(p.edges.size(), 2u);
    for (bool turn : {false, true}) {
        p.turn = turn;
        QString why;
        const auto moves = doc::layoutPattern(p, *block.after, m, &why);
        ASSERT_TRUE(moves) << why.toStdString();
        ASSERT_EQ(moves->size(), 4u);
        const gp_Pnt start(-10, -10, 20);
        EXPECT_TRUE(start.Transformed(moves->back().second).IsEqual(gp_Pnt(10, 10, 20), 1e-6));
        const gp_Dir x(1, 0, 0);
        EXPECT_TRUE(x.Transformed(moves->back().second).IsEqual(turn ? gp_Dir(0, 1, 0) : x, 1e-6));
    }
}

TEST(CurveFill, RotatedGridRespectsInnerBoundaryAndLimit) {
    auto m = bench::curveFillPlate();
    auto& p = m.features.at(3).pattern;
    auto& outline = m.sketches.front().sketch;
    outline.addCircle(10, 0, 3); // removes one site that would otherwise fit
    doc::rebuild(m);
    EXPECT_TRUE(bench::allBuilt(m));
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).volume, 48000 - 34 * 40 * pi, 1e-4);
    p.angle = 45;
    p.limitFill = true;
    p.count = 5;
    p.skip = {2};
    doc::rebuild(m);
    EXPECT_TRUE(bench::allBuilt(m));
    const auto& plate = m.bodies.front();
    EXPECT_NEAR(kernel::computeStats(plate.shape).volume, 48000 - 4 * 40 * pi, 1e-4);
    for (const auto& [face, name] : plate.named.faces) {
        if (name.starts_with(doc::namingKey(m.features[3].id) + "/")) {
            const auto centre = kernel::signatureOf(face).centroid;
            EXPECT_NEAR(std::abs(centre.X()), 10 / std::sqrt(2.0), 1e-5);
            EXPECT_NEAR(std::abs(centre.Y()), 10 / std::sqrt(2.0), 1e-5);
        }
    }
}

TEST(CurveFill, RoundAndRectangularFacesKeepTheMargin) {
    for (bool round : {false, true}) {
        for (auto layout : {Layout::Square, Layout::Staggered, Layout::Rings}) {
            auto m = fillPlate(round, layout);
            doc::rebuild(m);
            const auto& f = m.features.back();
            ASSERT_EQ(f.state, doc::FeatureState::Ok) << f.message.toStdString();
            const int holes = layout == Layout::Square ? (round ? 13 : 25)
                              : layout == Layout::Staggered ? (round ? 19 : 23) : 20;
            const auto& body = m.bodies.front();
            const double plate = round ? pi * 25.2 * 25.2 : 50.4 * 50.4;
            EXPECT_NEAR(kernel::computeStats(body.shape).volume, 10 * (plate - holes * 4 * pi), 1e-4);
            int copies = 0;
            for (const auto& [face, name] : body.named.faces) {
                if (name.starts_with(doc::namingKey(f.id) + "/")) {
                    const auto centre = kernel::signatureOf(face).centroid;
                    const double r = round ? std::hypot(centre.X(), centre.Y())
                                           : std::max(std::abs(centre.X()), std::abs(centre.Y()));
                    EXPECT_LE(r + 2 + 3, 25.2 + 1e-6);
                    ++copies;
                }
            }
            EXPECT_EQ(copies, holes - 1);
        }
    }
}

TEST(CurveFill, LongNarrowFace) {
    auto m = fillPlate(false, Layout::Square);
    m.features.front().primitive.width = 1601;
    m.features.front().primitive.depth = 12;
    const auto p = m.features.back().pattern;
    m.features.pop_back();
    doc::rebuild(m);
    QString why;
    const auto moves = doc::layoutPattern(p, *m.features.back().after, m, &why);
    ASSERT_TRUE(moves) << why.toStdString();
    EXPECT_EQ(moves->size(), 158u);
}

TEST(CurveFill, InvalidInputLeavesOriginal) {
    doc::PartModel m;
    sketch::Sketch path;
    path.addLine(0, 0, 10, 0);
    auto& p = addCurve(m, path);
    for (int i = 0; i < 3; ++i) {
        p.count = i == 0 ? 1 : 3;
        p.equal = false;
        p.spacing = 20;
        if (i == 2) {
            p.sketch = {};
        }
        doc::rebuild(m);
        EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
        EXPECT_FALSE(m.features.back().message.isEmpty());
        EXPECT_EQ(m.bodies.size(), 1u);
    }
    auto fill = fillPlate(true, Layout::Rings);
    fill.features.back().pattern.margin = 30;
    doc::rebuild(fill);
    EXPECT_EQ(fill.features.back().state, doc::FeatureState::Error);
}

TEST(CurveFill, NamedCopyAfterCountEditSaveAndUndo) {
    doc::PartModel m;
    sketch::Sketch path;
    path.addLine(10, 0, 70, 0);
    addCurve(m, path);
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 3u);
    const auto& copy = m.bodies.at(1).named;
    auto& fillet = m.features.emplace_back();
    fillet.type = Type::Fillet;
    fillet.fillet.radius = 0.3;
    for (TopExp_Explorer it(copy.shape, TopAbs_EDGE); it.More(); it.Next()) {
        auto ref = kernel::edgeReferenceTo(copy, TopoDS::Edge(it.Current()));
        if (ref.signature.middle.IsEqual(gp_Pnt(42, 1, 1.5), 1e-5)) {
            fillet.fillet.edges.push_back(ref);
            break;
        }
    }
    ASSERT_EQ(fillet.fillet.edges.size(), 1u);
    doc::rebuild(m);
    ASSERT_EQ(fillet.state, doc::FeatureState::Ok);
    QTemporaryDir dir;
    const auto pathName = dir.filePath(QStringLiteral("path.blpart"));
    QString why;
    ASSERT_TRUE(doc::savePart(m, pathName, &why));
    auto loaded = doc::loadPart(pathName);
    ASSERT_TRUE(loaded.ok);
    doc::Document d(doc::DocumentType::Part, pathName, std::move(loaded.model));
    ASSERT_TRUE(d.transact(QStringLiteral("Count"), [&](doc::PartModel& next) {
        return doc::setModelValue(next, QStringLiteral("CurvePattern1.Count"), QStringLiteral("4"), &why);
    }));
    ASSERT_EQ(d.model().bodies.size(), 4u);
    const auto& round = d.model().features.back();
    EXPECT_EQ(round.state, doc::FeatureState::Ok);
    const auto name = doc::namingKey(round.id) + "/Blend(" + round.fillet.edges.front().name() + ")";
    const auto faces = d.model().bodies.at(1).named.find(name);
    ASSERT_EQ(faces.size(), 1u);
    EXPECT_NEAR(kernel::signatureOf(faces.front()).centroid.X(), 32, 0.3);
    d.undo();
    EXPECT_EQ(d.model().bodies.size(), 3u);
}
