#include "bench/RuleFixture.h"
#include "bench/LayoutFixture.h"
#include "board/BoardDocument.h"
#include "board/DesignFile.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace bl::board {
namespace {

TEST(BoardRules, AQueryForEveryPair) {
    EXPECT_EQ(bench::RuleFixture{}.pairs(), 30'000'000'000LL);
}

TEST(BoardRules, ResolutionIsPerFieldAndSymmetric) {
    auto rules = startingRules();
    const Layer top{}, bottom{LayerKind::Copper, true};
    const Scope query{"fast", "supply", top};
    const Scope reverse{"supply", "fast", top};
    const auto expect = [&](Scope from, planar::Length value) {
        for (const auto& scope : {query, reverse}) {
            auto answer = rules.find(Rule::Clearance, scope);
            ASSERT_TRUE(answer);
            EXPECT_EQ(answer->from, from);
            EXPECT_EQ(answer->value, value);
        }
    };
    expect({}, 200'000);
    rules.set({{}, {}, top}, {{Rule::Clearance, 210'000}});
    expect({{}, {}, top}, 210'000);
    rules.set({"supply"}, {{Rule::Clearance, 330'000}, {Rule::TrackMax, 700'000}});
    expect({"supply"}, 330'000);
    rules.set({"fast"}, {{Rule::Clearance, 320'000}, {Rule::TrackMax, 500'000}});
    expect({"supply"}, 330'000);
    EXPECT_EQ(rules.find(Rule::TrackMax, query)->value, 500'000);
    rules.set({"fast", {}, top}, {{Rule::Clearance, 310'000}});
    expect({"supply"}, 330'000); // each net keeps to its own rule on every layer
    rules.set({"supply", {}, top}, {{Rule::Clearance, 340'000}});
    expect({"supply", {}, top}, 340'000);
    rules.set({"fast", "supply"}, {{Rule::Clearance, 220'000}});
    expect({"fast", "supply"}, 220'000);
    rules.set(reverse, {{Rule::Clearance, 230'000}});
    expect(query, 230'000);
    EXPECT_EQ(rules.find(Rule::Clearance, {"supply", "fast", bottom})->value, 220'000);
    EXPECT_EQ(rules.find(Rule::TrackMax, reverse)->value, 500'000);
    rules.set(query, {}, {Rule::Clearance});
    expect({"fast", "supply"}, 220'000);
    rules.set({"fast", "fast"}, {{Rule::Clearance, 450'000}});
    EXPECT_EQ(rules.find(Rule::Clearance, {"fast", "fast", top})->value, 450'000);
    EXPECT_EQ(rules.find(Rule::Clearance, {"fast", {}, top})->value, 310'000);
    EXPECT_EQ(rules.find(Rule::Edge, query)->value, 300'000);
}

TEST(BoardRules, AClassWithoutARuleKeepsToTheBoard) {
    auto rules = startingRules();
    rules.set({"fast"}, {{Rule::Clearance, 120'000}}); // closer than the board's 0.2 mm
    EXPECT_EQ(rules.find(Rule::Clearance, {"fast"})->value, 120'000);
    EXPECT_EQ(rules.find(Rule::Clearance, {"fast", "fast"})->value, 120'000);
    const auto other = rules.find(Rule::Clearance, {"fast", "supply"});
    EXPECT_EQ(other->value, 200'000);
    EXPECT_EQ(other->from, Scope{});
    rules.set({"fast", "supply"}, {{Rule::Clearance, 120'000}}); // unless the pair says so
    EXPECT_EQ(rules.find(Rule::Clearance, {"supply", "fast"})->value, 120'000);

    Circuit circuit;
    circuit.nets = {Net{QUuid::createUuid(), "CLK"}, Net{QUuid::createUuid(), "A"}};
    circuit.classes.assigned[circuit.nets[0].id] = "fast";
    rules.set({"signal"}, {{Rule::Clearance, 260'000}});
    const RuleLookup lookup(rules, circuit);
    EXPECT_EQ(lookup.find(Rule::Clearance, {}, circuit.nets[0].id)->value, 120'000);
    EXPECT_EQ(lookup.find(Rule::Clearance, {}, circuit.nets[0].id, circuit.nets[1].id)->value, 260'000);
    EXPECT_EQ(lookup.find(Rule::Clearance, {}, circuit.nets[0].id, {})->value, 260'000); // copper of no net
}

TEST(BoardRules, ATrackHasOneClass) {
    // Wide supply tracks and narrow fast ones on one board: no track is both.
    auto rules = startingRules();
    rules.set({"supply"}, {{Rule::TrackWidth, 1'000'000}, {Rule::TrackMin, 800'000}});
    EXPECT_NO_THROW(rules.set({"fast"}, {{Rule::TrackMax, 600'000}}));
    EXPECT_THROW(rules.set({"fast", "supply"}, {{Rule::TrackMax, 600'000}}), std::runtime_error);
    EXPECT_THROW(rules.set({}, {}, {Rule::Clearance}), std::runtime_error);
}

TEST(BoardRules, AnOfferWithCoarseLimitsGivesSizesThatKeepToThem) {
    const auto rules = rulesFrom(nlohmann::json::parse(R"({"schema": 1, "source": "test", "date": "2026-12-29",
        "rules": [{"values": {"clearance": 0.3, "track_min": 0.35, "via_hole_min": 0.5, "via_ring": 0.2}}]})"));
    EXPECT_EQ(rules.find(Rule::TrackWidth)->value, 350'000);
    EXPECT_EQ(rules.find(Rule::ViaHole)->value, 500'000);
    EXPECT_EQ(rules.find(Rule::ViaDiameter)->value, 900'000);
}

TEST(BoardRules, AClassFollowsAnIdOrTheFirstPattern) {
    NetClasses classes;
    classes.list[1].patterns << "V??" << "power/*";
    classes.list.append(ClassPattern{"clock", {"*CLK?", "V*"}});
    Net net{QUuid::createUuid(), "VCC"};
    EXPECT_EQ(classes.of(net), "supply");
    net.name = "Board/CLK0";
    EXPECT_EQ(classes.of(net), "clock");
    classes.assigned[net.id] = "fast";
    net.name = "power/abc";
    EXPECT_EQ(classes.of(net), "fast");
    const auto newId = QUuid::createUuid();
    classes.follow({{net.id, newId}});
    EXPECT_EQ(classes.of(net), "supply");
    net.id = newId;
    EXPECT_EQ(classes.of(net), "fast");
    classes.follow({{net.id, {}}});
    EXPECT_TRUE(classes.assigned.empty());
}

TEST(BoardRules, DesignFilesAndUndo) {
    QTemporaryDir dir;
    BoardDocument doc("Test", bench::boardOf(28));
    ASSERT_FALSE(doc.circuit().nets.empty());
    const auto id = doc.circuit().nets.front().id;
    ASSERT_TRUE(doc.transact("Class", [&](Design& d) {
        d.circuit.classes.list.append(ClassPattern{"bus", {"D?"}});
        d.circuit.classes.assigned[id] = "bus";
        d.rules.set({"bus"}, {{Rule::TrackWidth, 310'001}});
        return true;
    }));
    const auto width = [&] {
        return RuleLookup(doc.design().rules, doc.circuit()).find(Rule::TrackWidth, {}, id)->value;
    };
    EXPECT_EQ(width(), 310'001);
    doc.undo();
    EXPECT_EQ(width(), 200'000);
    doc.redo();
    EXPECT_EQ(width(), 310'001);
    for (bool plain : {true, false}) {
        const auto path = dir.filePath("rules.blpcb");
        ASSERT_TRUE(saveDesign(doc.design(), path, nullptr, {}, plain));
        auto read = loadDesign(path);
        ASSERT_TRUE(read.ok) << read.error.toStdString();
        EXPECT_TRUE(sameInput(doc.design(), read.design));
        EXPECT_EQ(read.design.circuit.classes.assigned.value(id), "bus");
        EXPECT_EQ(read.design.rules.find(Rule::TrackWidth, {"bus"})->value, 310'001);
    }
}

TEST(BoardRules, OffersAndComparisonInBothDirections) {
    QTemporaryDir dir;
    const auto two = loadRules("two-layer"), four = loadRules("four-layer");
    EXPECT_NE(two.offer, four.offer);
    EXPECT_FALSE(two.date.isEmpty());
    EXPECT_FALSE(four.source.isEmpty());
    EXPECT_EQ(two.find(Rule::TrackMin)->value, 100'000);
    EXPECT_EQ(four.find(Rule::TrackMin)->value, 90'000);
    EXPECT_EQ(two.find(Rule::Ring)->value, 180'000);
    EXPECT_EQ(four.find(Rule::Ring)->value, 150'000);
    EXPECT_EQ(two.find(Rule::ViaRing)->value, 50'000);
    auto design = two;
    design.set({}, {{Rule::Clearance, 90'000}, {Rule::HoleMax, 5'000'000}});
    design.set({"fast", {}, Layer{}}, {{Rule::Edge, 450'000}});
    const auto differences = compare(design, two);
    ASSERT_EQ(differences.size(), 3);
    for (const auto& d : differences) EXPECT_EQ(d.stricter, d.rule != Rule::Clearance);
    for (const auto& d : compare(two, design)) EXPECT_EQ(d.stricter, d.rule == Rule::Clearance);
    const auto path = dir.filePath("local.json");
    saveRules(design, path);
    EXPECT_EQ(loadRules(path), design);
    EXPECT_TRUE(compare(design, loadRules(path)).empty());
}

TEST(BoardRules, AClassLimitCanBeLooserOnOneLayerOnly) {
    auto a = startingRules(), b = a;
    a.set({"fast"}, {{Rule::Edge, 400'000}});
    b.set({{}, {}, Layer{}}, {{Rule::Edge, 500'000}});
    const auto differences = compare(a, b);
    EXPECT_TRUE(std::ranges::any_of(differences, [](const Difference& d) {
        return d.scope == Scope{"fast", {}, Layer{}} && !d.stricter && d.design == 400'000 && d.factory == 500'000;
    }));
}

TEST(BoardRules, InvalidCombinationsAreAtomic) {
    auto rules = startingRules();
    const auto before = rules;
    for (const auto& row : QList<RuleRow>{{{Rule::Ring, -1}}, {{Rule::HoleMin, 7'000'000}},
                                         {{Rule::ViaDiameter, 300'000}}, {{Rule::ViaRing, 200'000}},
                                         {{Rule::TrackMin, 150'000}, {Rule::TrackMax, 140'000}}}) {
        EXPECT_THROW(rules.set({}, row), std::runtime_error);
        EXPECT_EQ(rules, before);
    }
    rules.set({"supply"}, {{Rule::TrackWidth, 800'000}});
    EXPECT_THROW(rules.set({"supply", {}, Layer{}}, {{Rule::TrackMax, 600'000}}), std::runtime_error);
    auto j = toJson(rules);
    j["rules"][0]["values"]["ring"] = -1;
    EXPECT_THROW(rulesFrom(j), std::runtime_error);
    j = toJson(rules);
    j["rules"][0]["layer"] = "bad";
    EXPECT_THROW(rulesFrom(j), std::runtime_error);
    j = toJson(rules);
    j["rules"][0]["values"]["bad"] = 0;
    EXPECT_THROW(rulesFrom(j), std::runtime_error);
    j = toJson(rules);
    j["rules"].push_back(j["rules"][0]);
    EXPECT_THROW(rulesFrom(j), std::runtime_error);
}

} // namespace
} // namespace bl::board
