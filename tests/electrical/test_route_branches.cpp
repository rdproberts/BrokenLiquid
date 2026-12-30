#include "bench/RouteFixture.h"
#include "doc/PartFile.h"
#include "doc/RouteBranches.h"
#include "kernel/ShapeInfo.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <random>
#include <set>

namespace bl::doc {
namespace {
PartModel build(const RouteGraph& g) {
    PartModel m;
    auto& f = m.features.emplace_back();
    f.type = FeatureType::Route;
    f.name = "Route1";
    f.route = std::make_shared<RouteGraph>(g);
    f.body = g.segments.front().id;
    rebuild(m);
    return m;
}

TEST(RouteBranches, ThreeDropsAndOneThroughWire) {
    auto g = bench::branches();
    auto m = build(g);
    auto& f = m.features.front();
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto before = f.routed;
    const double diameters[] = {2 + 2 * std::sqrt(2.), 2 + 4 / std::sqrt(3.), 4, 2, 2, 2, 2};
    const double lead = 15 * std::tan(std::atan2(80., 50.) / 2);
    const double turn = std::atan2(80., 50. - lead);
    const double drop = lead + std::hypot(50. - lead, 80.) + 10 * (turn - 2 * std::tan(turn / 2));
    for (size_t i = 0; i < 7; ++i) {
        const auto& s = g.segments[i];
        EXPECT_EQ(s.wires.size(), i < 4 ? 4 - i : 1);
        EXPECT_NEAR(before->diameters.value(s.id), diameters[i], 1e-6);
    }
    for (size_t i = 0; i < 4; ++i) {
        const auto w = before->ways.value(g.wires[i].id);
        EXPECT_NEAR(w.length, 100. * (i + 1) + (i < 3 ? drop : 0.), 1e-6);
        EXPECT_NEAR(w.offsetError, 0, 1e-6);
        ASSERT_EQ(w.segments.size(), i < 3 ? i + 2 : 4);
        for (size_t j = 0; j <= i; ++j)
            EXPECT_EQ(w.segments[j], g.segments[j].id);
        if (i < 3)
            EXPECT_EQ(w.segments.back(), g.segments[i + 4].id);
    }
    std::set<std::string> names;
    for (const auto& [face, name] : m.bodies.front().named.faces)
        names.insert(name);
    g.wires[1].diameter = 3;
    f.route = std::make_shared<RouteGraph>(g);
    rebuild(m);
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    EXPECT_EQ(m.bodies.front().id, g.segments[0].id);
    for (const auto& [face, name] : m.bodies.front().named.faces) {
        if (name.find("/End/") != std::string::npos)
            EXPECT_TRUE(names.contains(name)) << name;
    }
    for (size_t i = 0; i < 7; ++i) {
        const auto d = f.routed->diameters.value(g.segments[i].id);
        if (i == 0 || i == 1 || i == 5)
            EXPECT_GT(d, diameters[i]);
        else
            EXPECT_NEAR(d, diameters[i], 1e-6);
    }
}

TEST(RouteBranches, InsertSaveRemoveSplice) {
    auto g = bench::branches();
    auto m = build(g);
    auto& f = m.features.front();
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    const double volume = kernel::shapeVolume(m.bodies.front().shape);
    const auto id = divideRoute(g, *f.routed, g.segments.front().id, .5, "Crimp", 10);
    f.route = std::make_shared<RouteGraph>(g);
    rebuild(m);
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    EXPECT_EQ(f.routed->ways.size(), 8);
    ASSERT_EQ(m.bodies.size(), 1u);
    EXPECT_NEAR(kernel::shapeVolume(m.bodies.front().shape), volume, volume * 1e-6); // nothing is lost beyond the sleeve
    EXPECT_NEAR(f.routed->ways.value(g.wires[3].id).length, 45, 1e-6);
    EXPECT_NEAR(f.routed->ways.value(g.wires[7].id).length, 345, 1e-6);
    QTemporaryDir dir;
    const auto file = dir.filePath("branches.blpart");
    ASSERT_TRUE(savePart(m, file));
    auto read = loadPart(file);
    ASSERT_TRUE(read.ok) << read.error.toStdString();
    rebuild(read.model);
    auto& restored = read.model.features.front();
    ASSERT_TRUE(restored.routed) << restored.message.toStdString();
    EXPECT_EQ(restored.routed->nodes.value(id).spliceKind, "Crimp");
    auto graph = *restored.route;
    removeSplice(graph, id);
    restored.route = std::make_shared<RouteGraph>(graph);
    rebuild(read.model);
    ASSERT_TRUE(restored.routed) << restored.message.toStdString();
    EXPECT_EQ(graph.segments.size(), 7u);
    EXPECT_EQ(graph.wires.size(), 4u);
    EXPECT_NEAR(restored.routed->ways.value(g.wires[3].id).length, 400, 1e-6);
}

TEST(RouteBranches, LoopHasOnePathPerWire) {
    auto g = bench::branches();
    RouteNode guide;
    guide.at = {150, 25, 0};
    separateRun(g, g.segments[1].id, g.wires[2].id, guide);
    auto copy = g.wires.back();
    copy.id = QUuid::createUuid();
    addRouteWire(g, copy, g.nodes[0].id, g.nodes[4].id);
    auto m = build(g);
    const auto& f = m.features.front();
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    EXPECT_EQ(f.routed->ways.value(copy.id).segments[1], g.segments[1].id);
    EXPECT_EQ(f.routed->ways.value(g.wires[2].id).segments[1], g.segments.back().id);
    joinRuns(g, g.segments[1].id, g.segments.back().id);
    EXPECT_EQ(g.segments.size(), 7u);
    EXPECT_TRUE(build(g).features.front().routed);
    g.segments.back().wires.push_back(copy.id);
    EXPECT_FALSE(build(g).features.front().routed);
}

TEST(RouteBranches, FixedOffsetAllowanceFollowsTheBend) {
    auto g = bench::branches();
    RouteWire extra = g.wires.front();
    extra.id = QUuid::createUuid();
    addRouteWire(g, extra, g.nodes[0].id, g.nodes[5].id);
    auto m = build(g);
    const auto& f = m.features.front();
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    const double lead = 15 * std::tan(std::atan2(80., 50.) / 2);
    const double turn = std::atan2(80., 50. - lead);
    // The two centres are 1 mm either side of the centreline in a 4 mm bundle.
    EXPECT_NEAR(f.routed->ways.value(extra.id).offsetError, turn, 1e-6);
    EXPECT_NEAR(f.routed->ways.value(g.wires[3].id).offsetError, 0., 1e-6);
}

TEST(RouteBranches, TwoHundredTrees) {
    std::mt19937 gen(142);
    std::uniform_real_distribution<double> distance(55., 95.), angle(-3., 3.);
    for (int trial = 0; trial < 200; ++trial) {
        SCOPED_TRACE(trial);
        RouteGraph g;
        const int drops = 1 + int(gen() % 4);
        for (int i = 0; i <= drops; ++i) {
            auto& w = g.wires.emplace_back();
            w.diameter = 1. + (gen() % 3) * .5;
            w.fixedBend = 8;
        }
        auto last = g.nodes.emplace_back().id;
        double x = 0;
        for (int i = 0; i <= drops; ++i) {
            x += distance(gen) + 50.;
            auto& n = g.nodes.emplace_back();
            n.at = {x, 0, 0};
            auto& trunk = g.segments.emplace_back();
            trunk.smooth = false;
            trunk.nodes = {last, n.id};
            last = n.id;
            for (int j = i; j <= drops; ++j)
                trunk.wires.push_back(g.wires[j].id);
            if (i == drops)
                break;
            n.kind = RouteNode::Kind::Junction;
            const auto a = angle(gen), d = distance(gen);
            auto& end = g.nodes.emplace_back();
            end.at = {x + distance(gen), d * std::cos(a), d * std::sin(a)};
            auto& side = g.segments.emplace_back();
            side.smooth = false;
            side.nodes = {last, end.id};
            side.wires.push_back(g.wires[i].id);
        }
        auto m = build(g);
        const auto& f = m.features.front();
        ASSERT_TRUE(f.routed) << f.message.toStdString();
        ASSERT_EQ(m.bodies.size(), 1u);
        ASSERT_TRUE(kernel::isValid(m.bodies.front().shape));
        if (trial % 4)
            continue;
        const double volume = kernel::shapeVolume(m.bodies.front().shape);
        const auto built = f.routed;
        divideRoute(g, *built, g.segments.front().id, .5, "Crimp", 8);
        m = build(g);
        ASSERT_TRUE(m.features.front().routed) << m.features.front().message.toStdString();
        ASSERT_EQ(m.bodies.size(), 1u);
        ASSERT_NEAR(kernel::shapeVolume(m.bodies.front().shape), volume, volume * .001);
    }
}

TEST(RouteBranches, ClipDragAndRelease) {
    auto a = bench::branchedHarness();
    const auto& f = a.components.back().part->features.front();
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    EXPECT_TRUE(bench::dragHarness(a));
    EXPECT_TRUE(bench::rebuildHarness(a));
}
} // namespace
} // namespace bl::doc
