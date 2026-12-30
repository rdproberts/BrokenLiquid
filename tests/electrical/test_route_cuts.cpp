#include "assembly/Bom.h"
#include "bench/RouteFixture.h"
#include "doc/PartFile.h"
#include "doc/RouteBranches.h"
#include "electrical/RouteDraft.h"
#include "electrical/Project.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <numbers>

namespace bl::doc {
namespace {
TEST(RouteCuts, AddBothEndsThenSlackThenRound) {
    route::Cut c;
    EXPECT_EQ(c.length(300), 306);
    c.apply({.start = 3, .end = 7, .slack = 10, .step = 5});
    EXPECT_EQ(c.length(100), 125);
    EXPECT_EQ(c.length(90), 110);
    EXPECT_EQ(c.length(90.000001), 115);
    EXPECT_EQ(c.length(89.999999), 110);
    c.apply({.slack = 0, .step = 2.54});
    EXPECT_DOUBLE_EQ(c.length(15.4), 25.4);
    c.apply({.start = 0, .end = 0, .step = .1});
    EXPECT_NEAR(c.length(.1 + .2), .3, 1e-12);
    EXPECT_NEAR(c.length(.31), .4, 1e-12);
    EXPECT_THROW(route::Cut{}.apply({.step = 0}), std::invalid_argument);
    EXPECT_THROW(route::Cut{}.apply({.end = -1}), std::invalid_argument);
    EXPECT_THROW(route::Cut{}.apply({.slack = -1}), std::invalid_argument);
}

TEST(RouteCuts, ArcAndHelix) {
    constexpr double pi = std::numbers::pi;
    route::Cut c;
    c.apply({.start = 3, .end = 4, .slack = 5, .step = .001});
    const std::vector<route::Guide> arc{{{20, 0, 0}, route::Vector::UnitY()},
                                        {{0, 20, 0}, route::Vector::UnitX()}};
    auto path = route::fit(arc, route::Style::Smooth, 25);
    EXPECT_NEAR(c.length(path.length), (pi * 10 + 7) * 1.05, .04);
    std::vector<route::Guide> helix;
    for (int i = 0; i <= 96; ++i) {
        const double t = 2 * pi * i / 96;
        const route::Vector v(-25 * std::sin(t), 25 * std::cos(t), 5);
        helix.push_back({{25 * std::cos(t), 25 * std::sin(t), 5 * t}, i == 96 ? -v : v});
    }
    path = route::fit(helix, route::Style::Smooth, 10);
    const double expected = (2 * pi * std::hypot(25., 5.) + 7) * 1.05;
    EXPECT_NEAR(c.length(path.length), expected, expected * .001);
}

TEST(RouteCuts, ProjectHarnessWireAndPinSurviveSave) {
    electrical::Project project;
    project.cuts = {.end = 8, .slack = 4, .step = 5};
    EXPECT_EQ(electrical::projectFrom(electrical::toJson(project)).cuts, project.cuts);
    auto m = bench::leads(1);
    auto& f = m.features.back();
    auto before = m;
    m.features.front().connection.allowance = 7;
    rebuild(m, &before);
    ASSERT_TRUE(f.routed);
    EXPECT_EQ(f.routed->cuts.first().settings.start, 7);
    before = m;
    auto d = std::make_shared<RouteDefaults>();
    d->project = project.id;
    d->snapshot = project.cuts;
    d->harness.slack = 10;
    m.routeDefaults = d;
    rebuild(m, &before);
    EXPECT_EQ(f.routed->cuts.first().cutLength, 350);
    auto g = std::make_shared<RouteGraph>(*f.route);
    g->wires.front().cut.end = 3;
    f.route = g;
    rebuild(m);
    ASSERT_EQ(f.routed->cuts.first().cutLength, 345);
    QTemporaryDir dir;
    const auto file = dir.filePath("loom.blpart");
    ASSERT_TRUE(savePart(m, file));
    auto read = loadPart(file);
    ASSERT_TRUE(read.ok) << read.error.toStdString();
    rebuild(read.model);
    ASSERT_TRUE(read.model.routeDefaults);
    EXPECT_EQ(*read.model.routeDefaults, *d);
    ASSERT_TRUE(read.model.features.back().routed);
    EXPECT_EQ(read.model.features.back().routed->cuts.first().cutLength, 345);
}

TEST(RouteCuts, MovingLimitAndClip) {
    auto m = bench::leads(1);
    auto& f = m.features.back();
    auto g = std::make_shared<RouteGraph>(*f.route);
    g->wires.front().fixedBend = 5;
    g->wires.front().movingBend = 100;
    f.route = g;
    m.features[3].connection.at.y = 30;
    rebuild(m);
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    EXPECT_TRUE(f.routed->bends.empty());
    auto moving = std::make_shared<RouteDefaults>();
    moving->harness.moving = true;
    m.routeDefaults = moving;
    rebuild(m);
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    ASSERT_FALSE(f.routed->bends.empty());
    EXPECT_EQ(f.state, FeatureState::Warning);
    EXPECT_LT(f.routed->cuts.first().tightest, 100);
    const auto before = m;
    m.features[3].connection.at.y = 0;
    rebuild(m, &before);
    ASSERT_TRUE(f.routed);
    EXPECT_EQ(f.state, FeatureState::Ok);
    EXPECT_TRUE(f.routed->bends.empty());
}

PartModel harness(const RouteGraph& g, std::shared_ptr<const RouteDefaults> defaults = {}) {
    PartModel m;
    m.routeDefaults = std::move(defaults);
    auto& f = m.features.emplace_back();
    f.type = FeatureType::Route;
    f.route = std::make_shared<RouteGraph>(g);
    f.body = g.segments.front().id;
    rebuild(m);
    return m;
}

TEST(RouteCuts, EveryWireAlongItsOwnBranch) {
    auto g = bench::branches();
    auto plain = std::make_shared<RouteDefaults>();
    plain->harness = {.slack = 0, .step = .001};
    auto m = harness(g, plain);
    const auto* f = &m.features.front();
    ASSERT_TRUE(f->routed) << f->message.toStdString();
    for (const auto& w : g.wires) {
        const auto cut = f->routed->cuts.value(w.id);
        EXPECT_EQ(cut.length, f->routed->ways.value(w.id).length);
        EXPECT_NEAR(cut.cutLength, cut.length, .0011);
    }
    // Both pieces reach the middle of the splice: together they are as long as the wire was.
    const double whole = f->routed->cuts.value(g.wires[3].id).cutLength;
    divideRoute(g, *f->routed, g.segments.front().id, .5, "Crimp", 10);
    m = harness(g, plain);
    f = &m.features.front();
    ASSERT_TRUE(f->routed) << f->message.toStdString();
    ASSERT_EQ(f->routed->cuts.size(), 8);
    const auto first = f->routed->cuts.value(g.wires[3].id), second = f->routed->cuts.value(g.wires[7].id);
    EXPECT_EQ(first.settings.end, 5);
    EXPECT_NEAR(first.cutLength + second.cutLength, whole, .0021);
}

TEST(RouteCuts, TightBranchIsBuiltAndPointedOut) {
    auto g = bench::branches();
    g.wires.front().fixedBend = 60; // only this one leaves at the first junction
    const auto m = harness(g);
    const auto& f = m.features.front();
    ASSERT_TRUE(f.routed) << f.message.toStdString();
    EXPECT_EQ(m.bodies.size(), 1u);
    EXPECT_EQ(f.state, FeatureState::Warning);
    ASSERT_FALSE(f.routed->bends.empty());
    EXPECT_EQ(f.routed->bends.front().segment, g.segments[4].id);
    EXPECT_TRUE(f.routed->cuts.value(g.wires[0].id).tight);
    EXPECT_FALSE(f.routed->cuts.value(g.wires[1].id).tight);
}

TEST(RouteCuts, ColourCodesInThePartsList) {
    electrical::RouteDraft d;
    d.choose("UL 1007 24 AWG", 2);
    d.colour("GNYE");
    d.points.resize(2);
    d.points.back().node.at.SetX(100);
    PartModel m;
    d.apply(m);
    rebuild(m);
    QTemporaryDir dir;
    ASSERT_TRUE(savePart(m, dir.filePath("lead.blpart")));
    auto read = loadPart(dir.filePath("lead.blpart"));
    ASSERT_TRUE(read.ok) << read.error.toStdString();
    rebuild(read.model);
    assembly::AssemblyModel a;
    a.components.emplace_back().part = std::make_shared<PartModel>(read.model);
    const auto rows = assembly::billOfMaterials(a);
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows.front().partNumber, "UL 1007 24 AWG GNYE");
    EXPECT_EQ(rows.front().cuts.size(), 2u);
}

TEST(RouteCuts, PartsListByTypeAndColour) {
    const auto rows = assembly::billOfMaterials(bench::cutHarness());
    ASSERT_EQ(rows.size(), 1u);
    EXPECT_EQ(rows.front().cuts.size(), 50u);
    EXPECT_EQ(rows.front().length(), 15300);
    auto m = bench::leads(3);
    for (auto& f : m.features) {
        if (!f.route)
            continue;
        auto g = std::make_shared<RouteGraph>(*f.route);
        g->wires.front().colour = &f == &m.features.back() ? Qt::blue : Qt::red;
        f.route = g;
    }
    rebuild(m);
    assembly::AssemblyModel a;
    a.components.emplace_back().part = std::make_shared<PartModel>(m);
    auto colours = assembly::billOfMaterials(a);
    ASSERT_EQ(colours.size(), 2u);
    EXPECT_EQ(colours[0].cuts, (std::vector<double>{306, 306}));
    EXPECT_EQ(colours[1].cuts, (std::vector<double>{306}));
}
} // namespace
} // namespace bl::doc
