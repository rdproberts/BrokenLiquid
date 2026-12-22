#include "assembly/AssemblyModel.h"
#include "assembly/AssemblyRebuild.h"
#include "bench/BenchAssemblies.h"
#include "doc/Rebuild.h"
#include "exchange/Share.h"
#include "kernel/ShapeInfo.h"

#include <QFile>
#include <QTemporaryDir>

#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <gtest/gtest.h>

#include <numbers>

using namespace bl;

namespace bl::web {
void checkGeometry();
}

namespace {

doc::PartModel block() {
    doc::PartModel part;
    auto& f = part.features.emplace_back();
    f.type = doc::FeatureType::Primitive;
    f.name = QStringLiteral("Box1");
    f.body = QUuid::createUuid();
    f.primitive.width = 20;
    f.primitive.depth = 30;
    f.primitive.height = 40;
    doc::rebuild(part);
    auto& body = part.bodies.at(0);
    body.name = QStringLiteral("Housing");
    doc::Appearance finish;
    finish.color = QColor(30, 80, 100);
    finish.metalness = 0.6;
    finish.roughness = 0.3;
    finish.transparency = 0.25;
    part.scene.paint(body.id, {}, finish);
    const auto face = TopoDS::Face(TopExp_Explorer(body.shape, TopAbs_FACE).Current());
    finish.color = Qt::red;
    part.scene.paint(body.id, kernel::referenceTo(body.named, face), finish);
    return part;
}

web::Model read(const QString& path) {
    QFile file(path);
    EXPECT_TRUE(file.open(QIODevice::ReadOnly));
    return web::decode(file.readAll().toStdString());
}

} // namespace

TEST(WebViewer, GeometryInNativeAndNode) {
    EXPECT_NO_THROW(web::checkGeometry());
}

TEST(WebViewer, VisiblePartAndFaceFinish) {
    auto part = block();
    part.units.system = UnitSystem::Inch;
    auto hidden = part.bodies.front();
    hidden.visible = false;
    part.bodies.push_back(hidden);
    QTemporaryDir dir;
    const auto path = dir.filePath(QStringLiteral("part.blview"));
    EXPECT_TRUE(exchange::share(part, path).isEmpty());
    const auto m = read(path);
    ASSERT_EQ(m.bodies.size(), 1u);
    ASSERT_EQ(m.nodes.size(), 1u);
    EXPECT_EQ(m.nodes[0].name, "Housing");
    EXPECT_EQ(m.units, part.units);
    EXPECT_NEAR(kernel::shapeVolume(m.placed(0)), 24000, 1e-5);
    const auto stats = kernel::computeStats(m.placed(0));
    EXPECT_TRUE(stats.valid);
    EXPECT_EQ(stats.faces, 6);
    EXPECT_EQ(stats.edges, 12);
    EXPECT_EQ(stats.vertices, 8);
    const auto& body = m.bodies.front();
    EXPECT_FLOAT_EQ(body.material.metalness, 0.6f);
    EXPECT_FLOAT_EQ(body.material.roughness, 0.3f);
    EXPECT_FLOAT_EQ(body.material.transparency, 0.25f);
    EXPECT_FLOAT_EQ(body.material.rgb[1], QColor(30, 80, 100).greenF());
    ASSERT_EQ(body.faces.size(), 1u);
    EXPECT_EQ(body.faces.front().first, 1);
    EXPECT_FLOAT_EQ(body.faces.front().second.rgb[0], 1);
    part.bodies.front().visible = false;
    EXPECT_FALSE(exchange::share(part, path).isEmpty());
    EXPECT_EQ(read(path).nodes.size(), 1u); // a failed save leaves the previous file alone
}

TEST(WebViewer, NestedPlacementsAndVisibility) {
    const auto part = std::make_shared<doc::PartModel>(block());
    auto sub = std::make_shared<assembly::AssemblyModel>();
    auto& child = sub->components.emplace_back();
    child.name = QStringLiteral("Insert");
    child.placement.position.SetX(10);
    child.part = part;
    child.exploded = gp_Vec(0, 0, 500); // how the sub-assembly's own window shows it says nothing here
    assembly::AssemblyModel assembly;
    for (int i = 0; i < 4; ++i) {
        auto& c = assembly.components.emplace_back();
        c.name = QStringLiteral("Module %1").arg(i);
        c.part = part;
        c.assembly = sub;
        c.placement.position.SetY(50 * i);
        c.placement.rotation = gp_Quaternion(gp::DZ(), std::numbers::pi / 2);
        c.transparent = i == 1;
        c.hidden = i == 2;
        c.suppressed = i == 3;
    }
    QTemporaryDir dir;
    const auto path = dir.filePath(QStringLiteral("pair.blview"));
    ASSERT_TRUE(exchange::share(assembly, path).isEmpty());
    const auto m = read(path);
    ASSERT_EQ(m.nodes.size(), 6u);
    ASSERT_EQ(m.bodies.size(), 1u);
    EXPECT_EQ(m.nodes[3].name, "Module 1");
    EXPECT_TRUE(m.nodes[3].transparent);
    EXPECT_EQ(m.nodes[4].parent, 3);
    EXPECT_EQ(m.nodes[4].name, "Insert");
    EXPECT_EQ(m.nodes[5].parent, 4);
    EXPECT_NEAR(m.world(5).TranslationPart().Y(), 60, 1e-6);
    EXPECT_NEAR(kernel::shapeVolume(m.placed(5)), 24000, 1e-5);
    const auto bounds = kernel::shapeBounds(m.placed(5));
    EXPECT_NEAR(bounds[0], -15, 1e-5);
    EXPECT_NEAR(bounds[1], 50, 1e-5);
    EXPECT_NEAR(bounds[3], 15, 1e-5);
    EXPECT_NEAR(bounds[4], 70, 1e-5);
    EXPECT_FLOAT_EQ(m.bodies[0].material.metalness, 0.6f);
}

TEST(WebViewer, InvalidFiles) {
    auto bytes = web::encode(exchange::snapshot(block()));
    EXPECT_THROW(web::decode(""), std::exception);
    EXPECT_THROW(web::decode(bytes.substr(0, bytes.size() - 1)), std::exception);
    EXPECT_THROW(web::decode(bytes + "extra"), std::exception);
    auto invalid = exchange::snapshot(block());
    invalid.nodes[0].parent = 0;
    EXPECT_THROW(web::decode(web::encode(invalid)), std::exception);
    invalid.nodes[0].parent = -1;
    invalid.bodies[0].faces[0].first = 7;
    EXPECT_THROW(web::decode(web::encode(invalid)), std::exception);
    EXPECT_THROW(web::sectionPlane(-1, invalid.bodies[0].shape, 0), std::exception);
    bytes[6] = 2;
    EXPECT_THROW(web::decode(bytes), std::exception);
}

TEST(WebViewer, LargeAssemblyScenario) {
    QTemporaryDir dir;
    auto fixture = bench::largeAssembly(dir.path(), 200);
    ASSERT_TRUE(fixture.problems.empty());
    assembly::PartCache cache;
    assembly::rebuild(fixture.model, cache, dir.path());
    const auto path = dir.filePath(QStringLiteral("large.blview"));
    ASSERT_TRUE(exchange::share(fixture.model, path).isEmpty());
    const auto m = read(path);
    EXPECT_EQ(m.bodies.size(), 2u);
    EXPECT_EQ(m.nodes.size(), 400u);
}
