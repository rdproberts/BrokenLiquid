#include "doc/Route.h"
#include "drawing/Annotations.h"
#include "drawing/DrawingFile.h"
#include "drawing/HarnessView.h"
#include "drawing/Output.h"
#include "route/Path.h"
#include "spikes/flatten/Fixtures.h"

#include <QFile>
#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace bl::drawing {
namespace {
View placed(int sample, bool compact, bool single = true) {
    View view;
    view.kind = ViewKind::Harness;
    view.at = {210, 152};
    view.harness.compact = compact;
    view.harness.single = single;
    layHarness(view, DrawingModel{}, Sheet{}, {trial::loom(sample)});
    return view;
}

TEST(RouteHarnessView, AllFiveTreesAtScale) {
    for (int i = 0; i < 5; ++i) {
        auto v = placed(i, false);
        auto graph = trial::loom(i);
        auto display = itemsOf(DrawingModel{}, Sheet{}, v);
        std::map<std::string, double> lengths;
        for (const auto& item : display) {
            if (item.line < 0)
                continue;
            auto name = v.picture->lines.at(item.line).name;
            if (name.starts_with("node/") || name.ends_with("/end"))
                continue;
            const auto& c = std::get<Curve2>(item.shape);
            lengths[name.substr(0, name.find("/cut/"))] += sketch::length(c.b - c.a);
        }
        ASSERT_EQ(lengths.size(), graph.segments.size());
        for (auto& [name, edge] : graph.segments)
            EXPECT_NEAR(lengths[name], edge.length, .001) << name;
        if (i == 4) {
            EXPECT_EQ(v.picture->angles.size(), graph.segments.size());
            EXPECT_FALSE(v.projection->box.isEmpty());
        }
    }
}

TEST(RouteHarnessView, NamedAnchorsAndStableOrigin) {
    auto v = placed(2, false);
    auto graph = trial::loom(2);
    auto previous = v.projection;
    auto first = v.picture;
    auto it = std::ranges::find(first->lines, std::string("P2"), &HarnessPicture::Line::name);
    ASSERT_NE(it, first->lines.end());
    auto anchor = anchorFor(v, int(it - first->lines.begin()));
    ASSERT_TRUE(anchor);
    graph.segments["P2"].length += 10;
    layHarness(v, DrawingModel{}, Sheet{}, {graph});
    auto g = geometryOf(v, *anchor);
    ASSERT_TRUE(g.found());
    EXPECT_NEAR(g.length, graph.segments["P2"].length, 1e-7);
    for (size_t i = 0; i < first->lines.size(); ++i) {
        auto name = first->lines[i].name;
        if (name == "P2" || name.starts_with("node/P2/"))
            continue;
        const auto& a = previous->lines[i].curve;
        auto line = std::ranges::find(v.picture->lines, name, &HarnessPicture::Line::name);
        ASSERT_NE(line, v.picture->lines.end());
        auto b = v.projection->lines[line - v.picture->lines.begin()].curve;
        EXPECT_NEAR(sketch::length(a.a - b.a) + sketch::length(a.b - b.b), 0, 1e-8) << name;
    }
}

// Two wires share a run and go opposite ways in the table. The run is drawn from the far plug.
TEST(RouteHarnessView, NamesTheEndsWhicheverWayARunGoes) {
    doc::PartModel part;
    doc::Feature feature;
    auto graph = std::make_shared<doc::RouteGraph>();
    auto built = std::make_shared<doc::BuiltRoute>();
    auto rows = std::make_shared<doc::HarnessSnapshot>();
    doc::HarnessEnd plugs[2];
    auto& run = graph->segments.emplace_back();
    std::vector<route::Guide> guides;
    for (int i : {1, 0}) {
        auto& link = part.external.emplace_back();
        link.source = QUuid::createUuid();
        plugs[i].tag = i ? "J2" : "J1";
        plugs[i].number = "1";
        plugs[i].component = {link.source};
        auto& node = graph->nodes.emplace_back();
        node.kind = doc::RouteNode::Kind::Pin;
        node.link = link.id;
        node.pin = "1";
        node.at = {i * 100., 0, 0};
        built->nodes.insert(node.id, node);
        run.nodes.push_back(node.id);
        guides.push_back({{i * 100., 0, 0}, {}, 0});
    }
    for (int i : {0, 1}) {
        auto& wire = graph->wires.emplace_back();
        wire.diameter = 1;
        run.wires.push_back(wire.id);
        rows->rows[wire.id].from = plugs[i];
        rows->rows[wire.id].to = plugs[1 - i];
        built->ways[wire.id].ends = run.nodes;
    }
    built->paths.insert(run.id, std::make_shared<route::Path>(route::fit(guides, route::Style::Straight, 5)));
    built->diameters.insert(run.id, 2);
    graph->snapshot = rows;
    feature.route = graph;
    feature.routed = built;
    const auto name = [](QUuid id) { return id.toString(QUuid::WithoutBraces).toStdString(); };
    HarnessOptions options;
    auto made = harnessDiagram(feature, part, options);
    EXPECT_EQ(made.names[name(run.nodes[0])], "J2.1");
    EXPECT_EQ(made.names[name(run.nodes[1])], "J1.1");
    EXPECT_TRUE(made.warning.isEmpty());
    options.trunk = QUuid::createUuid();
    made = harnessDiagram(feature, part, options);
    EXPECT_EQ(made.graph.trunk.size(), 2u);
    EXPECT_FALSE(made.warning.isEmpty());
}

TEST(RouteHarnessView, WritesLengthsInTheUnitsOfTheDrawing) {
    View view = placed(1, true);
    const auto written = [&] {
        QStringList all;
        for (auto& label : view.picture->labels)
            all << label.text;
        return all.join(' ');
    };
    EXPECT_TRUE(written().contains(" mm")) << written().toStdString();
    DrawingModel inches;
    inches.units.system = UnitSystem::Inch;
    layHarness(view, inches, Sheet{}, {trial::loom(1)});
    EXPECT_TRUE(written().contains(" in") && !written().contains(" mm")) << written().toStdString();
}

TEST(RouteHarnessView, NotesAndBalloonsFollowTheNode) {
    DrawingModel model;
    auto& sheet = model.sheets.front();
    sheet.views.push_back(placed(2, false));
    auto& v = sheet.views.front();
    v.part = std::make_shared<doc::PartModel>();
    auto& lines = v.picture->lines;
    auto it = std::ranges::find(lines, std::string("node/P2/0"), &HarnessPicture::Line::name);
    ASSERT_NE(it, lines.end());
    auto anchor = anchorFor(v, int(it - lines.begin()));
    ASSERT_TRUE(anchor);
    for (auto type : {AnnotationType::Note, AnnotationType::Balloon}) {
        auto& a = sheet.annotations.emplace_back();
        a.type = type;
        a.view = v.id;
        a.text = type == AnnotationType::Note ? "Plug" : "1";
        a.anchors[0] = *anchor;
    }
    resolveAnnotations(model, sheet);
    auto before = sheet.annotations.front().geometry[0];
    ASSERT_TRUE(before && before->curve);
    auto graph = trial::loom(2);
    graph.segments["P2"].length += 10;
    layHarness(v, model, sheet, {graph});
    resolveAnnotations(model, sheet);
    for (const auto& a : sheet.annotations) {
        ASSERT_EQ(a.state, AnnotationState::Ok);
        ASSERT_TRUE(a.geometry[0] && a.geometry[0]->curve);
        EXPECT_NEAR(sketch::length(a.geometry[0]->curve->a - before->curve->a), 10, 1e-7);
    }
}

TEST(RouteHarnessView, GoldenStylesAndCachedLabels) {
    QTemporaryDir folder;
    for (bool compact : {false, true}) {
        DrawingModel m;
        Sheet& s = m.sheets.front();
        View v = placed(compact ? 1 : 0, compact, compact);
        v.file = folder.filePath("test.blpart");
        s.views.push_back(v);
        auto made = svgOf(displayOf(m, s, {}, false));
        auto file = folder.filePath("test.bldraw");
        ASSERT_TRUE(saveDrawing(m, file));
        auto saved = loadDrawing(file);
        ASSERT_TRUE(saved.ok) << saved.error.toStdString();
        EXPECT_EQ(svgOf(displayOf(saved.model, saved.model.sheets.front(), {}, false)), made);
        QFile golden(QStringLiteral(BL_GOLDEN "/harness-%1.svg").arg(compact ? "compact" : "true"));
        if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
            ASSERT_TRUE(golden.open(QIODevice::WriteOnly));
            ASSERT_EQ(golden.write(made), made.size());
            golden.close();
        }
        ASSERT_TRUE(golden.open(QIODevice::ReadOnly));
        EXPECT_EQ(golden.readAll().replace("\r", ""), made);
    }
}

TEST(RouteHarnessView, RefusesInvalidLayout) {
    auto graph = trial::loom(0);
    auto view = placed(0, false);
    graph.segments.at("A").length = 0;
    EXPECT_THROW(layHarness(view, DrawingModel{}, Sheet{}, {graph}), std::invalid_argument);
    view.part = std::make_shared<doc::PartModel>();
    rebuildHarness(view, DrawingModel{}, Sheet{});
    EXPECT_EQ(view.state, ViewState::Failed);
    EXPECT_FALSE(view.projection);
    EXPECT_FALSE(view.message.isEmpty());
}
} // namespace
} // namespace bl::drawing
