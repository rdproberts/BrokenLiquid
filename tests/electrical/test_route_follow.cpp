#include "assembly/Interference.h"
#include "assembly/Motion.h"
#include "bench/RouteFixture.h"
#include "doc/PartFile.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace bl::assembly {
namespace {

TEST(RouteFollow, TwoHundredWires) {
    auto a = bench::wiredLid();
    ASSERT_EQ(a.components.back().part->bodies.size(), 200u) << a.components.back().message.toStdString();
    bench::openLid(a);
    EXPECT_TRUE(bench::lidFollowed(a));
}

TEST(RouteFollow, PreviewAndRecordedMotion) {
    auto a = bench::wiredLid(1);
    auto preview = a;
    preview.components.front().placement.position.SetX(145);
    previewRoutes(preview);
    ASSERT_EQ(preview.explodeLines.size(), 1u);
    EXPECT_TRUE(preview.components.back().part->bodies.empty());
    EXPECT_NEAR(preview.explodeLines.front().to.X(), 145, 1e-6);
    ASSERT_EQ(a.components.back().part->bodies.size(), 1u);
    Recording recording;
    auto& frame = recording.frames.emplace_back();
    for (const auto& c : preview.components) {
        recording.components.push_back(c.id);
        frame.poses.push_back(c.placement);
    }
    ASSERT_TRUE(restoreFrame(a, recording, 0));
    auto& harness = a.components.back();
    ASSERT_TRUE(harness.part->features.front().routed);
    EXPECT_NEAR(harness.part->features.front().routed->paths.first()->length, 145, 1e-6);
}

TEST(RouteFollow, MissingPinKeepsWholePathAndRecovers) {
    auto a = bench::wiredLid(2);
    auto& lid = a.components.front();
    auto& harness = a.components.back();
    const auto original = lid.part;
    const auto saved = harness.part->features.front().route;
    auto broken = std::make_shared<doc::PartModel>(*original);
    broken->features.front().connection.pins[1].number = QStringLiteral("7");
    doc::rebuild(*broken);
    lid.part = broken;
    bench::openLid(a);
    EXPECT_EQ(harness.part->features.front().route, saved);
    EXPECT_EQ(harness.part->features.front().state, doc::FeatureState::Warning);
    EXPECT_TRUE(harness.message.contains("Lid") && harness.message.contains("Socket") && harness.message.contains("2"));
    lid.part = original;
    refreshReferences(a);
    EXPECT_EQ(harness.part->features.front().state, doc::FeatureState::Ok);
    EXPECT_DOUBLE_EQ(harness.part->features.front().route->nodes.back().at.X(), 125);
}

TEST(RouteFollow, ReplacementByNumberThenUniqueNameEvenAfterReopening) {
    auto a = bench::wiredLid(2);
    auto& lid = a.components.front();
    auto& harness = a.components.back();
    QTemporaryDir dir;
    auto path = dir.filePath(QStringLiteral("Harness.blpart"));
    ASSERT_TRUE(doc::savePart(*harness.part, path));
    auto read = doc::loadPart(path);
    ASSERT_TRUE(read.ok);
    doc::rebuild(read.model);
    ASSERT_EQ(read.model.bodies.size(), 2u);
    harness.part = std::make_shared<doc::PartModel>(read.model);
    auto other = bench::wiredLid(2);
    auto socket = std::make_shared<doc::PartModel>(*other.components.front().part);
    auto& pins = socket->features.front().connection.pins;
    pins[0].name = QStringLiteral("Changed");
    pins[1].number = QStringLiteral("7");
    doc::rebuild(*socket);
    lid.fileId = socket->fileId;
    lid.part = socket;
    bench::openLid(a);
    const auto& refs = harness.part->external;
    ASSERT_EQ(refs.size(), 2u);
    EXPECT_TRUE(refs.front().status.contains("number")) << refs.front().status.toStdString();
    EXPECT_TRUE(refs.back().status.contains("P1")) << refs.back().status.toStdString();
    EXPECT_EQ(refs.back().sourceFile, lid.fileId);
    const auto& nodes = harness.part->features.front().route->nodes;
    EXPECT_EQ(nodes[1].pin, "1");
    EXPECT_EQ(nodes.back().pin, "7");
    EXPECT_DOUBLE_EQ(nodes.back().at.X(), 125);
}

} // namespace
} // namespace bl::assembly
