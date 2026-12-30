#include "assembly/Bom.h"
#include "bench/HarnessFixture.h"

#include <gtest/gtest.h>

using namespace bl;
using namespace bl::electrical;

TEST(ElectricalHarness, TenWiresTwoHarnessesOneLeft) {
    bench::HarnessFixture f(10);
    auto loose = f.view();
    ASSERT_EQ(loose.unrouted.size(), 10);
    EXPECT_EQ(loose.lines.size(), 10);
    EXPECT_EQ(loose.lines[0].colour, QColor::fromRgb(rgbOf(Colour::Red)));
    EXPECT_DOUBLE_EQ(loose.lines[0].points[1].X(), 160);
    f.make("A", 1, 5);
    f.make("B", 6, 9);
    const auto scene = f.view();
    EXPECT_EQ(scene.unrouted, QStringList{"W10"});
    ASSERT_EQ(scene.lines.size(), 3);
    EXPECT_EQ(f.highlight(scene), 10u);
    const auto& model = f.assembly->model();
    ASSERT_EQ(model.components.size(), 4u);
    EXPECT_EQ(scene.rows.value(model.components[0].id).size(), 10);
    const auto& c = model.components[2];
    EXPECT_EQ(scene.rows.value(c.id).size(), 5);
    EXPECT_EQ(scene.rows.value(scene.lines.front().segment), scene.rows.value(c.id));
    EXPECT_FALSE(harnessStale(f.wiring->project(), *c.part));
    auto project = f.wiring->project();
    project.wires[0].colour = WireColour{Colour::Blue};
    EXPECT_TRUE(harnessStale(project, *c.part));
    int wires = 0, terminals = 0, connectors = 0;
    for (const auto& item : harnessItems(*c.part)) {
        if (item.kind == "Wire") {
            wires += item.count;
            EXPECT_DOUBLE_EQ(item.length, 5 * 164.);
        }
        if (item.kind == "Terminal")
            terminals += item.count;
        if (item.kind == "Connector")
            connectors += item.count;
    }
    EXPECT_EQ(wires, 5);
    EXPECT_EQ(terminals, 2); // all five wires are on the same two pins
    EXPECT_EQ(connectors, 2);
    f.assembly->undo();
    EXPECT_EQ(f.wiring->project().harnesses.size(), 1);
    EXPECT_EQ(f.view().unrouted.size(), 5);
    f.wiring->redo();
    EXPECT_EQ(f.view().unrouted.size(), 1);
    f.wiring->undo();
    f.wiring->undo();
    EXPECT_EQ(f.assembly->model().components.size(), 2u);
}

TEST(ElectricalHarness, NameAndNumberAreSuggestionsOnlyWhenUnique) {
    Device d;
    d.tag = "J1";
    d.partNumber = "Plug";
    QList<ConnectorChoice> choices{{{QUuid::createUuid()}, "Left/J1<1>", "Plug"},
                                   {{QUuid::createUuid()}, "J2", "Plug"}};
    EXPECT_EQ(suggestion(d, choices), choices[0].path);
    d.tag = "Spare";
    EXPECT_TRUE(suggestion(d, choices).isEmpty());
    choices[1].partNumber = "Other";
    EXPECT_EQ(suggestion(d, choices), choices[0].path);
}

TEST(ElectricalHarness, MatchesEveryDeviceThatIsClear) {
    bench::HarnessFixture f(2);
    f.wiring->transact("Loosen", [](auto& p) {
        for (auto& d : p.devices)
            d.component.clear();
        p.devices.append({.tag = "X9"});
        return true;
    });
    EXPECT_EQ(bindDevices(*f.wiring, f.assembly->model()), QStringList{"X9"});
    EXPECT_EQ(f.wiring->project().devices[0].component, QList<QUuid>{f.assembly->model().components[0].id});
    f.wiring->undo();
    EXPECT_TRUE(f.wiring->project().devices[1].component.isEmpty());
    // Two that mean the same component: neither gets it.
    f.wiring->transact("Twice", [](auto& p) {
        p.devices[1].tag = "Spare";
        p.devices[1].partNumber = "J1";
        return true;
    });
    EXPECT_EQ(bindDevices(*f.wiring, f.assembly->model()), (QStringList{"J1", "Spare", "X9"}));
}

TEST(ElectricalHarness, APickedBranchGivesItsOwnWires) {
    bench::HarnessFixture f(3);
    f.make("Loom", 1, 3);
    auto part = *f.assembly->model().components.back().part;
    const auto* before = harnessFeature(part);
    const QUuid out = before->route->wires.back().id;
    const auto all = wiresAt(part, {});
    EXPECT_EQ(all.size(), 3);
    EXPECT_EQ(wiresAt(part, part.bodies.front().named.faces.front().first), all);
    // The last wire leaves in the middle.
    auto graph = std::make_shared<doc::RouteGraph>(*before->route);
    doc::RouteNode fork, tip;
    fork.kind = doc::RouteNode::Kind::Junction;
    fork.at = {80, 0, 0};
    tip.at = {120, 40, 0};
    auto trunk = graph->segments.front();
    doc::RouteSegment rest, branch;
    rest.nodes = {fork.id, trunk.nodes.back()};
    rest.wires = {trunk.wires[0], trunk.wires[1]};
    branch.nodes = {fork.id, tip.id};
    branch.wires = {out};
    trunk.nodes.back() = fork.id;
    graph->segments = {trunk, rest, branch};
    graph->nodes.push_back(fork);
    graph->nodes.push_back(tip);
    part.feature(before->id)->route = graph;
    doc::rebuild(part);
    ASSERT_TRUE(harnessFeature(part)->routed) << harnessFeature(part)->message.toStdString();
    ASSERT_EQ(part.bodies.size(), 1u);
    int own = 0;
    for (const auto& [face, name] : part.bodies.front().named.faces) {
        const auto ids = wiresAt(part, face);
        if (name.find(branch.id.toString(QUuid::WithoutBraces).toStdString()) != std::string::npos) {
            EXPECT_EQ(ids, QSet<QUuid>{out});
            ++own;
        } else {
            EXPECT_GE(ids.size(), 2);
        }
    }
    EXPECT_GT(own, 1);
}

TEST(ElectricalHarness, MissingSizeAndLaterEdits) {
    bench::HarnessFixture f(2);
    const auto path = f.folder.filePath("Size.blpart");
    EXPECT_THROW(makeHarness(*f.wiring, *f.assembly, "Size", {"W1"}, path), std::runtime_error);
    EXPECT_FALSE(QFileInfo::exists(path));
    EXPECT_FALSE(f.wiring->canUndo());
    EXPECT_FALSE(f.assembly->canUndo());
    f.make("Size", 1, 1);
    ASSERT_TRUE(f.assembly->transact("Later edit", [](auto& next) {
        next.components.front().hidden = true;
        return true;
    }));
    f.wiring->undo();
    EXPECT_TRUE(f.assembly->model().components.front().hidden);
    EXPECT_EQ(f.assembly->undoLabel(), "Later edit");
    EXPECT_EQ(f.view().unrouted.size(), 2);
}

TEST(ElectricalHarness, TwoHundredShareTheSameRun) {
    bench::HarnessFixture f;
    f.make("Loom", 1, 200);
    const auto scene = f.view();
    EXPECT_EQ(f.highlight(scene), 200u);
    EXPECT_TRUE(scene.unrouted.isEmpty());
    EXPECT_EQ(scene.lines.size(), 1);
}
