#include "assembly/Interference.h"
#include "bench/RouteFixture.h"
#include "doc/PartFile.h"
#include "kernel/ShapeInfo.h"

#include <BRepPrimAPI_MakeBox.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <numbers>
#include <set>

namespace bl::doc {
namespace {

std::set<std::string> facesOf(const PartModel& m) {
    std::set<std::string> names;
    for (const auto& [face, name] : m.bodies.at(0).named.faces) {
        EXPECT_FALSE(face.IsNull());
        EXPECT_TRUE(names.insert(name).second) << name;
    }
    return names;
}

TEST(RouteFeature, PinsStraightLeadsAndSolid) {
    auto m = bench::leads(1);
    ASSERT_EQ(m.bodies.size(), 1u) << m.features.back().message.toStdString();
    auto& f = m.features.back();
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).volume, 300 * std::numbers::pi, 1e-6);
    m.features.front().connection.straight = 12;
    m.features[6].connection.straight = 14;
    m.features[1].connection.at.y = 7;
    m.features[5].connection.at.z = -6;
    rebuild(m);
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    const auto& path = *f.routed->paths.first();
    EXPECT_LT((path.at(12).point - route::Vector(12, 0, 0)).norm(), 1e-6);
    EXPECT_LT((path.at(path.length - 14).point - route::Vector(286, 0, 0)).norm(), 1e-6);
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).volume, path.length * std::numbers::pi, 1e-4);
    EXPECT_EQ(facesOf(m).size(), path.spans.size() + 2);
}

TEST(RouteFeature, AClipTakesAWireEitherWay) {
    auto m = bench::leads(1);
    m.features[3].connection.at.y = 9;
    rebuild(m);
    ASSERT_TRUE(m.features.back().routed);
    const double length = m.features.back().routed->paths.first()->length;
    for (int i : {2, 3}) m.features[i].connection.out.along = {-1, 0, 0};
    rebuild(m);
    ASSERT_TRUE(m.features.back().routed);
    EXPECT_NEAR(m.features.back().routed->paths.first()->length, length, 1e-9);
}

TEST(RouteFeature, GuideIdentityAndNamesSurviveEdits) {
    auto m = bench::leads(1);
    auto& f = m.features.back();
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    const auto names = facesOf(m);
    const auto nodes = f.route->nodes;
    const auto retained = [&](const RouteNode& n) {
        auto now = facesOf(m);
        bool found = false;
        for (const auto& name : names) {
            if (name.find(n.id.toString(QUuid::WithoutBraces).toStdString()) == std::string::npos) continue;
            if (name.find("/End/") == std::string::npos && name.find("/Exit/") == std::string::npos) continue;
            EXPECT_TRUE(now.contains(name)) << name;
            found = true;
        }
        EXPECT_TRUE(found);
        EXPECT_TRUE(f.routed->nodes.contains(n.id));
    };
    auto graph = std::make_shared<RouteGraph>(*f.route);
    auto& ids = graph->segments.front().nodes;
    m.features[3].connection.at.z = 9;
    rebuild(m);
    ASSERT_TRUE(f.routed);
    for (auto& n : nodes) retained(n);
    auto removed = ids[3];
    ids.erase(ids.begin() + 3);
    graph->nodes.erase(graph->nodes.begin() + 3);
    f.route = std::make_shared<RouteGraph>(*graph);
    rebuild(m);
    ASSERT_TRUE(f.routed);
    EXPECT_FALSE(f.routed->nodes.contains(removed));
    for (auto& n : graph->nodes) retained(n);
    // Swap two clips in travel order and place each at the other's station.
    graph->nodes.push_back(nodes[3]);
    ids.insert(ids.begin() + 3, removed);
    std::swap(ids[2], ids[3]);
    std::swap(m.features[2].connection.at.x, m.features[3].connection.at.x);
    f.route = graph;
    rebuild(m);
    ASSERT_TRUE(f.routed);
    for (auto& n : nodes) retained(n);
    const auto finalNames = facesOf(m);
    QTemporaryDir dir;
    auto file = dir.filePath(QStringLiteral("lead.blpart"));
    ASSERT_TRUE(savePart(m, file));
    auto read = loadPart(file);
    ASSERT_TRUE(read.ok) << read.error.toStdString();
    rebuild(read.model);
    EXPECT_EQ(facesOf(read.model), finalNames);
}

TEST(RouteFeature, RoundedCornerAndImpossibleRadius) {
    PartModel m;
    auto& f = m.features.emplace_back();
    f.type = FeatureType::Route;
    auto graph = std::make_shared<RouteGraph>();
    auto& wire = graph->wires.emplace_back();
    wire.diameter = 2;
    wire.colour = QColor(Qt::green);
    wire.stripe = QColor(Qt::yellow);
    auto& s = graph->segments.emplace_back();
    s.wires.push_back(wire.id);
    s.radius = 5;
    s.smooth = false;
    for (auto p : {gp_Pnt(), gp_Pnt(20, 0, 0), gp_Pnt(20, 20, 0)}) {
        auto& n = graph->nodes.emplace_back();
        n.at = p;
        s.nodes.push_back(n.id);
    }
    f.route = graph;
    rebuild(m);
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    const double length = 30 + 2.5 * std::numbers::pi;
    EXPECT_NEAR(f.routed->paths.first()->length, length, 1e-8);
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).volume, length * std::numbers::pi, 1e-5);
    EXPECT_EQ(m.bodies.front().color, wire.colour);
    EXPECT_EQ(m.bodies.front().faceColors.size(), 3u);
    const auto previous = m;
    auto edited = std::make_shared<RouteGraph>(*graph);
    edited->segments.front().radius = 100;
    f.route = edited;
    rebuild(m, &previous);
    EXPECT_EQ(f.state, FeatureState::Warning);
    EXPECT_FALSE(f.message.isEmpty());
    ASSERT_TRUE(f.routed);
    EXPECT_FALSE(f.routed->paths.first()->tight.empty());
    EXPECT_EQ(m.bodies.size(), 1u);
}

TEST(RouteFeature, AssemblyFindsTubeInsideBlock) {
    auto lead = bench::leads(1);
    auto block = std::make_shared<PartModel>();
    addImport(*block, BRepPrimAPI_MakeBox(gp_Pnt(12, -5, -5), 10, 10, 10).Shape(), QStringLiteral("Block"), {}, {});
    rebuild(*block);
    assembly::AssemblyModel assembly;
    assembly.components.emplace_back().part = std::make_shared<PartModel>(lead);
    assembly.components.emplace_back().part = block;
    const auto hits = assembly::findInterferences(assembly);
    ASSERT_EQ(hits.found.size(), 1u);
    EXPECT_NEAR(hits.found.front().volume, 10 * std::numbers::pi, 1e-5);
}

TEST(RouteFeature, FiftyRunsFollowOneMovedClip) {
    auto m = bench::leads();
    bench::shiftClip(m);
    EXPECT_TRUE(bench::leadsFollowed(m));
}

} // namespace
} // namespace bl::doc
