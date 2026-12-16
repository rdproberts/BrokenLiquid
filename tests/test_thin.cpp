#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <numbers>

using namespace bl;

namespace {

constexpr double pi = std::numbers::pi;
using Side = doc::ThinSide;
enum class Outline { Corner, Arc, Rectangle };

doc::PartModel part(Outline outline, Side side, bool turn) {
    doc::PartModel m;
    auto& s = m.sketches.emplace_back();
    s.name = QStringLiteral("Sketch1");
    if (turn) {
        const auto axis = s.sketch.addLine(0, 0, 0, 10);
        s.sketch.curve(axis)->construction = true;
    }
    if (outline == Outline::Corner) {
        s.sketch.addLine(10, 0, 20, 0);
        s.sketch.addLine(20, 10, 20, 0); // second line drawn backwards
    } else if (outline == Outline::Arc) {
        s.sketch.addArc(20, 0, 15, 0, 25, 0);
    } else {
        sketch::addRectangle(s.sketch, {10, 0}, {20, 10});
    }
    auto& entry = m.features.emplace_back();
    entry.type = doc::FeatureType::Sketch;
    entry.id = s.id;
    auto& f = m.features.emplace_back();
    f.type = turn ? doc::FeatureType::Revolve : doc::FeatureType::Extrude;
    f.name = turn ? QStringLiteral("Revolve1") : QStringLiteral("Extrude1");
    (turn ? f.revolve.sketch : f.extrude.sketch) = s.id;
    auto& p = turn ? f.revolve.thin : f.extrude.thin;
    p = {true, 2, side, false};
    return m;
}

void check(doc::PartModel& m, double volume, std::array<double, 6> bounds) {
    doc::rebuild(m);
    const auto& f = m.features.back();
    ASSERT_EQ(f.state, doc::FeatureState::Ok) << f.message.toStdString();
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto& body = m.bodies.front();
    const auto stats = kernel::computeStats(body.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_NEAR(stats.volume, volume, 1e-6 * volume);
    for (int i = 0; i < 6; ++i) {
        EXPECT_NEAR(stats.bbox[i], bounds[i], 1e-5) << i;
    }
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        EXPECT_FALSE(body.named.namesOf(it.Current()).empty());
    }
}

void checkBoth(Outline outline, Side side, double area, double turnedVolume,
               double left, double bottom, double right, double top) {
    SCOPED_TRACE(static_cast<int>(side));
    auto straight = part(outline, side, false);
    check(straight, area * 10, {left, bottom, 0, right, top, 10});
    auto turned = part(outline, side, true);
    check(turned, turnedVolume, {-right, bottom, -right, right, top, right});
}

} // namespace

TEST(Thin, OpenChainArcAndRectangleOnEachSide) {
    for (Side side : {Side::First, Side::Second, Side::Both}) {
        const double out = side == Side::First ? 2 : side == Side::Second ? 0 : 1;
        const double in = 2 - out;
        // The horizontal and vertical legs give two coaxial rings of different heights.
        const double r = 20 + out, bore = 20 - in;
        const double rings = pi * (2 * (r * r - 100) + (10 - in) * (r * r - bore * bore));
        checkBoth(Outline::Corner, side, 2 * (10 + out + 10 - in), rings, 10, -out, r, 10);

        // The half annulus and the square frame are symmetric about x = 20 and x = 15.
        const double arc = pi / 2 * ((5 + out) * (5 + out) - (5 - in) * (5 - in));
        checkBoth(Outline::Arc, side, arc, 40 * pi * arc, 15 - out, -5 - out, 25 + out, 0);
        const double outer = 10 + 2 * out, inner = 10 - 2 * in;
        const double frame = outer * outer - inner * inner;
        checkBoth(Outline::Rectangle, side, frame, 30 * pi * frame, 10 - out, -out, r, 10 + out);
    }
}

TEST(Thin, ClockwiseLoopKeepsTheSourceOfEachOffset) {
    auto m = part(Outline::Corner, Side::Both, false);
    auto& s = m.sketches.front();
    s.sketch = {};
    const auto left = s.sketch.addLine(10, 0, 10, 10);
    s.sketch.addLine(20, 0, 10, 0);
    s.sketch.addLine(20, 10, 20, 0);
    s.sketch.addLine(10, 10, 20, 10);
    const auto prefix = doc::namingKey(m.features.back().id) + "/Side(" + doc::namingKey(s.id) + ":" +
                        std::to_string(left);
    for (double thickness : {2.0, 4.0}) {
        m.features.back().extrude.thin.thickness = thickness;
        doc::rebuild(m);
        ASSERT_EQ(m.bodies.size(), 1u);
        const auto& body = m.bodies.front().named;
        const auto outside = body.find(prefix + ":Outer)");
        const auto inside = body.find(prefix + ":Inner)");
        ASSERT_EQ(outside.size(), 1u);
        ASSERT_EQ(inside.size(), 1u);
        EXPECT_NEAR(kernel::signatureOf(outside.front()).centroid.X(), 10 - thickness / 2, 1e-6);
        EXPECT_NEAR(kernel::signatureOf(inside.front()).centroid.X(), 10 + thickness / 2, 1e-6);
    }
}

TEST(Thin, SolidEndsLeaveAnEnclosedCavity) {
    auto m = part(Outline::Rectangle, Side::Both, false);
    auto& p = m.features.back().extrude;
    p.thin.capEnds = true;
    p.end = doc::EndCondition::MidPlane;
    check(m, 12 * 12 * 10 - 8 * 8 * 6, {9, -1, -5, 21, 11, 5});

    auto turned = part(Outline::Rectangle, Side::Both, true);
    auto& q = turned.features.back().revolve;
    q.angle = 90;
    q.thin.capEnds = true;
    // Each cap fills asin(2/r) radians of the bore at radius r.
    const auto integral = [](double r) { return 0.5 * r * r * std::asin(2 / r) + std::sqrt(r * r - 4); };
    const double volume = 80 * 15 * pi / 2 + 2 * 8 * (integral(19) - integral(11));
    check(turned, volume, {0, -1, -21, 21, 11, 0});

    // At the innermost radius the two caps need just under 21 degrees between them.
    q.angle = 20;
    doc::rebuild(turned);
    EXPECT_EQ(turned.features.back().state, doc::FeatureState::Error);
    q.angle = 21;
    q.reverse = true;
    q.midPlane = true;
    doc::rebuild(turned);
    ASSERT_EQ(turned.features.back().state, doc::FeatureState::Ok);
    ASSERT_EQ(turned.bodies.size(), 1u);
    EXPECT_NEAR(kernel::computeStats(turned.bodies.front().shape).volume,
                volume - 80 * 15 * (90 - 21) * pi / 180, 1e-3);
    q.angle = 360;
    check(turned, 80 * 15 * 2 * pi, {-21, -1, -21, 21, 11, 21});
}

// The same capped half turn about an axis through the sketch's origin and one 50 along it: the
// caps are trimmed by planes as far from the origin as the profile is.
TEST(Thin, SolidEndsOfATurnAboutAnAxisAwayFromTheOrigin) {
    std::array<double, 2> volumes{};
    for (size_t i = 0; i < 2; ++i) {
        const double x = 50.0 * static_cast<double>(i);
        doc::PartModel m;
        auto& s = m.sketches.emplace_back();
        const auto axis = s.sketch.addLine(x, 0, x, 10);
        s.sketch.curve(axis)->construction = true;
        sketch::addRectangle(s.sketch, {x + 10, 0}, {x + 20, 12});
        auto& entry = m.features.emplace_back();
        entry.type = doc::FeatureType::Sketch;
        entry.id = s.id;
        auto& f = m.features.emplace_back();
        f.type = doc::FeatureType::Revolve;
        f.revolve.sketch = s.id;
        f.revolve.angle = 180;
        f.revolve.thin = {true, 2, Side::Second, true};
        doc::rebuild(m);
        ASSERT_EQ(m.features.back().state, doc::FeatureState::Ok) << m.features.back().message.toStdString();
        ASSERT_EQ(m.bodies.size(), 1u);
        volumes[i] = kernel::computeStats(m.bodies.front().shape).volume;
    }
    EXPECT_NEAR(volumes[1], volumes[0], 1e-6 * volumes[0]);
}

TEST(Thin, RejectsOpenSolidsCollapsedOffsetsAndOverlappingCaps) {
    for (bool turn : {false, true}) {
        auto m = part(Outline::Arc, Side::Second, turn);
        auto& f = m.features.back();
        auto& p = turn ? f.revolve.thin : f.extrude.thin;
        for (auto bad : {doc::ThinParams{}, doc::ThinParams{true, 0}, doc::ThinParams{true, 5, Side::Second},
                         doc::ThinParams{true, 1, Side::Both, true}}) {
            p = bad;
            doc::rebuild(m);
            EXPECT_EQ(f.state, doc::FeatureState::Error);
            EXPECT_FALSE(f.message.isEmpty());
            EXPECT_TRUE(m.bodies.empty());
        }
    }
    auto m = part(Outline::Rectangle, Side::First, false);
    m.features.back().extrude.thin = {true, 5, Side::First, true};
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
}

TEST(Thin, CutThroughABlock) {
    auto m = part(Outline::Corner, Side::Both, false);
    doc::Feature base;
    base.type = doc::FeatureType::Primitive;
    base.primitive.width = 60;
    m.features.insert(m.features.begin(), base);
    m.features.back().extrude.cut = true;
    m.features.back().extrude.end = doc::EndCondition::ThroughAll;
    check(m, (60 * 30 - 40) * 20, {-30, -15, 0, 30, 15, 20});
}

TEST(Thin, NamedCornerSurvivesReopenResizeAndUndo) {
    auto m = part(Outline::Corner, Side::Both, false);
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto& body = m.bodies.front().named;
    auto& round = m.features.emplace_back();
    round.type = doc::FeatureType::Fillet;
    round.fillet.radius = 0.5;
    for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
        auto ref = kernel::edgeReferenceTo(body, TopoDS::Edge(it.Current()));
        if (ref.signature.middle.IsEqual(gp_Pnt(21, -1, 5), 1e-5)) {
            EXPECT_NE(ref.face1.find(":Outer"), std::string::npos);
            EXPECT_NE(ref.face2.find(":Outer"), std::string::npos);
            round.fillet.edges.push_back(ref);
            break;
        }
    }
    ASSERT_EQ(round.fillet.edges.size(), 1u);
    doc::rebuild(m);
    ASSERT_EQ(round.state, doc::FeatureState::Ok);
    QTemporaryDir dir;
    const auto file = dir.filePath(QStringLiteral("thin.blpart"));
    QString why;
    ASSERT_TRUE(doc::savePart(m, file, &why));
    auto loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok);
    doc::Document d(doc::DocumentType::Part, file, std::move(loaded.model));
    ASSERT_TRUE(d.transact(QStringLiteral("Thicken"), [&](doc::PartModel& next) {
        return doc::setModelValue(next, QStringLiteral("Extrude1.Thickness"), QStringLiteral("4mm"), &why);
    }));
    const auto& fillet = d.model().features.back();
    ASSERT_EQ(fillet.state, doc::FeatureState::Ok) << fillet.message.toStdString();
    const auto name = doc::namingKey(fillet.id) + "/Blend(" + fillet.fillet.edges[0].name() + ")";
    const auto blend = d.model().bodies.front().named.find(name);
    ASSERT_EQ(blend.size(), 1u);
    EXPECT_GT(kernel::signatureOf(blend.front()).centroid.X(), 21.5);
    d.undo();
    EXPECT_DOUBLE_EQ(d.model().features[1].extrude.thin.thickness, 2);
    d.redo();
    EXPECT_DOUBLE_EQ(d.model().features[1].extrude.thin.thickness, 4);
}
