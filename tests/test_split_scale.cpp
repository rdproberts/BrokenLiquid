#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"

#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

using namespace bl;

namespace {

using Type = doc::FeatureType;

struct Block {
    doc::PartModel m;
    QUuid id;

    Block() {
        auto& f = m.features.emplace_back();
        f.type = Type::Primitive;
        f.name = QStringLiteral("Block");
        f.body = id = QUuid::createUuid();
        doc::rebuild(m);
    }

    QUuid line(double x = 5) {
        auto& sk = m.sketches.emplace_back();
        sk.sketch.addLine(x, -25, x, 25);
        auto& entry = m.features.emplace_back();
        entry.type = Type::Sketch;
        entry.id = sk.id;
        return sk.id;
    }

    doc::SplitParams& cut(Type kind = Type::SplitBody) {
        auto& f = m.features.emplace_back();
        f.type = kind;
        f.split.plane.standard = 2;
        if (kind == Type::SplitBody) {
            f.split.bodies = {id};
        } else {
            const auto& body = m.bodies.front().named;
            f.split.faces = {kernel::referenceTo(body, body.find(doc::namingKey(m.features.front().id) +
                                                                "/EndCap").at(0))};
        }
        return f.split;
    }

    doc::ScaleParams& scale() {
        auto& f = m.features.emplace_back();
        f.type = Type::Scale;
        f.name = QStringLiteral("Scale1");
        f.scale.bodies = {id};
        return f.scale;
    }
};

void checkBody(const doc::Body& body, double volume, int faces = 6) {
    const auto stats = kernel::computeStats(body.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_EQ(stats.solids, 1);
    EXPECT_EQ(stats.faces, faces);
    EXPECT_NEAR(stats.volume, volume, 1e-4);
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        EXPECT_FALSE(body.named.namesOf(it.Current()).empty());
    }
}

} // namespace

TEST(SplitScale, BenchmarkBlockRebuildsFromScratch) {
    auto m = bench::splitScaleBlock();
    doc::rebuild(m);
    EXPECT_TRUE(bench::allBuilt(m));
    ASSERT_EQ(m.bodies.size(), 2u);
    for (const auto& body : m.bodies) {
        checkBody(body, 18000, 7);
    }
}

TEST(SplitScale, PlaneAndKeptPiece) {
    Block b;
    auto& p = b.cut();
    doc::rebuild(b.m);
    ASSERT_EQ(b.m.bodies.size(), 2u);
    for (const auto& piece : b.m.bodies) {
        checkBody(piece, 12000);
        EXPECT_TRUE(piece.name.startsWith(QStringLiteral("Block-")));
    }
    for (const auto& [face, name] : b.m.bodies.front().named.faces) {
        EXPECT_TRUE(b.m.bodies.back().named.namesOf(face).empty());
    }
    const auto id = b.m.bodies.back().id;
    p.keep = {2};
    doc::rebuild(b.m);
    ASSERT_EQ(b.m.bodies.size(), 1u);
    EXPECT_EQ(b.m.bodies.front().id, id);
    EXPECT_NEAR(kernel::computeStats(b.m.bodies.front().shape).bbox[0], 0, 1e-5);
}

TEST(SplitScale, FlatFaceAndSketchCutThroughBothWays) {
    Block b;
    auto& other = b.m.features.emplace_back();
    other.type = Type::Primitive;
    other.body = QUuid::createUuid();
    other.primitive.merge = false;
    other.primitive.x = 60;
    other.primitive.height = 5;
    doc::rebuild(b.m);
    ASSERT_EQ(b.m.bodies.size(), 2u);
    const auto& support = b.m.bodies.back().named;
    const auto ref = kernel::referenceTo(support, support.find(doc::namingKey(other.id) + "/EndCap").at(0));
    b.cut().plane.face = ref;
    doc::rebuild(b.m);
    ASSERT_EQ(b.m.bodies.size(), 3u);
    checkBody(b.m.bodies[0], 6000);
    checkBody(b.m.bodies[1], 18000);
    checkBody(b.m.bodies[2], 6000);

    Block c;
    const auto sketch = c.line();
    c.m.sketches.front().plane.SetLocation(gp_Pnt(0, 0, 10));
    c.cut().sketch = sketch;
    doc::rebuild(c.m);
    ASSERT_EQ(c.m.bodies.size(), 2u);
    checkBody(c.m.bodies[0], 15000);
    checkBody(c.m.bodies[1], 9000);
}

TEST(SplitScale, CylinderSeamLeavesDistinctFaces) {
    Block b;
    b.m.features.front().primitive.kind = doc::PrimitiveKind::Cylinder;
    b.cut();
    doc::rebuild(b.m);
    ASSERT_EQ(b.m.bodies.size(), 2u);
    for (const auto& piece : b.m.bodies) {
        const auto& shape = piece.named;
        for (const auto& [face, name] : shape.faces) {
            const auto ref = kernel::referenceTo(shape, face);
            const auto found = kernel::resolve({&b.m.bodies[0].named, &b.m.bodies[1].named}, ref);
            EXPECT_EQ(found.status, kernel::RefStatus::Exact) << name;
            EXPECT_TRUE(found.face.IsSame(face));
        }
    }
}

TEST(SplitScale, FaceProjectionAndPlaneLeaveOneSolid) {
    for (bool project : {false, true}) {
        Block b;
        const auto sketch = project ? b.line() : QUuid{};
        b.cut(Type::SplitFace).sketch = sketch;
        doc::rebuild(b.m);
        ASSERT_EQ(b.m.features.back().state, doc::FeatureState::Ok);
        ASSERT_EQ(b.m.bodies.size(), 1u);
        checkBody(b.m.bodies.front(), 24000, 7);
    }
}

TEST(SplitScale, FilletOnSplitEdgeSurvivesResize) {
    Block b;
    b.cut(Type::SplitFace);
    doc::rebuild(b.m);
    const auto& body = b.m.bodies.front().named;
    auto& round = b.m.features.emplace_back();
    round.type = Type::Fillet;
    round.fillet.radius = 1;
    // Round the right half of the top front edge, divided by the new boundary.
    for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const auto ref = kernel::edgeReferenceTo(body, TopoDS::Edge(it.Current()));
        if (ref.signature.middle.IsEqual(gp_Pnt(10, -15, 20), 1e-5)) {
            EXPECT_NE(ref.name().find("/Region"), std::string::npos);
            round.fillet.edges.push_back(ref);
            break;
        }
    }
    ASSERT_EQ(round.fillet.edges.size(), 1u);
    for (double width : {40.0, 60.0}) {
        b.m.features.front().primitive.width = width;
        doc::rebuild(b.m);
        ASSERT_EQ(round.state, doc::FeatureState::Ok) << round.message.toStdString();
        const auto& named = b.m.bodies.front().named;
        const auto blend = named.find(doc::namingKey(round.id) + "/Blend(" + round.fillet.edges[0].name() + ")");
        ASSERT_FALSE(blend.empty());
        EXPECT_GT(kernel::signatureOf(blend.front()).centroid.X(), 0);
    }
}

TEST(SplitScale, FactorsAndCentres) {
    for (bool uniform : {false, true}) {
        for (int which : {0, 1, 2}) {
            Block b;
            const auto before = b.m.bodies.front().named;
            auto& s = b.scale();
            s.uniform = uniform;
            s.x = 2;
            s.y = 0.5;
            s.z = 3;
            s.aboutMass = which == 2;
            if (which == 0) {
                s.point.kind = doc::PointKind::Reference; // the panel's origin option
            }
            if (which == 1) {
                s.point.x = 10;
                s.point.y = 4;
                s.point.z = 5;
            }
            doc::rebuild(b.m);
            const auto& body = b.m.bodies.front();
            const double y = uniform ? 2 : 0.5, z = uniform ? 2 : 3;
            checkBody(body, 24000 * 2 * y * z);
            const auto stats = kernel::computeStats(body.shape);
            const double dz = (which == 2 ? 10 : s.point.z) * (1 - z);
            const double dy = s.point.y * (1 - y);
            const double bounds[] = {-40 - s.point.x, -15 * y + dy, dz, 40 - s.point.x, 15 * y + dy, 20 * z + dz};
            for (int i = 0; i < 6; ++i) {
                EXPECT_NEAR(stats.bbox[i], bounds[i], 1e-5);
            }
            for (const auto& [face, name] : before.faces) {
                const auto scaled = body.named.find(name);
                ASSERT_EQ(scaled.size(), 1u);
                const auto plane = kernel::planeOfFace(scaled.front());
                ASSERT_TRUE(plane);
                EXPECT_TRUE(plane->Axis().Direction().IsEqual(kernel::planeOfFace(face)->Axis().Direction(), 1e-7));
            }
        }
    }
}

TEST(SplitScale, MissAndInvalidFactorsChangeNothing) {
    Block b;
    const auto sketch = b.line(100);
    b.cut().sketch = sketch;
    doc::rebuild(b.m);
    EXPECT_EQ(b.m.features.back().state, doc::FeatureState::Error);
    b.m.features.pop_back();
    auto& scale = b.scale();
    for (double bad : {-1.0, 0.0}) {
        scale.x = bad;
        doc::rebuild(b.m);
        EXPECT_EQ(b.m.features.back().state, doc::FeatureState::Error);
        checkBody(b.m.bodies.front(), 24000);
    }
}

TEST(SplitScale, SaveOpenEditAndUndo) {
    Block b;
    b.scale().x = 2;
    b.cut(Type::SplitFace).plane.standard = 1;
    b.cut().keep = {1};
    doc::rebuild(b.m);
    QTemporaryDir dir;
    const auto file = dir.filePath(QStringLiteral("split.blpart"));
    QString why;
    ASSERT_TRUE(doc::savePart(b.m, file, &why));
    auto loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok);
    doc::Document d(doc::DocumentType::Part, file, std::move(loaded.model));
    ASSERT_EQ(d.model().bodies.size(), 1u);
    checkBody(d.model().bodies.front(), 96000, 7);
    ASSERT_TRUE(d.transact(QStringLiteral("Resize"), [&](doc::PartModel& m) {
        return doc::setModelValue(m, QStringLiteral("Scale1.Factor"), QStringLiteral("1"), &why);
    }));
    checkBody(d.model().bodies.front(), 12000, 7);
    d.undo();
    checkBody(d.model().bodies.front(), 96000, 7);
}
