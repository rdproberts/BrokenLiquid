#include "drawing/Annotations.h"
#include "drawing/Arrange.h"
#include "drawing/Display.h"
#include "drawing/HarnessArrange.h"
#include "spikes/flatten/Fixtures.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <numbers>

namespace bl::drawing {
namespace {
using Action = HarnessAction;

View layout(const HarnessDiagram& graph, bool compact = false) {
    View v;
    v.kind = ViewKind::Harness;
    v.harness.single = true;
    v.harness.compact = compact;
    v.at = {210, 155};
    layHarness(v, {}, {}, graph);
    return v;
}

TEST(RouteHarnessArrange, LengthsFollowBothStylesAndBentLegs) {
    for (bool compact : {false, true}) {
        DrawingModel model;
        Sheet sheet;
        HarnessDiagram graph{trial::loom(0)};
        auto& v = sheet.views.emplace_back(layout(graph, compact));
        v.part = std::make_shared<doc::PartModel>();
        arrangeHarness(v, {Action::Bend, "B", 30, .4});
        layHarness(v, model, sheet, graph);
        auto& run = v.picture->runs.at("B");
        if (compact)
            EXPECT_LT(run.drawn, 135.);
        else
            EXPECT_NEAR(run.drawn, 135., 1e-7);
        const auto find = [&](std::string name) {
            auto& lines = v.picture->lines;
            auto i = std::ranges::find(lines, name, &HarnessPicture::Line::name);
            return v.projection->lines.at(i - lines.begin()).curve;
        };
        auto a = find("B"), b = find("B/leg");
        EXPECT_NEAR(sketch::length(a.b - b.a), 0, 1e-7);
        EXPECT_NEAR(sketch::length(a.b - a.a) + sketch::length(b.b - b.a), run.drawn, 1e-7);
        sheet.annotations = harnessDimensions(v, {}, {}, 1.5, true);
        ASSERT_EQ(sheet.annotations.size(), 4u);
        resolveAnnotations(model, sheet);
        for (const auto& n : sheet.annotations) {
            EXPECT_EQ(n.state, AnnotationState::Ok);
            EXPECT_EQ(n.tolerance.kind, Tolerance::Kind::Symmetric);
            EXPECT_DOUBLE_EQ(n.tolerance.upper, 1.5);
        }
        EXPECT_NEAR(sheet.annotations.at(1).value, 135., 1e-7);
        EXPECT_NEAR(sheet.annotations.back().value, 270., 1e-7);
        graph.graph.segments.at("B").length += 20;
        layHarness(v, model, sheet, graph);
        resolveAnnotations(model, sheet);
        EXPECT_NEAR(sheet.annotations.at(1).value, 155., 1e-7);
        EXPECT_NEAR(sheet.annotations.back().value, 290., 1e-7);
        auto read = readPicture(pictureJson(*v.picture), v.picture->lines.size());
        EXPECT_DOUBLE_EQ(read->angles.at("B").bend->fraction, .4);
        EXPECT_EQ(harnessDistance(*read, "P1", "P2").value(), 290.);
    }
}

TEST(RouteHarnessArrange, DraggingABentConnectorKeepsItsElbow) {
    HarnessDiagram graph{trial::loom(0)};
    for (const bool compact : {false, true}) {
        auto v = layout(graph, compact);
        if (compact) {
            // Halfway would put the elbow inside the 40 mm connector and its clearance.
            auto blocked = v;
            arrangeHarness(blocked, {Action::Bend, "C", 30, .5});
            EXPECT_THROW(layHarness(blocked, {}, {}, graph), std::runtime_error);
        }
        arrangeHarness(v, {Action::Bend, "C", 30, .35});
        layHarness(v, {}, {}, graph);
        const auto p = v.picture->nodes.at("P2").at;
        const auto k = v.picture->nodes.at("K2").at;
        const auto target = k + (p - k) * 1.25;
        const auto old = v.picture->runs.at("C").drawn;
        arrangeHarness(v, {Action::Move, "P2", 0, .5, v.toSheet(target), false});
        layHarness(v, {}, {}, graph);
        EXPECT_TRUE(v.picture->angles.at("C").bend);
        EXPECT_NEAR(v.picture->runs.at("C").drawn, compact ? 1.25 * old : 55., 1e-7);
        EXPECT_LT(sketch::length(v.picture->nodes.at("P2").at - (compact ? target : p)), 1e-7);
    }
}

TEST(RouteHarnessArrange, TenChangesKeepUnrelatedBranches) {
    HarnessDiagram original{trial::row(3)};
    auto v = layout(original);
    arrangeHarness(v, {Action::Turn, "P2", 76});
    layHarness(v, {}, {}, original);
    EXPECT_NEAR(v.picture->angles.at("P2").angle, 75 * std::numbers::pi / 180, 1e-7);
    arrangeHarness(v, {Action::Rotate, "P3", 88});
    layHarness(v, {}, {}, original);
    for (int i = 0; i < 10; ++i) {
        SCOPED_TRACE(i);
        auto changed = original;
        auto& g = changed.graph;
        auto& drop = g.segments.at("P6");
        switch (i) {
        case 0:
            drop.length += 17;
            break;
        case 1:
            drop.length -= 5;
            break;
        case 2:
            drop.diameter += 1;
            break;
        case 3:
            drop.start = {1, 0, 0};
            break;
        case 4:
            g.nodes.at("P6").size.x() += 1;
            break;
        case 5:
            g.nodes.at("P6").kind = route::flat::Node::Splice;
            break;
        case 6:
            changed.names["P6"] = "Other";
            break;
        case 7:
            g.nodes.erase("P6");
            g.segments.erase("P6");
            break;
        case 8:
            trial::plug(g, "more");
            trial::connect(g, "extra", "P6", "more", 60, 90);
            break;
        case 9:
            g.segments["rerouted"] = drop;
            g.segments.erase("P6");
            break;
        }
        auto edited = v;
        keepHarnessNames(changed, *v.picture);
        layHarness(edited, {}, {}, changed);
        for (const auto& [id, node] : v.picture->nodes) {
            if (id == "P6")
                continue;
            EXPECT_LT(sketch::length(edited.picture->nodes.at(id).at - node.at), 1e-7) << id;
        }
        if (i != 7)
            EXPECT_TRUE(edited.picture->runs.contains("P6"));
        EXPECT_NEAR(edited.harness.edits->rotations.at("P3"), std::numbers::pi / 2, 1e-7);
    }
}

TEST(RouteHarnessArrange, RerouteAndSwapBranches) {
    HarnessDiagram graph{trial::row(2)};
    graph.identities["P2"] = "pin";
    auto v = layout(graph);
    const auto up = v.picture->nodes.at("P2").at.y;
    arrangeHarness(v, {Action::Flip, "P2"});
    layHarness(v, {}, {}, graph);
    EXPECT_LT(v.picture->nodes.at("P2").at.y, up);
    auto& g = graph.graph;
    g.nodes["other"] = g.nodes.at("P2");
    g.nodes.erase("P2");
    g.segments["replacement"] = g.segments.at("P2");
    g.segments.at("replacement").to = "other";
    g.segments.erase("P2");
    graph.identities = {{"other", "pin"}};
    keepHarnessNames(graph, *v.picture);
    layHarness(v, {}, {}, graph);
    EXPECT_TRUE(v.picture->nodes.contains("P2"));
    EXPECT_TRUE(v.picture->runs.contains("P2"));
    arrangeHarness(v, {Action::Again, "P2"});
    EXPECT_FALSE(v.harness.edits->branches.contains("P2"));
}

// Lines of the dimensions that cross one another or a run away from its ends, and texts on anything.
int muddled(const DrawingModel& model, const Sheet& sheet, const View& v) {
    std::vector<std::pair<P2, P2>> lines;
    std::vector<Box2> texts;
    for (const auto& item : itemsOf(model, sheet, v))
        if (const auto* c = std::get_if<Curve2>(&item.shape);
            c && item.line >= 0 && !v.picture->lines.at(item.line).name.starts_with("node/"))
            lines.emplace_back(c->a, c->b);
    int count = 0;
    for (const auto& n : sheet.annotations) {
        std::vector<std::pair<P2, P2>> own;
        for (const auto& item : itemsOf(model, sheet, n)) {
            if (const auto* c = std::get_if<Curve2>(&item.shape)) {
                own.emplace_back(c->a, c->b);
            } else if (std::holds_alternative<Label>(item.shape)) {
                for (const auto& t : texts) count += t.overlaps(item.box());
                texts.push_back(item.box());
            }
        }
        for (const auto& [a, b] : own)
            for (const auto& [c, d] : lines) {
                const P2 u = b - a, w = d - c;
                const double den = sketch::cross(u, w);
                if (std::abs(den) < 1e-9) continue;
                const double s = sketch::cross(c - a, w) / den, t = sketch::cross(c - a, u) / den;
                count += s > .05 && s < .95 && t > .05 && t < .95;
            }
        lines.insert(lines.end(), own.begin(), own.end());
    }
    return count;
}

TEST(RouteHarnessArrange, DimensionsLieClearAndTurnWithTheirRun) {
    DrawingModel model;
    Sheet& sheet = model.sheets.emplace_back();
    HarnessDiagram graph{trial::loom(0)};
    auto& v = sheet.views.emplace_back(layout(graph));
    v.part = std::make_shared<doc::PartModel>();
    sheet.annotations = harnessDimensions(v, {}, {}, 1.5, true);
    const auto ids = lengthsOf(sheet, v.id);
    EXPECT_EQ(ids.size(), 4u);
    EXPECT_TRUE(harnessDimensions(v, {}, {}, 1.5, true, sheet.annotations).empty());
    resolveAnnotations(model, sheet);
    arrange(model, sheet, ids);
    EXPECT_EQ(muddled(model, sheet, v), 0);
    // A quarter turn of everything: each dimension is as far from its run as before, on the same side.
    const auto before = v.picture;
    const auto had = sheet.annotations;
    v.turns = 1;
    layHarness(v, model, sheet, graph);
    turnDimensions(sheet, v.id, *before, *v.picture);
    for (size_t i = 0; i < had.size(); ++i) {
        EXPECT_NEAR(sheet.annotations[i].place.x, -had[i].place.y, 1e-6);
        EXPECT_NEAR(sheet.annotations[i].place.y, had[i].place.x, 1e-6);
    }
}

TEST(RouteHarnessArrange, FortyConnectorsArrangeClear) {
    HarnessDiagram graph{trial::loom(4)};
    auto v = layout(graph);
    arrangeHarness(v, {Action::Again, {}});
    layHarness(v, {}, {}, graph);
    EXPECT_EQ(harnessDimensions(v, {}, {}, 2, true).size(), graph.graph.segments.size() + 1);
    std::vector<Box2> boxes;
    for (const auto& [id, node] : v.picture->nodes) {
        const auto half = graph.graph.nodes.at(id).size / 2;
        const auto p = node.at;
        Box2 b{p.x - half.x(), p.y - half.y(), p.x + half.x(), p.y + half.y()};
        for (const auto& other : boxes)
            EXPECT_FALSE(other.overlaps(b)) << id;
        boxes.push_back(b);
    }
}
} // namespace
} // namespace bl::drawing
