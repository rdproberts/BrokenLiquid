// Combine and Move/Copy Body (PLAN.md 6.7): bodies joined, cut and intersected, moved, turned and
// copied, with stable ids for the copies, equations on the distances, and saved in the part file.

#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "sketch/Geometry.h"

#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <functional>

using namespace bl;

namespace {

double volumeOf(const TopoDS_Shape& shape) {
    GProp_GProps props;
    BRepGProp::VolumeProperties(shape, props);
    return props.Mass();
}

Bnd_Box boxOf(const TopoDS_Shape& shape) {
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape, box, false, false);
    return box;
}

// Separate blocks 10 mm high on the XY plane, each its own body:
//   A: x 0..40, y 0..20 (8000 mm³)   B: x 30..60, y 0..20 (6000 mm³, overlapping A over x 30..40)
//   C: x 100..110, y 0..10 (1000 mm³, touching nothing)
struct Bodies {
    doc::PartModel m;
    QUuid a, b, c;

    Bodies() {
        a = block(QStringLiteral("A"), {0, 0}, {40, 20});
        b = block(QStringLiteral("B"), {30, 0}, {60, 20});
        c = block(QStringLiteral("C"), {100, 0}, {110, 10});
        doc::rebuild(m);
    }

    QUuid block(const QString& name, sketch::P2 from, sketch::P2 to) {
        doc::SketchFeature s;
        s.name = s.planeName = QStringLiteral("Sketch ") + name;
        s.plane = doc::standardPlane(0);
        sketch::addRectangle(s.sketch, from, to);
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        doc::Feature f;
        f.type = doc::FeatureType::Extrude;
        f.name = QStringLiteral("Extrude ") + name;
        f.body = QUuid::createUuid();
        f.extrude.sketch = s.id;
        f.extrude.depth = 10.0;
        f.extrude.merge = false;
        m.sketches.push_back(std::move(s));
        m.features.push_back(f);
        return f.body;
    }

    QUuid add(doc::FeatureType type, const std::function<void(doc::Feature&)>& set) {
        doc::Feature f;
        f.type = type;
        f.name = type == doc::FeatureType::Combine ? QStringLiteral("Combine%1").arg(++m.combineCount)
                                                   : QStringLiteral("Move%1").arg(++m.moveCount);
        set(f);
        m.features.push_back(f);
        doc::rebuild(m);
        return f.id;
    }
    const doc::Body* body(const QUuid& id) const { return m.body(id); }
    double volume(const QUuid& id) const { return body(id) ? volumeOf(body(id)->shape) : -1.0; }
    const doc::Feature& feature(const QUuid& id) const { return *m.feature(id); }
};

doc::CombineParams combineOf(doc::CombineOp op, const QUuid& target, std::vector<QUuid> tools) {
    doc::CombineParams p;
    p.op = op;
    p.target = target;
    p.tools = std::move(tools);
    return p;
}

} // namespace

TEST(Combine, StartingBodies) {
    Bodies s;
    ASSERT_EQ(s.m.bodies.size(), 3u);
    EXPECT_NEAR(s.volume(s.a), 8000.0, 1e-6);
    EXPECT_NEAR(s.volume(s.b), 6000.0, 1e-6);
    EXPECT_NEAR(s.volume(s.c), 1000.0, 1e-6);
}

TEST(Combine, AddJoinsTheBodiesIntoTheMainOne) {
    Bodies s;
    const QUuid id = s.add(doc::FeatureType::Combine,
                           [&](doc::Feature& f) { f.combine = combineOf(doc::CombineOp::Add, s.a, {s.b, s.c}); });
    // C touches neither: joined all the same, with a warning that the body is in pieces.
    ASSERT_EQ(s.feature(id).state, doc::FeatureState::Warning) << s.feature(id).message.toStdString();
    ASSERT_EQ(s.m.bodies.size(), 1u);
    EXPECT_EQ(s.m.bodies.front().id, s.a); // the main body keeps its id
    EXPECT_NEAR(s.volume(s.a), 8000.0 + 6000.0 - 2000.0 + 1000.0, 1e-6);

    s.m.feature(id)->combine.tools = {s.b};
    doc::rebuild(s.m);
    ASSERT_EQ(s.feature(id).state, doc::FeatureState::Ok) << s.feature(id).message.toStdString();
    EXPECT_NEAR(s.volume(s.a), 12000.0, 1e-6);
    EXPECT_EQ(s.m.bodies.size(), 2u);
}

TEST(Combine, SubtractUsesUpOrKeepsTheOtherBodies) {
    Bodies s;
    const QUuid id = s.add(doc::FeatureType::Combine,
                           [&](doc::Feature& f) { f.combine = combineOf(doc::CombineOp::Subtract, s.a, {s.b}); });
    ASSERT_EQ(s.feature(id).state, doc::FeatureState::Ok) << s.feature(id).message.toStdString();
    EXPECT_NEAR(s.volume(s.a), 6000.0, 1e-6);
    EXPECT_FALSE(s.body(s.b));
    EXPECT_EQ(s.m.bodies.size(), 2u);

    s.m.feature(id)->combine.keepTools = true;
    doc::rebuild(s.m);
    EXPECT_NEAR(s.volume(s.a), 6000.0, 1e-6);
    EXPECT_NEAR(s.volume(s.b), 6000.0, 1e-6);
    EXPECT_EQ(s.m.bodies.size(), 3u);

    // Several at once, one of them missing the main body: that one stays, and the feature says so.
    s.m.feature(id)->combine = combineOf(doc::CombineOp::Subtract, s.a, {s.b, s.c});
    doc::rebuild(s.m);
    ASSERT_EQ(s.feature(id).state, doc::FeatureState::Warning) << s.feature(id).message.toStdString();
    EXPECT_NEAR(s.volume(s.a), 6000.0, 1e-6);
    EXPECT_FALSE(s.body(s.b));
    EXPECT_TRUE(s.body(s.c));
    EXPECT_EQ(s.m.bodies.size(), 2u);
}

TEST(Combine, CommonKeepsWhatTheBodiesShare) {
    Bodies s;
    const QUuid id = s.add(doc::FeatureType::Combine,
                           [&](doc::Feature& f) { f.combine = combineOf(doc::CombineOp::Common, s.a, {s.b}); });
    ASSERT_EQ(s.feature(id).state, doc::FeatureState::Ok) << s.feature(id).message.toStdString();
    EXPECT_NEAR(s.volume(s.a), 2000.0, 1e-6);
    const Bnd_Box box = boxOf(s.body(s.a)->shape);
    EXPECT_NEAR(box.CornerMin().X(), 30.0, 1e-6);
    EXPECT_NEAR(box.CornerMax().X(), 40.0, 1e-6);

    // Bodies that do not touch share nothing: an error, and the bodies stay as they were.
    s.m.feature(id)->combine = combineOf(doc::CombineOp::Common, s.a, {s.c});
    doc::rebuild(s.m);
    EXPECT_EQ(s.feature(id).state, doc::FeatureState::Error);
    EXPECT_NEAR(s.volume(s.a), 8000.0, 1e-6);
    EXPECT_EQ(s.m.bodies.size(), 3u);
}

TEST(Combine, ErrorsAndWarnings) {
    Bodies s;
    const QUuid id = s.add(doc::FeatureType::Combine, [&](doc::Feature& f) { f.combine.target = s.a; });
    EXPECT_EQ(s.feature(id).state, doc::FeatureState::Error); // nothing to combine with
    s.m.feature(id)->combine = combineOf(doc::CombineOp::Add, QUuid::createUuid(), {s.b});
    doc::rebuild(s.m);
    EXPECT_EQ(s.feature(id).state, doc::FeatureState::Error); // the main body is gone
    // A body that is gone is skipped with a warning; the others are used.
    s.m.feature(id)->combine = combineOf(doc::CombineOp::Add, s.a, {s.b, QUuid::createUuid()});
    doc::rebuild(s.m);
    EXPECT_EQ(s.feature(id).state, doc::FeatureState::Warning);
    EXPECT_NEAR(s.volume(s.a), 12000.0, 1e-6);
    // Cutting a body out of itself is ignored, not an error of its own.
    s.m.feature(id)->combine = combineOf(doc::CombineOp::Subtract, s.a, {s.a, s.b});
    doc::rebuild(s.m);
    EXPECT_EQ(s.feature(id).state, doc::FeatureState::Ok) << s.feature(id).message.toStdString();
    EXPECT_NEAR(s.volume(s.a), 6000.0, 1e-6);
}

TEST(MoveBody, MovesAndTurnsInPlace) {
    Bodies s;
    const QUuid id = s.add(doc::FeatureType::Move, [&](doc::Feature& f) {
        f.move.bodies = {s.a};
        f.move.dz = 5.0;
    });
    ASSERT_EQ(s.feature(id).state, doc::FeatureState::Ok) << s.feature(id).message.toStdString();
    ASSERT_EQ(s.m.bodies.size(), 3u);
    Bnd_Box box = boxOf(s.body(s.a)->shape);
    EXPECT_NEAR(box.CornerMin().Z(), 5.0, 1e-6);
    EXPECT_NEAR(box.CornerMax().Z(), 15.0, 1e-6);
    EXPECT_NEAR(s.volume(s.a), 8000.0, 1e-6);

    // A quarter turn about Z, then 40 along X: x 0..40, y 0..20 becomes x 20..40, y 0..40.
    s.m.feature(id)->move.dz = 0.0;
    s.m.feature(id)->move.angle = 90.0;
    s.m.feature(id)->move.dx = 40.0;
    doc::rebuild(s.m);
    ASSERT_EQ(s.feature(id).state, doc::FeatureState::Ok) << s.feature(id).message.toStdString();
    box = boxOf(s.body(s.a)->shape);
    EXPECT_NEAR(box.CornerMin().X(), 20.0, 1e-6);
    EXPECT_NEAR(box.CornerMax().X(), 40.0, 1e-6);
    EXPECT_NEAR(box.CornerMin().Y(), 0.0, 1e-6);
    EXPECT_NEAR(box.CornerMax().Y(), 40.0, 1e-6);

    // Nothing to move, or nothing that moves.
    s.m.feature(id)->move = {};
    doc::rebuild(s.m);
    EXPECT_EQ(s.feature(id).state, doc::FeatureState::Error);
    s.m.feature(id)->move.bodies = {s.a};
    doc::rebuild(s.m);
    EXPECT_EQ(s.feature(id).state, doc::FeatureState::Warning);
}

TEST(MoveBody, CopiesKeepTheirIdsAndCanBeCombined) {
    Bodies s;
    const QUuid move = s.add(doc::FeatureType::Move, [&](doc::Feature& f) {
        f.move.bodies = {s.a, s.c};
        f.move.copy = true;
        f.move.dy = 50.0;
    });
    ASSERT_EQ(s.feature(move).state, doc::FeatureState::Ok) << s.feature(move).message.toStdString();
    ASSERT_EQ(s.m.bodies.size(), 5u);
    const QUuid copyA = QUuid::createUuidV5(move, s.a.toString());
    const QUuid copyC = QUuid::createUuidV5(move, s.c.toString());
    ASSERT_TRUE(s.body(copyA));
    ASSERT_TRUE(s.body(copyC));
    EXPECT_NEAR(s.volume(copyA), 8000.0, 1e-6);
    EXPECT_NEAR(boxOf(s.body(copyA)->shape).CornerMin().Y(), 50.0, 1e-6);
    EXPECT_NEAR(boxOf(s.body(s.a)->shape).CornerMin().Y(), 0.0, 1e-6); // the original stays

    // A later feature keeps finding the copy after the copy moves.
    const QUuid combine = s.add(doc::FeatureType::Combine,
                                [&](doc::Feature& f) { f.combine = combineOf(doc::CombineOp::Add, copyA, {s.b}); });
    // 30 mm apart: joined, but in two pieces, and the feature says so.
    EXPECT_EQ(s.feature(combine).state, doc::FeatureState::Warning);
    EXPECT_NEAR(s.volume(copyA), 8000.0 + 6000.0, 1e-6);
    s.m.feature(move)->move.dy = 10.0; // now the copy overlaps B over x 30..40, y 10..20
    doc::rebuild(s.m);
    ASSERT_EQ(s.feature(combine).state, doc::FeatureState::Ok) << s.feature(combine).message.toStdString();
    ASSERT_TRUE(s.body(copyA));
    EXPECT_NEAR(s.volume(copyA), 8000.0 + 6000.0 - 10.0 * 10.0 * 10.0, 1e-6);
}

TEST(MoveBody, AboutAReferenceAxisAndDrivenByEquations) {
    Bodies s;
    // An axis along Z through (40, 0): where the planes x = 40 and y = 0 cross. Half a turn about
    // it puts A at x 40..80, y -20..0.
    doc::Feature plane;
    plane.type = doc::FeatureType::Plane;
    plane.name = QStringLiteral("Plane1");
    plane.plane.base = doc::PlaneRef{2, {}, std::nullopt}; // the YZ plane
    plane.plane.distance = 40.0;
    s.m.features.push_back(plane);
    doc::Feature axis;
    axis.type = doc::FeatureType::Axis;
    axis.name = QStringLiteral("Axis1");
    axis.axis.kind = doc::AxisKind::TwoPlanes;
    axis.axis.plane1.feature = plane.id;
    axis.axis.plane2 = doc::PlaneRef{1, {}, std::nullopt}; // Top: the XZ plane
    s.m.features.push_back(axis);
    doc::rebuild(s.m);
    ASSERT_EQ(s.feature(axis.id).state, doc::FeatureState::Ok) << s.feature(axis.id).message.toStdString();

    const QUuid id = s.add(doc::FeatureType::Move, [&](doc::Feature& f) {
        f.move.bodies = {s.a};
        f.move.axis.feature = axis.id;
        f.move.angle = 180.0;
    });
    ASSERT_EQ(s.feature(id).state, doc::FeatureState::Ok) << s.feature(id).message.toStdString();

    doc::Equation turn;
    turn.target = QStringLiteral("Move1.Angle");
    turn.expression = QStringLiteral("90deg");
    s.m.equations.push_back(turn);
    doc::Equation up;
    up.target = QStringLiteral("Move1.DZ");
    up.expression = QStringLiteral("2.5cm");
    s.m.equations.push_back(up);
    doc::rebuild(s.m);
    for (const doc::Equation& eq : s.m.equations) {
        EXPECT_TRUE(eq.error.isEmpty()) << eq.target.toStdString() << ": " << eq.error.toStdString();
    }
    EXPECT_DOUBLE_EQ(s.feature(id).move.angle, 90.0);
    EXPECT_DOUBLE_EQ(s.feature(id).move.dz, 25.0);
    // A quarter turn about (40, 0), then 25 up: x 0..40, y 0..20 becomes x 20..40, y -40..0.
    const Bnd_Box box = boxOf(s.body(s.a)->shape);
    EXPECT_NEAR(box.CornerMin().X(), 20.0, 1e-6);
    EXPECT_NEAR(box.CornerMax().X(), 40.0, 1e-6);
    EXPECT_NEAR(box.CornerMin().Y(), -40.0, 1e-6);
    EXPECT_NEAR(box.CornerMax().Y(), 0.0, 1e-6);
    EXPECT_NEAR(box.CornerMin().Z(), 25.0, 1e-6);
}

TEST(MoveBody, SavedAndLoaded) {
    Bodies s;
    const QUuid move = s.add(doc::FeatureType::Move, [&](doc::Feature& f) {
        f.move.bodies = {s.a, s.b};
        f.move.dx = 1.5;
        f.move.dy = -2.0;
        f.move.dz = 3.25;
        f.move.axis.standard = 0;
        f.move.angle = 30.0;
        f.move.copy = true;
    });
    const QUuid combine = s.add(doc::FeatureType::Combine, [&](doc::Feature& f) {
        f.combine = combineOf(doc::CombineOp::Subtract, s.a, {s.c});
        f.combine.keepTools = true;
    });
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString path = QDir(dir.path()).filePath(QStringLiteral("bodies.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(s.m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_EQ(loaded.model.combineCount, s.m.combineCount);
    EXPECT_EQ(loaded.model.moveCount, s.m.moveCount);
    const doc::Feature* m = loaded.model.feature(move);
    const doc::Feature* c = loaded.model.feature(combine);
    ASSERT_TRUE(m && c);
    EXPECT_EQ(m->type, doc::FeatureType::Move);
    EXPECT_TRUE(m->move == s.feature(move).move);
    EXPECT_EQ(c->type, doc::FeatureType::Combine);
    EXPECT_TRUE(c->combine == s.feature(combine).combine);
    doc::rebuild(loaded.model);
    EXPECT_EQ(loaded.model.bodies.size(), s.m.bodies.size());
}
