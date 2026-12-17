#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Operations.h"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bl;

namespace {

using Kind = doc::SurfaceKind;
using Type = doc::FeatureType;
constexpr double pi = std::numbers::pi;

QUuid line(doc::PartModel& m, double z = 0, bool path = false) {
    auto& sk = m.sketches.emplace_back();
    if (path) {
        sk.plane = gp_Ax3(gp_Pnt(), gp_Dir(0, -1, 0), gp_Dir(1, 0, 0));
        sk.sketch.addLine(5, 0, 5, 7);
    } else {
        sk.plane.SetLocation(gp_Pnt(0, 0, z));
        sk.sketch.addLine(5, 0, 5, 10);
    }
    auto& entry = m.features.emplace_back();
    entry.type = Type::Sketch;
    entry.id = sk.id;
    return sk.id;
}

doc::SurfaceParams& surface(doc::PartModel& m, Kind kind, std::vector<QUuid> ids = {}) {
    auto& f = m.features.emplace_back();
    f.type = Type::Surface;
    f.surface.kind = kind;
    f.surface.sketches = std::move(ids);
    return f.surface;
}

void check(doc::PartModel& m, double area, int edges) {
    doc::rebuild(m);
    ASSERT_TRUE(bench::allBuilt(m)) << m.features.back().message.toStdString();
    ASSERT_FALSE(m.bodies.empty());
    const auto& body = m.bodies.back();
    EXPECT_TRUE(body.isSurface());
    const auto stats = kernel::computeStats(body.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_EQ(stats.edges, edges);
    EXPECT_NEAR(stats.area, area, 1e-4);
    EXPECT_EQ(stats.volume, 0);
    EXPECT_EQ(kernel::massProperties(body.shape, 7.8).mass, 0);
    EXPECT_EQ(body.named.faces.size(), static_cast<size_t>(stats.faces));
}

} // namespace

TEST(Surfaces, BenchmarkModel) {
    auto m = bench::surfaceSheets();
    doc::rebuild(m);
    EXPECT_TRUE(bench::allBuilt(m)) << m.features.back().message.toStdString();
    ASSERT_EQ(m.bodies.size(), 9u);
    for (const auto& b : m.bodies) {
        EXPECT_TRUE(b.isSurface());
    }
}

TEST(Surfaces, PlanarRegionWithHoleAndExchange) {
    doc::PartModel m;
    const auto id = line(m, 15);
    auto& sk = m.sketches.front().sketch;
    sk = {};
    sketch::addRectangle(sk, {-10, -5}, {10, 5});
    sk.addCircle(0, 0, 2);
    surface(m, Kind::Planar, {id});
    check(m, 200 - 4 * pi, 5);
    EXPECT_TRUE(doc::exportBodiesOf(m, true).empty());
    const auto bodies = doc::exportBodiesOf(m, false);
    ASSERT_EQ(bodies.size(), 1u);
    QTemporaryDir folder;
    const auto path = folder.filePath(QStringLiteral("sheet.step")).toStdWString();
    ASSERT_TRUE(kernel::exportBodies(bodies, path, kernel::ExportFormat::Step).ok);
    const auto file = kernel::importStep(path);
    ASSERT_TRUE(file.ok) << file.error;
    ASSERT_EQ(file.roots.size(), 1u);
    EXPECT_TRUE(kernel::isSurface(file.roots[0].shape));
    EXPECT_NEAR(kernel::computeStats(file.roots[0].shape).area, 200 - 4 * pi, 1e-4);
    const auto iges = folder.filePath(QStringLiteral("sheet.igs")).toStdWString();
    ASSERT_TRUE(kernel::exportBodies(bodies, iges, kernel::ExportFormat::Iges).ok);
    const auto back = kernel::importIges(iges);
    ASSERT_TRUE(back.ok) << back.error;
    ASSERT_EQ(back.roots.size(), 1u);
    EXPECT_NEAR(kernel::computeStats(back.roots[0].shape).area, 200 - 4 * pi, 1e-3);
    for (auto format : {kernel::ExportFormat::Stl, kernel::ExportFormat::Obj, kernel::ExportFormat::ThreeMf}) {
        EXPECT_FALSE(kernel::exportBodies(bodies, folder.filePath(QStringLiteral("mesh")).toStdWString(), format).ok);
    }
}

TEST(Surfaces, MixedImportAndMass) {
    BRep_Builder builder;
    TopoDS_Compound group;
    builder.MakeCompound(group);
    builder.Add(group, BRepPrimAPI_MakeBox(2, 3, 4).Shape());
    builder.Add(group, BRepBuilderAPI_MakeFace(gp_Pln(gp_Pnt(0, 0, 9), gp_Dir(0, 0, 1)), 0, 5, 0, 6).Face());
    auto props = kernel::massProperties(group, 1);
    EXPECT_NEAR(props.volume, 24, 1e-6);
    EXPECT_NEAR(props.area, 82, 1e-6);
    EXPECT_NEAR(props.mass, 0.024, 1e-6);
    kernel::ImportResult file;
    file.roots.emplace_back().shape = group;
    doc::PartModel m;
    ASSERT_EQ(doc::addImported(m, file, QStringLiteral("test.step")), 2);
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 2u);
    EXPECT_FALSE(m.bodies.front().isSurface());
    EXPECT_TRUE(m.bodies.back().isSurface());
    EXPECT_EQ(doc::exportBodiesOf(m, true).size(), 1u);
}

TEST(Surfaces, OpenProfiles) {
    for (auto kind : {Kind::Extruded, Kind::Revolved, Kind::Swept, Kind::Lofted}) {
        doc::PartModel m;
        const auto id = line(m);
        auto& p = surface(m, kind, kind == Kind::Swept || kind == Kind::Lofted
                                     ? std::vector{id, line(m, 7, kind == Kind::Swept)}
                                     : std::vector{id});
        p.length = 5;
        p.back = 2;
        p.axis = doc::standardAxis(1);
        check(m, kind == Kind::Revolved ? 100 * pi : 70, kind == Kind::Revolved ? 3 : 4);
    }
}

TEST(Surfaces, CurvedOffsetAndZeroCopy) {
    doc::PartModel m;
    const auto id = line(m);
    surface(m, Kind::Revolved, {id}).axis = doc::standardAxis(1);
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto& source = m.bodies.front().named;
    auto& offset = surface(m, Kind::Offset);
    offset.faces.push_back(kernel::referenceTo(source, source.faces.front().first));
    offset.length = 0;
    check(m, 100 * pi, 3);
    ASSERT_EQ(m.bodies.size(), 2u);
    EXPECT_FALSE(m.bodies.front().named.faces.front().first.IsSame(m.bodies.back().named.faces.front().first));
    offset.length = 2;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 2u);
    const double area = kernel::computeStats(m.bodies.back().shape).area;
    EXPECT_NEAR(std::abs(area - 100 * pi), 40 * pi, 1e-3);
    offset.reverse = true;
    check(m, 200 * pi - area, 3);
}

TEST(Surfaces, EdgeLoopRulingsAndEndFace) {
    doc::PartModel m;
    const auto id = line(m);
    auto& base = m.features.emplace_back();
    base.type = Type::Primitive;
    base.primitive.width = base.primitive.depth = 30;
    base.primitive.height = 8;
    doc::rebuild(m);
    const auto& source = m.bodies.front().named;
    const auto face = source.find(doc::namingKey(base.id) + "/EndCap").at(0);
    const auto ref = kernel::referenceTo(source, face);
    std::vector<kernel::EdgeRef> edges;
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        edges.push_back(kernel::edgeReferenceTo(source, TopoDS::Edge(it.Current())));
    }
    surface(m, Kind::Planar).edges = edges;
    check(m, 900, 4);
    for (auto mode : {doc::Ruling::Direction, doc::Ruling::Normal, doc::Ruling::Tangent}) {
        auto& p = surface(m, Kind::Ruled);
        p.length = 5;
        p.ruling = mode;
        p.edges = {edges.front()};
        p.faces = {ref};
        check(m, 150, 4);
    }
    surface(m, Kind::Extruded, {id}).faces = {ref};
    check(m, 80, 4);
}

TEST(Surfaces, ClosedProfileHasNamedFreeRims) {
    doc::PartModel m;
    const auto id = line(m);
    auto& sk = m.sketches.front().sketch;
    sk = {};
    sketch::addRectangle(sk, {0, 0}, {20, 10});
    surface(m, Kind::Extruded, {id}).length = 10;
    check(m, 600, 12);
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto& source = m.bodies.front().named;
    std::vector<kernel::EdgeRef> top;
    for (TopExp_Explorer it(source.shape, TopAbs_EDGE); it.More(); it.Next()) {
        auto ref = kernel::edgeReferenceTo(source, TopoDS::Edge(it.Current()));
        if (std::abs(ref.signature.middle.Z() - 10) < 1e-6 && std::abs(ref.signature.length - 20) < 1e-6) {
            ASSERT_FALSE(ref.name().empty());
            top.push_back(ref);
        }
    }
    ASSERT_EQ(top.size(), 2u);
    surface(m, Kind::Lofted).edges = top;
    check(m, 200, 4);
    m.features[1].surface.length = 18;
    check(m, 200, 4);
    EXPECT_NEAR(kernel::computeStats(m.bodies.back().shape).bbox[2], 18, 1e-5);
}

TEST(Surfaces, NamedSideSurvivesEditSaveAndUndo) {
    doc::PartModel m;
    const auto id = line(m);
    m.sketches.front().sketch.addLine(5, 10, 15, 10);
    surface(m, Kind::Extruded, {id}).length = 6;
    check(m, 120, 7);
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto& body = m.bodies.front().named;
    ASSERT_EQ(body.faces.size(), 2u);
    EXPECT_NE(body.faces.front().second, body.faces.back().second);
    const auto ref = kernel::referenceTo(body, body.faces.front().first);
    auto& p = surface(m, Kind::Offset);
    p.faces = {ref};
    p.length = 0;
    doc::rebuild(m);
    QTemporaryDir dir;
    const auto file = dir.filePath(QStringLiteral("surface.blpart"));
    ASSERT_TRUE(doc::savePart(m, file));
    auto opened = doc::loadPart(file);
    ASSERT_TRUE(opened.ok);
    doc::Document d(doc::DocumentType::Part, file, std::move(opened.model));
    ASSERT_TRUE(d.transact(QStringLiteral("Depth"), [](doc::PartModel& next) {
        next.features[1].surface.length = 12;
        return true;
    }));
    ASSERT_TRUE(bench::allBuilt(d.model()));
    ASSERT_EQ(d.model().bodies.size(), 2u);
    EXPECT_NEAR(kernel::computeStats(d.model().bodies.back().shape).area, 120, 1e-5);
    d.undo();
    EXPECT_NEAR(kernel::computeStats(d.model().bodies.back().shape).area, 60, 1e-5);
}

TEST(Surfaces, KeptOutOfSolidOperations) {
    doc::PartModel m;
    const auto id = line(m);
    surface(m, Kind::Extruded, {id});
    auto& solid = m.features.emplace_back();
    solid.type = Type::Primitive;
    solid.primitive.width = solid.primitive.depth = 30;
    solid.primitive.height = 10;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 2u);
    const auto& shape = m.bodies.back().named;
    auto& round = m.features.emplace_back();
    round.type = Type::Fillet;
    round.fillet.radius = 1;
    round.fillet.edges.push_back(kernel::edgeReferenceTo(shape, TopoDS::Edge(TopExp_Explorer(shape.shape, TopAbs_EDGE).Current())));
    doc::rebuild(m);
    ASSERT_TRUE(bench::allBuilt(m));
    EXPECT_EQ(doc::exportBodiesOf(m, true).size(), 1u);
    auto& join = m.features.emplace_back();
    join.type = Type::Combine;
    join.combine.target = m.bodies.back().id;
    join.combine.tools = {m.bodies.front().id};
    doc::rebuild(m);
    EXPECT_EQ(join.state, doc::FeatureState::Error);
    EXPECT_TRUE(join.message.contains(QStringLiteral("solid")));
    ASSERT_EQ(m.bodies.size(), 2u);
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).area, 100, 1e-6);
}
