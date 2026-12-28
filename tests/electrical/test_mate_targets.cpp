#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/Context.h"
#include "assembly/MateGeometry.h"
#include "assembly/SubAssembly.h"
#include "doc/Archive.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Export.h"
#include "kernel/Import.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace bl {
namespace {

TEST(ElectricalTargets, FiftyMatesHoldFiftyParts) {
    assembly::AssemblyModel model;
    auto base = std::make_shared<doc::PartModel>();
    auto plug = std::make_shared<doc::PartModel>();
    const QUuid socket = QUuid::createUuid();
    plug->csystems.push_back({socket, gp_Ax3(gp_Pnt(2, 0, 0), gp::DZ(), gp::DX())});
    model.components.emplace_back().part = base;
    model.components.front().fixed = true;
    for (int i = 0; i < 50; ++i) {
        const QUuid id = QUuid::createUuid();
        base->csystems.push_back({id, gp_Ax3(gp_Pnt(10 * i, 0, 0), gp::DZ(), gp::DY())});
        auto& c = model.components.emplace_back();
        c.part = plug;
        c.placement.position = gp_XYZ(10 * i, 5, 1);
        auto& refs = model.mates.emplace_back().refs;
        refs[0].kind = refs[1].kind = assembly::MateRef::Kind::Datum;
        refs[0].component = model.components.front().id;
        refs[1].component = c.id;
        refs[0].datum = {id, "frame"};
        refs[1].datum = {socket, "frame"};
    }
    assembly::solve(model);
    for (int i = 0; i < 50; ++i) {
        const auto& c = model.components[i + 1];
        EXPECT_EQ(model.mates[i].state, assembly::MateState::Ok);
        EXPECT_EQ(c.freedom, 0);
        EXPECT_LT(gp_Pnt(c.placement.position).Distance(gp_Pnt(10 * i, -2, 0)), 1e-5);
    }
}

TEST(ElectricalTargets, FrameElementsGivePlanesAxesAndAnOrigin) {
    doc::PartModel part;
    assembly::MateRef ref;
    ref.kind = assembly::MateRef::Kind::Datum;
    ref.datum.feature = QUuid::createUuid();
    part.csystems.push_back({ref.datum.feature, gp_Ax3(gp_Pnt(1, 2, 3), gp::DX(), gp::DY())});
    using Kind = assembly::solver::Primitive::Kind;
    for (const auto& [element, normal] : std::vector<std::pair<std::string, int>>{
             {"x", 1}, {"y", 2}, {"z", 0}, {"xy", 0}, {"yz", 1}, {"zx", 2}}) {
        ref.datum.element = element;
        const auto geometry = assembly::mateGeometry(ref, &part);
        ASSERT_TRUE(geometry.primitive);
        EXPECT_EQ(geometry.primitive->kind, element.size() == 1 ? Kind::Line : Kind::Plane);
        EXPECT_NEAR(geometry.primitive->direction[normal], 1., 1e-9);
    }
    ref.datum.element = "origin";
    const auto geometry = assembly::mateGeometry(ref, &part);
    ASSERT_TRUE(geometry.primitive);
    EXPECT_EQ(geometry.primitive->kind, Kind::Point);
    EXPECT_DOUBLE_EQ(geometry.primitive->point.z(), 3.);
    part.csystems.clear();
    EXPECT_FALSE(assembly::mateGeometry(ref, &part).primitive);
}

TEST(ElectricalTargets, APointOnAnImportedPartSurvivesANewShape) {
    QTemporaryDir dir;
    const auto file = dir.filePath(QStringLiteral("housing.step")).toStdWString();
    assembly::AssemblyModel model;
    model.components.emplace_back();
    auto& ref = model.mates.emplace_back().refs;
    ref[0].kind = assembly::MateRef::Kind::Origin;
    ref[1].component = model.components.front().id;
    ref[1].kind = assembly::MateRef::Kind::Datum;
    doc::PartModel part;
    for (double width : {10., 20.}) {
        ASSERT_TRUE(kernel::exportStep(BRepPrimAPI_MakeBox(width, 15, 5).Shape(), file));
        const auto imported = kernel::importStep(file);
        ASSERT_TRUE(imported.ok);
        if (part.features.empty()) {
            doc::addImport(part, imported.roots.front().shape, "Housing", "housing.step");
            auto& point = part.features.emplace_back();
            point.type = doc::FeatureType::Point;
            point.point.x = 3;
            ref[1].datum = {point.id, "point"};
        } else {
            part.features.front().import.shape = imported.roots.front().shape;
        }
        doc::rebuild(part);
        auto& c = model.components.front();
        c.part = std::make_shared<doc::PartModel>(part);
        c.placement = {};
        assembly::solve(model);
        ASSERT_EQ(model.mates.front().state, assembly::MateState::Ok);
        EXPECT_LT(gp_Pnt(3, 0, 0).Transformed(c.placement.trsf()).Distance(gp_Pnt()), 1e-5);
    }
}

int schemaOf(const QString& file) {
    return QJsonDocument::fromJson(doc::readArchiveEntry(file, QStringLiteral("manifest.json"))).object()["schema"].toInt();
}

// A program from before coordinate systems could be mated opens every assembly that has no such mate.
TEST(ElectricalTargets, OnlyFilesThatNeedItGetTheNewSchema) {
    QTemporaryDir dir;
    const auto file = dir.filePath("a.blasm");
    assembly::AssemblyModel model;
    model.mates.emplace_back().refs[0].kind = assembly::MateRef::Kind::Origin;
    ASSERT_TRUE(assembly::saveAssembly(model, file));
    EXPECT_EQ(schemaOf(file), 1);
    const doc::DatumRef frame{QUuid::createUuid(), "z"};
    const auto check = [&](assembly::MateRef& ref) {
        const auto before = ref;
        ref.kind = assembly::MateRef::Kind::Datum;
        ref.datum = frame;
        ASSERT_TRUE(assembly::saveAssembly(model, file));
        EXPECT_EQ(schemaOf(file), 2);
        const auto opened = assembly::loadAssembly(file);
        ASSERT_TRUE(opened.ok) << opened.error.toStdString();
        EXPECT_TRUE(assembly::sameInput(opened.model, model));
        ref = before;
    };
    check(model.mates.front().refs[1]);
    check(model.patterns.emplace_back().direction);
    check(model.explodedViews.emplace_back().steps.emplace_back().direction);
    ASSERT_TRUE(assembly::saveAssembly(model, file));
    EXPECT_EQ(schemaOf(file), 1);
}

TEST(ElectricalTargets, ASketchFollowsAPointInsideASubAssembly) {
    QTemporaryDir dir;
    doc::PartModel socket;
    auto& point = socket.features.emplace_back();
    point.type = doc::FeatureType::Point;
    point.name = "Pin 1";
    point.point.x = 3;
    doc::rebuild(socket);
    auto inner = std::make_shared<assembly::AssemblyModel>();
    auto& leaf = inner->components.emplace_back();
    leaf.name = "Socket";
    leaf.part = std::make_shared<doc::PartModel>(socket);
    leaf.fileId = socket.fileId;
    leaf.placement.position = gp_XYZ(0, 10, 0);
    assembly::AssemblyModel model;
    model.components.resize(2);
    auto& board = model.components[0];
    board.name = "Board";
    board.assembly = inner;
    board.fileId = inner->fileId;
    board.part = std::make_shared<doc::PartModel>(assembly::asPart(*inner));
    board.placement.position = gp_XYZ(0, 0, 7);
    auto& owner = model.components[1];
    doc::PartModel lid;
    owner.fileId = lid.fileId;
    doc::ExternalReference link;
    link.source = board.id;
    link.inside = {{leaf.id, leaf.fileId}};
    link.datum = {point.id, "point"};
    const auto why = assembly::addReference(model, owner, lid, link);
    ASSERT_TRUE(why.isEmpty()) << why.toStdString();
    EXPECT_LT(lid.sketches.front().plane.Location().Distance(gp_Pnt(3, 10, 7)), 1e-9);
    EXPECT_EQ(lid.external.front().component, "Board/Socket");
    EXPECT_EQ(assembly::geometryName(lid.external.front()), "Sketch on Pin 1");
    doc::rebuild(lid);
    const auto file = dir.filePath("lid.blpart");
    ASSERT_TRUE(doc::savePart(lid, file));
    EXPECT_EQ(schemaOf(file), 2);
    const auto opened = doc::loadPart(file);
    ASSERT_TRUE(opened.ok);
    EXPECT_EQ(assembly::geometryName(opened.model.external.front()), "Sketch on Pin 1");
    owner.part = std::make_shared<doc::PartModel>(opened.model);
    leaf.placement.position.SetX(5);
    assembly::refreshReferences(model);
    EXPECT_LT(owner.part->sketches.front().plane.Location().Distance(gp_Pnt(8, 10, 7)), 1e-9);
    leaf.suppressed = true;
    assembly::refreshReferences(model);
    EXPECT_TRUE(owner.part->external.front().failed);
}

TEST(ElectricalTargets, NestedFaceKeepsItsOccurrenceThroughSaveAndReplacement) {
    QTemporaryDir dir;
    auto part = std::make_shared<doc::PartModel>();
    auto& box = part->features.emplace_back();
    box.type = doc::FeatureType::Primitive;
    box.primitive.kind = doc::PrimitiveKind::Box;
    box.primitive.width = box.primitive.depth = box.primitive.height = 10;
    doc::rebuild(*part);
    auto inner = std::make_shared<assembly::AssemblyModel>();
    auto& leaf = inner->components.emplace_back();
    leaf.file = dir.filePath("box.blpart");
    ASSERT_TRUE(doc::savePart(*part, leaf.file));
    leaf.fixed = true;
    leaf.part = part;
    leaf.fileId = part->fileId;
    auto outer = std::make_shared<assembly::AssemblyModel>();
    auto& sub = outer->components.emplace_back();
    sub.file = dir.filePath("inside.blasm");
    ASSERT_TRUE(assembly::saveAssembly(*inner, sub.file));
    sub.fixed = true;
    sub.assembly = inner;
    sub.fileId = inner->fileId;
    sub.part = std::make_shared<doc::PartModel>(assembly::asPart(*inner));
    assembly::AssemblyModel model;
    model.components.resize(2);
    auto& top = model.components[0];
    top.file = dir.filePath("outside.blasm");
    ASSERT_TRUE(assembly::saveAssembly(*outer, top.file));
    top.fixed = true;
    top.assembly = outer;
    top.fileId = outer->fileId;
    top.part = std::make_shared<doc::PartModel>(assembly::asPart(*outer));
    auto& owner = model.components[1];
    doc::PartModel lid;
    owner.fileId = lid.fileId;
    doc::ExternalReference link;
    link.source = top.id;
    const auto& named = top.part->bodies.at(0).named;
    const auto faces = named.find(sub.id.toString(QUuid::WithoutBraces).toStdString() + "|" +
                                  leaf.id.toString(QUuid::WithoutBraces).toStdString() + "|" +
                                  doc::namingKey(box.id) + "/EndCap");
    ASSERT_EQ(faces.size(), 1u);
    link.face = kernel::referenceTo(named, faces.front());
    ASSERT_TRUE(assembly::addReference(model, owner, lid, link).isEmpty());
    ASSERT_EQ(link.inside.size(), 2u);
    doc::rebuild(lid);
    const auto file = dir.filePath("lid.blpart");
    ASSERT_TRUE(doc::savePart(lid, file));
    auto opened = doc::loadPart(file);
    ASSERT_TRUE(opened.ok);
    ASSERT_EQ(opened.model.external.front().inside, link.inside);
    owner.file = file;
    owner.fixed = true;
    owner.part = std::make_shared<doc::PartModel>(opened.model);
    const auto job = dir.filePath("job.blasm");
    ASSERT_TRUE(assembly::saveAssembly(model, job));
    auto reopened = assembly::loadAssembly(job);
    ASSERT_TRUE(reopened.ok);
    assembly::PartCache cache;
    assembly::rebuild(reopened.model, cache, dir.path(), job);
    const auto& linked = reopened.model.components.back().part;
    ASSERT_TRUE(linked);
    ASSERT_EQ(linked->external.size(), 1u);
    EXPECT_FALSE(linked->external.front().failed) << linked->external.front().status.toStdString();
    const auto original = owner.part->sketches.front().plane.Location();
    leaf.placement.position.SetZ(15);
    sub.part = std::make_shared<doc::PartModel>(assembly::asPart(*inner));
    top.part = std::make_shared<doc::PartModel>(assembly::asPart(*outer));
    assembly::refreshReferences(model);
    ASSERT_FALSE(owner.part->external.front().failed);
    const auto moved = owner.part->sketches.front().plane.Location();
    EXPECT_NEAR(moved.Z() - original.Z(), 15., 1e-6);
    const auto originalFile = top.part;
    auto replaced = std::make_shared<doc::PartModel>(*top.part);
    replaced->fileId = QUuid::createUuid();
    top.part = replaced;
    assembly::refreshReferences(model);
    EXPECT_TRUE(owner.part->external.front().failed);
    top.part = originalFile;
    assembly::refreshReferences(model);
    EXPECT_FALSE(owner.part->external.front().failed);
    sub.fileId = QUuid::createUuid();
    assembly::refreshReferences(model);
    EXPECT_TRUE(owner.part->external.front().failed);
    EXPECT_LT(owner.part->sketches.front().plane.Location().Distance(moved), 1e-6);
    sub.fileId = inner->fileId;
    assembly::refreshReferences(model);
    EXPECT_FALSE(owner.part->external.front().failed) << owner.part->external.front().status.toStdString();
    inner->components.clear();
    assembly::refreshReferences(model);
    EXPECT_TRUE(owner.part->external.front().failed);
}

} // namespace
} // namespace bl
