#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"

#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <array>
#include <cmath>
#include <numbers>

using namespace bl;
using doc::FeatureType;
using kernel::RibSide;

namespace {

doc::Feature& box(doc::PartModel& m, double x = 0, double width = 40, double height = 5) {
    auto& f = m.features.emplace_back();
    f.type = FeatureType::Primitive;
    f.primitive.x = x;
    f.primitive.width = width;
    f.primitive.height = height;
    return f;
}

doc::PartModel wallPart(bool web = false, bool normal = false) {
    doc::PartModel m;
    box(m);
    if (web) {
        box(m, -12, 4, 15);
        box(m, 12, 4, 15);
    }
    auto& sk = m.sketches.emplace_back();
    sk.plane = doc::standardPlane(normal ? 0 : 1);
    if (normal) {
        sk.plane.SetLocation(gp_Pnt(0, 0, 15));
    }
    const double y = normal ? 0 : -15;
    sk.sketch.addLine(-10, y, 10, y);
    auto& entry = m.features.emplace_back();
    entry.type = FeatureType::Sketch;
    entry.id = sk.id;
    auto& f = m.features.emplace_back();
    f.type = FeatureType::Rib;
    f.name = web ? QStringLiteral("Web1") : QStringLiteral("Rib1");
    f.rib.sketch = sk.id;
    f.rib.web = web;
    f.rib.normal = normal;
    f.rib.reverse = true;
    return m;
}

void check(doc::PartModel& m, double volume, std::array<double, 6> bounds) {
    doc::rebuild(m);
    ASSERT_EQ(m.features.back().state, doc::FeatureState::Ok) << m.features.back().message.toStdString();
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto stats = kernel::computeStats(m.bodies.front().shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_EQ(stats.solids, 1);
    EXPECT_NEAR(stats.volume, volume, 1e-5 * volume);
    for (int i = 0; i < 6; ++i) {
        EXPECT_NEAR(stats.bbox[i], bounds[i], 1e-4) << i;
    }
    const auto& body = m.bodies.front().named;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        EXPECT_FALSE(body.namesOf(it.Current()).empty());
    }
}

doc::PartModel capPart(double height, bool round) {
    doc::PartModel m;
    const auto id = box(m, 0, 40, 10).id;
    if (round) {
        m.features.front().primitive.kind = doc::PrimitiveKind::Cylinder;
    }
    doc::rebuild(m);
    const auto& body = m.bodies.front().named;
    const auto top = body.find(doc::namingKey(id) + "/EndCap").front();
    auto& f = m.features.emplace_back();
    f.type = FeatureType::Dome;
    f.name = QStringLiteral("Dome1");
    f.dome.height = height;
    f.dome.faces.push_back(kernel::referenceTo(body, top));
    return m;
}

} // namespace

TEST(Rib, ThicknessSidesAndDraft) {
    for (bool normal : {false, true}) {
        for (auto side : {RibSide::Both, RibSide::First, RibSide::Second}) {
            auto m = wallPart(false, normal);
            auto& f = m.features.back();
            f.rib.side = side;
            check(m, 6000 + 20 * 10 * 2, {-20, -15, 0, 20, 15, 15});
            ASSERT_EQ(f.state, doc::FeatureState::Ok);
            const auto& body = m.bodies.front().named;
            const auto curve = m.sketches.front().sketch.curves().front().id;
            const auto crest = body.find(doc::namingKey(f.id) + (normal ? "/Crest" : "") +
                                         "/Curve(" + std::to_string(curve) + ")");
            ASSERT_EQ(crest.size(), 1u);
            const auto stats = kernel::computeStats(crest.front());
            const double low = side == RibSide::First ? -2 : side == RibSide::Second ? 0 : -1;
            EXPECT_NEAR(stats.bbox[1], low, 1e-5);
            EXPECT_NEAR(stats.bbox[4], low + 2, 1e-5);
            // Flare by 1 mm on either side over the 10 mm drop. Mean thickness is 3 mm.
            f.rib.draft = std::atan(0.1) * 180 / std::numbers::pi;
            check(m, 6000 + 20 * 10 * 3, {-20, -15, 0, 20, 15, 15});
        }
    }
}

TEST(Rib, ArcsAndJoinedLines) {
    for (bool normal : {false, true}) {
        auto m = wallPart(false, normal);
        auto& s = m.sketches.front().sketch;
        s = {};
        const double y = normal ? 0 : -15;
        s.addArc(0, y, -10, y, 10, y);
        // Half an annulus swept down, or a half disc over the rectangular wall.
        const double extra = normal ? 200 * std::numbers::pi : 400 + 100 * std::numbers::pi;
        check(m, 6000 + extra, {-20, -15, 0, 20, 15, normal ? 15.0 : 25.0});
        s = {};
        s.addLine(-10, y, 0, y - 3);
        s.addLine(0, y - 3, 10, y);
        const double volume = normal ? 40 * std::hypot(10, 3) : 20 * 11.5 * 2;
        check(m, 6000 + volume, {-20, -15, 0, 20, 15, normal ? 15.0 : 18.0});
    }
}

TEST(Rib, WebBridgesTwoWalls) {
    auto m = wallPart(true);
    check(m, 6000 + 2 * 4 * 30 * 10 + 20 * 10 * 2, {-20, -15, 0, 20, 15, 15});
    m.features.front().suppressed = true;
    check(m, 2 * 4 * 30 * 15 + 20 * 15 * 2, {-14, -15, 0, 14, 15, 15});
    m.features[1].suppressed = true;
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
}

TEST(Rib, RejectsMissAndClosedChain) {
    auto m = wallPart();
    m.features.back().rib.reverse = false;
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
    m.features.back().rib.reverse = true;
    m.sketches.front().sketch.addLine(10, -15, 0, -18);
    m.sketches.front().sketch.addLine(0, -18, -10, -15);
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
    EXPECT_FALSE(m.features.back().message.isEmpty());
}

TEST(Rib, FilletFollowsThicknessAfterReopenAndUndo) {
    auto m = wallPart();
    doc::rebuild(m);
    ASSERT_EQ(m.features.back().state, doc::FeatureState::Ok);
    const auto& body = m.bodies.front().named;
    auto& round = m.features.emplace_back();
    round.type = FeatureType::Fillet;
    round.fillet.radius = 0.5;
    for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const auto ref = kernel::edgeReferenceTo(body, TopoDS::Edge(it.Current()));
        const auto& mid = ref.signature.middle;
        if (mid.Z() > 14.99 && mid.Y() > 0.99 && std::abs(mid.X()) < 0.01) {
            round.fillet.edges.push_back(ref);
            break;
        }
    }
    ASSERT_EQ(round.fillet.edges.size(), 1u);
    doc::rebuild(m);
    ASSERT_EQ(round.state, doc::FeatureState::Ok) << round.message.toStdString();
    QTemporaryDir dir;
    const auto file = dir.filePath(QStringLiteral("rib.blpart"));
    QString why;
    ASSERT_TRUE(doc::savePart(m, file, &why));
    auto loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok);
    doc::Document d(doc::DocumentType::Part, file, std::move(loaded.model));
    ASSERT_TRUE(d.transact(QStringLiteral("Thicken"), [&](doc::PartModel& model) {
        return doc::setModelValue(model, QStringLiteral("Rib1.Thickness"), QStringLiteral("4mm"), &why);
    }));
    EXPECT_EQ(d.model().features.back().state, doc::FeatureState::Ok);
    EXPECT_NEAR(kernel::computeStats(d.model().bodies.front().shape).volume,
                6800 - 20 * 0.25 * (1 - std::numbers::pi / 4), 1e-4);
    d.undo();
    EXPECT_DOUBLE_EQ(d.model().features[2].rib.thickness, 2);
    d.redo();
    EXPECT_DOUBLE_EQ(d.model().features[2].rib.thickness, 4);
}

TEST(Dome, EllipticalCapsAndDents) {
    for (double h : {-3.0, 3.0}) {
        for (bool round : {false, true}) {
            auto m = capPart(h, round);
            const double x = round ? 10 : 20, y = round ? 10 : 15;
            const double area = round ? 100 * std::numbers::pi : 1200;
            // Horizontal sections have area A(1 - z²/h²).
            check(m, area * (10 + 2 * h / 3), {-x, -y, 0, x, y, 10 + std::max(0.0, h)});
        }
    }
}

TEST(Dome, OpposingDentsMustLeaveMaterialBetweenThem) {
    auto m = capPart(-6, true);
    const auto& body = m.bodies.front().named;
    const auto bottom = body.find(doc::namingKey(m.features.front().id) + "/StartCap");
    ASSERT_EQ(bottom.size(), 1u);
    m.features.back().dome.faces.push_back(kernel::referenceTo(body, bottom.front()));
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).volume, 1000 * std::numbers::pi, 1e-5);
}

TEST(Dome, ContinuousAndImpossibleHeight) {
    auto m = capPart(4, true);
    m.features.back().dome.continuous = true;
    doc::rebuild(m);
    ASSERT_EQ(m.features.back().state, doc::FeatureState::Ok) << m.features.back().message.toStdString();
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).bbox[5], 14, 1e-4);
    for (double height : {0.0, -12.0}) {
        m.features.back().dome.height = height;
        doc::rebuild(m);
        EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
    }
}
