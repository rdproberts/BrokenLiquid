#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "doc/Weld.h"
#include "drawing/Annotations.h"
#include "drawing/AutoDrawing.h"
#include "kernel/ShapeInfo.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>

using namespace bl;

namespace {
doc::PartModel frame(kernel::JointStyle joint = kernel::JointStyle::Mitre) {
    doc::PartModel m;
    auto& sk = m.sketches.emplace_back();
    sk.plane = doc::standardPlane(0);
    sk.sketch.addLine(0, 0, 100, 0);
    sk.sketch.addLine(100, 0, 100, 60);
    sk.sketch.addLine(100, 60, 0, 60);
    sk.sketch.addLine(0, 60, 0, 0);
    auto& path = m.features.emplace_back();
    path.type = doc::FeatureType::Sketch;
    path.id = sk.id;
    auto& f = m.features.emplace_back();
    f.type = doc::FeatureType::Weld;
    f.weld.paths = {sk.id};
    f.weld.section = {"SHS 20x20x2", "tube", 20, 20, 2};
    f.weld.joint = joint;
    doc::rebuild(m);
    return m;
}

double volume(const doc::PartModel& m) {
    double sum = 0;
    for (const auto& b : m.bodies) {
        sum += kernel::computeStats(b.shape).volume;
    }
    return sum;
}
} // namespace

TEST(Weld, MitresAndDrawing) {
    auto m = frame();
    ASSERT_TRUE(bench::allBuilt(m)) << m.features.back().message.toStdString();
    ASSERT_EQ(m.bodies.size(), 4u);
    EXPECT_NEAR(volume(m), 144*320, 1e-4);
    const auto list = doc::cutList(m);
    ASSERT_EQ(list.size(), 2u);
    EXPECT_NEAR(list[0].length, 120, 1e-6);
    EXPECT_NEAR(list[1].length, 80, 1e-6);
    EXPECT_EQ(list[0].count, 2);
    EXPECT_EQ(list[1].count, 2);
    EXPECT_NEAR(list[1].angle1, 45, 1e-6);
    EXPECT_NEAR(list[1].angle2, 45, 1e-6);
    drawing::DrawingModel drawing;
    drawing::Sheet sheet;
    auto& view = sheet.views.emplace_back();
    view.part = std::make_shared<doc::PartModel>(m);
    ASSERT_FALSE(drawing::addBom(drawing, sheet, view.id).isNull());
    auto rows = drawing::tableRows(drawing, sheet, sheet.annotations.back());
    ASSERT_EQ(rows.size(), 3u);
    EXPECT_EQ(rows.at(1).at(1), QStringLiteral("120.00"));
    EXPECT_EQ(rows.at(0).back(), QStringLiteral("CUTS"));
    EXPECT_EQ(rows.at(2).back(), QStringLiteral("opposed"));
    EXPECT_EQ(rows.at(2).at(rows.at(2).size() - 2), QStringLiteral("2"));
}

TEST(Weld, ButtAndTrim) {
    for (bool first : {true, false}) {
        auto m = frame(first ? kernel::JointStyle::First : kernel::JointStyle::Second);
        ASSERT_EQ(m.bodies.size(), 4u);
        EXPECT_NEAR(m.bodies[0].stock->length, first ? 120 : 80, 1e-6);
        EXPECT_NEAR(volume(m), 144*320, 1e-4);
    }
    auto m = frame(kernel::JointStyle::Separate);
    ASSERT_EQ(m.bodies.size(), 4u);
    auto& trim = m.features.emplace_back();
    trim.type = doc::FeatureType::Weld;
    trim.weld.kind = doc::WeldKind::Trim;
    trim.weld.member = m.bodies[0].id;
    trim.weld.other = m.bodies[1].id;
    trim.weld.gap = 2;
    const auto built = [&m] {
        return std::ranges::none_of(m.features, [](const doc::Feature& f) { return f.state == doc::FeatureState::Error; });
    };
    EXPECT_EQ(m.features[1].state, doc::FeatureState::Warning); // they run through each other until they are trimmed
    doc::rebuild(m);
    ASSERT_TRUE(built());
    EXPECT_NEAR(m.bodies[0].stock->length, 88, 1e-6);
    const auto& side = m.bodies[1].named;
    for (const auto& [face, name] : side.faces) {
        if (auto plane = kernel::planeOfFace(face); plane &&
            plane->Axis().Direction().X() > .99 && std::abs(plane->Location().X()-110) < 1e-6) {
            trim.weld.face = kernel::referenceTo(side, face);
        }
    }
    ASSERT_TRUE(trim.weld.face);
    trim.weld.other = {};
    doc::rebuild(m);
    ASSERT_TRUE(built());
    EXPECT_NEAR(m.bodies[0].stock->length, 108, 1e-6);
}

TEST(Weld, SketchChangeOpenAndUndo) {
    auto m = frame();
    ASSERT_EQ(m.bodies.size(), 4u);
    const auto id = m.bodies.front().id;
    const auto& named = m.bodies.front().named;
    const auto key = m.bodies.front().stock->key + "/EndCap";
    ASSERT_EQ(named.find(key).size(), 1u);
    QTemporaryDir folder;
    const auto file = folder.filePath(QStringLiteral("frame.blpart"));
    ASSERT_TRUE(doc::savePart(m, file));
    auto opened = doc::loadPart(file);
    ASSERT_TRUE(opened.ok);
    doc::Document d(doc::DocumentType::Part, file, std::move(opened.model));
    ASSERT_TRUE(d.transact(QStringLiteral("Lengthen"), [](doc::PartModel& part) {
        auto& sk = part.sketches.front().sketch;
        for (const auto& c : sk.curves()) {
            for (auto point : {c.p1,c.p2}) {
                if (auto* p = sk.point(point); p->x == 100) {
                    p->x = 150;
                }
            }
        }
        return true;
    }));
    ASSERT_TRUE(d.model().body(id));
    EXPECT_NEAR(d.model().body(id)->stock->length, 170, 1e-6);
    EXPECT_EQ(d.model().body(id)->named.find(key).size(), 1u);
    d.undo();
    EXPECT_NEAR(d.model().body(id)->stock->length, 120, 1e-6);
}

TEST(Weld, TableBenchmarkAndPlates) {
    auto m = bench::weldTable();
    doc::rebuild(m);
    ASSERT_TRUE(bench::allBuilt(m)) << m.features.back().message.toStdString();
    ASSERT_EQ(m.bodies.size(), 16u);
    EXPECT_EQ(doc::cutList(m).size(), 3u);
    EXPECT_NEAR(volume(m), 144*(2600 + 4*690) + 4*3*(400 + 450), 1e-3);
}
