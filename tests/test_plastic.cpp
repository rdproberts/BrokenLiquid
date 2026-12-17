#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Plastic.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Measure.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <numbers>

using namespace bl;

namespace {

using Kind = doc::PlasticKind;
using Type = doc::FeatureType;
constexpr double pi = std::numbers::pi;

void build(doc::PartModel& m) {
    doc::rebuild(m);
    for (const auto& f : m.features) {
        EXPECT_EQ(f.state, doc::FeatureState::Ok) << f.name.toStdString() << " " << f.message.toStdString();
    }
    for (const auto& body : m.bodies) {
        const auto stats = kernel::computeStats(body.shape);
        EXPECT_TRUE(stats.valid);
        EXPECT_EQ(stats.solids, 1);
        for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
            EXPECT_FALSE(body.named.namesOf(it.Current()).empty());
        }
    }
}

doc::PartModel block() {
    doc::PartModel m;
    auto& f = m.features.emplace_back();
    f.type = Type::Primitive;
    f.name = QStringLiteral("Box1");
    f.body = QUuid::createUuid();
    build(m);
    return m;
}

doc::PlasticParams& add(doc::PartModel& m, Kind kind) {
    auto& f = m.features.emplace_back();
    f.type = Type::Plastic;
    const auto i = static_cast<size_t>(kind);
    f.name = QString::fromLatin1(doc::plasticNames[i]) + QString::number(++m.plasticCounts[i]);
    f.plastic.kind = kind;
    return f.plastic;
}

doc::PlasticParams& boss(doc::PartModel& m) {
    const auto& body = m.bodies.at(0).named;
    auto& p = add(m, Kind::Boss);
    const auto top = body.find(doc::namingKey(m.features[0].id) + "/EndCap").at(0);
    p.face = kernel::referenceTo(body, top);
    p.positions = {{0, 0}};
    p.height = 8;
    p.fillet = 0;
    return p;
}

TEST(Plastic, SplitBoxHasMatchingLipAndGroove) {
    for (bool outside : {true, false}) {
        auto m = block();
        auto& cut = m.features.emplace_back();
        cut.type = Type::SplitBody;
        cut.split.plane.standard = 2;
        cut.split.bodies = {m.bodies[0].id};
        build(m);
        ASSERT_EQ(m.bodies.size(), 2u);
        const auto& body = m.bodies[0].named;
        auto& p = add(m, Kind::Lip);
        p.target = m.bodies[1].id;
        p.mode = kernel::LipMode::Pair;
        p.width = 2;
        p.height = 3;
        p.clearance = 0.25;
        p.outside = outside;
        for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
            const auto face = TopoDS::Face(it.Current());
            const auto sig = kernel::signatureOf(face);
            if (std::abs(sig.centroid.X()) < 1e-5 && std::abs(sig.normal.X()) > 0.99) {
                p.face = kernel::referenceTo(body, face);
                for (TopExp_Explorer e(face, TopAbs_EDGE); e.More(); e.Next()) {
                    p.edges.push_back(kernel::edgeReferenceTo(body, TopoDS::Edge(e.Current())));
                }
            }
        }
        ASSERT_EQ(p.edges.size(), 4u);
        build(m);
        const auto area = [](double inset) { return (30 - 2 * inset) * (20 - 2 * inset); };
        const double d = outside ? 0 : 2;
        const double lip = (area(d) - area(d + 2)) * 3;
        const double groove = (area(std::max(0., d - 0.25)) - area(d + 2.25)) * 3.25;
        EXPECT_NEAR(kernel::computeStats(m.bodies.at(0).shape).volume, 12000 + lip, 1e-4);
        EXPECT_NEAR(kernel::computeStats(m.bodies.at(1).shape).volume, 12000 - groove, 1e-4);
    }
}

TEST(Plastic, OpenLipLeavesClearanceAtBothEnds) {
    auto m = block();
    const auto& shape = m.bodies.front().named;
    const auto face = shape.find(doc::namingKey(m.features[0].id) + "/EndCap").at(0);
    const auto edge = TopoDS::Edge(TopExp_Explorer(face, TopAbs_EDGE).Current());
    const double length = kernel::edgeSignatureOf(edge).length;
    kernel::PlasticSizes p;
    p.width = 2;
    p.height = 3;
    p.clearance = 0.2;
    const auto tool = kernel::lipTool(face, {edge}, p, true, "Groove");
    EXPECT_NEAR(kernel::computeStats(tool.shape).volume, (length + 0.4) * 2.4 * 3.2, 1e-5);
}

TEST(Plastic, HookClearanceIncludesTheRamp) {
    kernel::PlasticSizes p;
    p.width = 5;
    const auto hook = kernel::hookTool(gp_Ax3(), p, 0, "Hook");
    const auto cutter = kernel::hookTool(gp_Ax3(), p, .25, "Pocket");
    const auto blank = kernel::namedImport(BRepPrimAPI_MakeBox(gp_Pnt(-8, -8, 3), 16, 16, 12).Shape(), "Mate");
    const auto mate = kernel::cut(blank, cutter);
    ASSERT_FALSE(mate.isNull());
    const auto gap = kernel::measurePair(hook.shape, mate.shape);
    ASSERT_TRUE(gap.valid);
    EXPECT_NEAR(gap.distance, .25, 1e-6);
    for (const auto* role : {"Ramp", "Back", "Seat", "Tip", "Front", "Left", "Right"}) {
        const auto pair = kernel::measurePair(hook.find(std::string("Hook/") + role).at(0),
                                              mate.find(std::string("Pocket/") + role).at(0));
        ASSERT_TRUE(pair.valid);
        EXPECT_NEAR(pair.distance, .25, 1e-6);
    }
}

TEST(Plastic, BossDraftHolePinAndRibs) {
    for (bool pin : {false, true}) {
        for (double draft : {0., 4.}) {
            auto m = block();
            auto& p = boss(m);
            p.pin = pin;
            p.draft = draft;
            build(m);
            const double top = 4 - 8 * std::tan(draft * pi / 180);
            const double post = pi * 8 / 3 * (16 + top * 4 + top * top);
            const double expected = 24000 + post + (pin ? 3 * pi * 1.5 * 1.5 : -8 * pi * 1.7 * 1.7);
            EXPECT_NEAR(kernel::computeStats(m.bodies[0].shape).volume, expected, 1e-4);
            p.ribs = 4;
            p.fillet = 0.4;
            build(m);
            EXPECT_GT(kernel::computeStats(m.bodies[0].shape).volume, expected + 30);
        }
    }
}

TEST(Plastic, FilletKeepsTheBossRimThroughEditsAndUndo) {
    auto m = block();
    boss(m).fillet = 0.4;
    build(m);
    auto& fillet = m.features.emplace_back();
    fillet.type = Type::Fillet;
    fillet.name = QStringLiteral("Fillet1");
    fillet.fillet.radius = .25;
    const auto& body = m.bodies.at(0);
    for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const auto e = TopoDS::Edge(it.Current());
        BRepAdaptor_Curve c(e);
        if (c.GetType() == GeomAbs_Circle && c.Circle().Radius() > 3 &&
            std::abs(c.Circle().Location().Z() - 28) < 1e-6) {
            fillet.fillet.edges.push_back(kernel::edgeReferenceTo(body.named, e));
            break;
        }
    }
    ASSERT_EQ(fillet.fillet.edges.size(), 1u);
    build(m);
    QTemporaryDir dir;
    const auto path = dir.filePath(QStringLiteral("boss.blpart"));
    ASSERT_TRUE(doc::savePart(m, path));
    auto file = doc::loadPart(path);
    ASSERT_TRUE(file.ok);
    EXPECT_EQ(file.model.features[1].plastic, m.features[1].plastic);
    doc::Document d(doc::DocumentType::Part, path, file.model);
    QString error;
    ASSERT_TRUE(d.transact(QStringLiteral("Resize"), [&](auto& next) {
        return doc::setModelValue(next, QStringLiteral("MountingBoss1.Diameter"), QStringLiteral("11mm"), &error);
    }));
    EXPECT_TRUE(bench::allBuilt(d.model()));
    EXPECT_EQ(d.model().features[1].plastic.diameter, 11);
    d.undo();
    EXPECT_TRUE(bench::allBuilt(d.model()));
    EXPECT_EQ(d.model().features[1].plastic.diameter, 8);
}

TEST(Plastic, Housing) {
    auto m = bench::plasticHousing();
    build(m);
    EXPECT_TRUE(bench::allBuilt(m));
    EXPECT_EQ(m.bodies.size(), 1u);
    ASSERT_EQ(m.features.size(), 6u);
    ASSERT_TRUE(m.features.back().after);
    EXPECT_EQ(m.features.back().after->hooks.size(), 2u);
}

} // namespace
