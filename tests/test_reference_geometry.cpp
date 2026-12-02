// Reference axes and points (PLAN.md 6.7): built from picked edges and faces, planes and points,
// found again after the model changes, used by patterns, saved and driven by equations.

#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "sketch/Geometry.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <cmath>
#include <functional>
#include <numbers>

using namespace bl;

constexpr double kPi = std::numbers::pi;

namespace {

// A 40 x 20 x 10 block (x 0..40, y 0..20, z 0..10) with a hole of radius 3 at (10, 10).
struct Block {
    doc::PartModel m;
    QUuid sketch;

    Block() {
        doc::SketchFeature s;
        s.name = s.planeName = QStringLiteral("Sketch1");
        s.plane = doc::standardPlane(0);
        const auto lines = sketch::addRectangle(s.sketch, {0, 0}, {40, 20});
        s.sketch.addRelation(sketch::ConstraintType::Coincident, {s.sketch.curve(lines[0])->p1, s.sketch.origin()});
        s.sketch.addDimension(sketch::ConstraintType::Distance, {lines[0]}, 40.0); // D1
        s.sketch.addCircle(10, 10, 3);
        sketch = s.id;
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        m.sketches.push_back(std::move(s));
        doc::Feature f;
        f.type = doc::FeatureType::Extrude;
        f.name = QStringLiteral("Extrude1");
        f.body = QUuid::createUuid();
        f.extrude.sketch = sketch;
        f.extrude.depth = 10.0;
        m.features.push_back(f);
        doc::rebuild(m);
    }

    const kernel::NamedShape& named() const { return m.bodies.front().named; }

    TopoDS_Face face(const std::function<bool(const BRepAdaptor_Surface&)>& want) const {
        for (TopExp_Explorer it(named().shape, TopAbs_FACE); it.More(); it.Next()) {
            if (want(BRepAdaptor_Surface(TopoDS::Face(it.Current())))) {
                return TopoDS::Face(it.Current());
            }
        }
        return {};
    }
    TopoDS_Edge edge(const std::function<bool(const BRepAdaptor_Curve&)>& want) const {
        for (TopExp_Explorer it(named().shape, TopAbs_EDGE); it.More(); it.Next()) {
            if (want(BRepAdaptor_Curve(TopoDS::Edge(it.Current())))) {
                return TopoDS::Edge(it.Current());
            }
        }
        return {};
    }
    // The round edge of the hole at height z.
    TopoDS_Edge holeEdge(double z) const {
        return edge([z](const BRepAdaptor_Curve& c) {
            return c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Location().Z() - z) < 1e-6;
        });
    }
    // The bottom front edge (y = 0, z = 0) along X.
    TopoDS_Edge bottomFront() const {
        return edge([](const BRepAdaptor_Curve& c) {
            if (c.GetType() != GeomAbs_Line) {
                return false;
            }
            const gp_Pnt mid = c.Value((c.FirstParameter() + c.LastParameter()) / 2);
            return std::abs(mid.Y()) < 1e-6 && std::abs(mid.Z()) < 1e-6;
        });
    }

    QUuid add(doc::FeatureType type, const std::function<void(doc::Feature&)>& set) {
        doc::Feature f;
        f.type = type;
        f.name = type == doc::FeatureType::Axis ? QStringLiteral("Axis%1").arg(++m.axisCount)
                                                : QStringLiteral("Point%1").arg(++m.pointCount);
        set(f);
        m.features.push_back(f);
        doc::rebuild(m);
        return f.id;
    }
    const doc::BuiltAxis* axis(const QUuid& id) const {
        for (const doc::BuiltAxis& a : m.axes) {
            if (a.id == id) {
                return &a;
            }
        }
        return nullptr;
    }
    const doc::BuiltPoint* point(const QUuid& id) const {
        for (const doc::BuiltPoint& p : m.points) {
            if (p.id == id) {
                return &p;
            }
        }
        return nullptr;
    }
    const doc::Feature& feature(const QUuid& id) const { return *m.feature(id); }
};

// Distance from `p` to the line of `axis`.
double offLine(const gp_Ax1& axis, const gp_Pnt& p) {
    const gp_Vec v(axis.Location(), p);
    return v.Crossed(gp_Vec(axis.Direction())).Magnitude();
}

} // namespace

TEST(ReferenceAxis, FromAFaceAnEdgeAndADefaultAxis) {
    Block b;
    ASSERT_EQ(b.m.bodies.size(), 1u);
    const TopoDS_Face bore = b.face([](const BRepAdaptor_Surface& s) { return s.GetType() == GeomAbs_Cylinder; });
    ASSERT_FALSE(bore.IsNull());
    const QUuid fromFace = b.add(doc::FeatureType::Axis, [&](doc::Feature& f) {
        f.axis.ref.face = kernel::referenceTo(b.named(), bore);
    });
    ASSERT_EQ(b.feature(fromFace).state, doc::FeatureState::Ok) << b.feature(fromFace).message.toStdString();
    const doc::BuiltAxis* a = b.axis(fromFace);
    ASSERT_TRUE(a);
    EXPECT_NEAR(std::abs(a->axis.Direction().Z()), 1.0, 1e-9);
    EXPECT_NEAR(offLine(a->axis, gp_Pnt(10, 10, 0)), 0.0, 1e-9);

    const QUuid fromEdge = b.add(doc::FeatureType::Axis, [&](doc::Feature& f) {
        f.axis.ref.edge = kernel::edgeReferenceTo(b.named(), b.bottomFront());
    });
    const doc::BuiltAxis* e = b.axis(fromEdge);
    ASSERT_TRUE(e) << b.feature(fromEdge).message.toStdString();
    EXPECT_NEAR(std::abs(e->axis.Direction().X()), 1.0, 1e-9);
    EXPECT_NEAR(offLine(e->axis, gp_Pnt(0, 0, 0)), 0.0, 1e-9);

    const QUuid standard = b.add(doc::FeatureType::Axis, [](doc::Feature& f) { f.axis.ref.standard = 1; });
    ASSERT_TRUE(b.axis(standard));
    EXPECT_NEAR(b.axis(standard)->axis.Direction().Y(), 1.0, 1e-12);
    EXPECT_EQ(b.m.axes.size(), 3u);
}

TEST(ReferenceAxis, WhereTwoPlanesCross) {
    Block b;
    // Front (XY) and Right (YZ) cross on the Y axis.
    const QUuid y = b.add(doc::FeatureType::Axis, [](doc::Feature& f) {
        f.axis.kind = doc::AxisKind::TwoPlanes;
        f.axis.plane1.standard = 0;
        f.axis.plane2.standard = 2;
    });
    ASSERT_TRUE(b.axis(y)) << b.feature(y).message.toStdString();
    EXPECT_NEAR(std::abs(b.axis(y)->axis.Direction().Y()), 1.0, 1e-12);
    EXPECT_NEAR(offLine(b.axis(y)->axis, gp_Pnt(0, 0, 0)), 0.0, 1e-9);

    // A reference plane 5 in front of the Right plane, crossed with the block's top face.
    doc::Feature plane;
    plane.type = doc::FeatureType::Plane;
    plane.name = QStringLiteral("Plane1");
    plane.plane.base.standard = 2;
    plane.plane.distance = 5.0;
    b.m.features.push_back(plane);
    const TopoDS_Face top = b.face([](const BRepAdaptor_Surface& s) {
        return s.GetType() == GeomAbs_Plane && std::abs(s.Plane().Location().Z() - 10.0) < 1e-6 &&
               std::abs(std::abs(s.Plane().Axis().Direction().Z()) - 1.0) < 1e-9;
    });
    ASSERT_FALSE(top.IsNull());
    const QUuid crossing = b.add(doc::FeatureType::Axis, [&](doc::Feature& f) {
        f.axis.kind = doc::AxisKind::TwoPlanes;
        f.axis.plane1.feature = plane.id;
        f.axis.plane2 = {};
        f.axis.plane2.face = kernel::referenceTo(b.named(), top);
    });
    ASSERT_TRUE(b.axis(crossing)) << b.feature(crossing).message.toStdString();
    EXPECT_NEAR(offLine(b.axis(crossing)->axis, gp_Pnt(5, 0, 10)), 0.0, 1e-9);
    EXPECT_NEAR(offLine(b.axis(crossing)->axis, gp_Pnt(5, 20, 10)), 0.0, 1e-9);

    // Parallel planes never cross.
    const QUuid parallel = b.add(doc::FeatureType::Axis, [&](doc::Feature& f) {
        f.axis.kind = doc::AxisKind::TwoPlanes;
        f.axis.plane1.standard = 2;
        f.axis.plane2 = {};
        f.axis.plane2.feature = plane.id;
    });
    EXPECT_EQ(b.feature(parallel).state, doc::FeatureState::Error);
    EXPECT_EQ(b.feature(parallel).message, QStringLiteral("The two planes are parallel, so they never cross."));
    EXPECT_FALSE(b.axis(parallel));
}

TEST(ReferenceAxis, ThroughTwoPointsFollowsTheModel) {
    Block b;
    const QUuid id = b.add(doc::FeatureType::Axis, [&](doc::Feature& f) {
        f.axis.kind = doc::AxisKind::TwoPoints;
        f.axis.point1.edge = kernel::edgeReferenceTo(b.named(), b.holeEdge(0.0));
        f.axis.point1.at = doc::PointAt::Centre;
        f.axis.point2.edge = kernel::edgeReferenceTo(b.named(), b.holeEdge(10.0));
        f.axis.point2.at = doc::PointAt::Centre;
    });
    ASSERT_TRUE(b.axis(id)) << b.feature(id).message.toStdString();
    EXPECT_NEAR(b.axis(id)->axis.Direction().Z(), 1.0, 1e-9);
    EXPECT_NEAR(offLine(b.axis(id)->axis, gp_Pnt(10, 10, 0)), 0.0, 1e-9);

    // A deeper block: the hole's ends move, the axis still goes through them.
    b.m.features[1].extrude.depth = 25.0;
    doc::rebuild(b.m);
    ASSERT_TRUE(b.axis(id)) << b.feature(id).message.toStdString();
    EXPECT_NEAR(offLine(b.axis(id)->axis, gp_Pnt(10, 10, 25)), 0.0, 1e-9);

    // The same point twice gives no direction.
    const QUuid same = b.add(doc::FeatureType::Axis, [&](doc::Feature& f) {
        f.axis.kind = doc::AxisKind::TwoPoints;
        f.axis.point1.edge = kernel::edgeReferenceTo(b.named(), b.holeEdge(0.0));
        f.axis.point1.at = doc::PointAt::Centre;
        f.axis.point2 = f.axis.point1;
    });
    EXPECT_EQ(b.feature(same).message, QStringLiteral("The two points are in the same place."));
}

TEST(ReferencePoint, CornersEdgesFacesAndCoordinates) {
    Block b;
    const TopoDS_Edge edge = b.bottomFront();
    BRepAdaptor_Curve curve(edge);
    const gp_Pnt start = curve.Value(curve.FirstParameter());
    const gp_Pnt end = curve.Value(curve.LastParameter());
    // Taken now: each feature added rebuilds the block, and `edge` belongs to this shape only.
    const kernel::EdgeRef edgeRef = kernel::edgeReferenceTo(b.named(), edge);
    ASSERT_FALSE(edgeRef.name().empty());

    const QUuid corner = b.add(doc::FeatureType::Point, [&](doc::Feature& f) {
        f.point.kind = doc::PointKind::Reference;
        f.point.ref.edge = edgeRef;
        f.point.ref.at = doc::PointAt::End;
        f.point.ref.hint = {end.X(), end.Y(), end.Z()};
    });
    ASSERT_TRUE(b.point(corner)) << b.feature(corner).message.toStdString();
    EXPECT_NEAR(b.point(corner)->point.Distance(end), 0.0, 1e-9);
    EXPECT_GT(start.Distance(end), 1.0);

    const QUuid middle = b.add(doc::FeatureType::Point, [&](doc::Feature& f) {
        f.point.kind = doc::PointKind::Reference;
        f.point.ref.edge = edgeRef;
        f.point.ref.at = doc::PointAt::Middle;
    });
    ASSERT_TRUE(b.point(middle));
    EXPECT_NEAR(b.point(middle)->point.Distance(gp_Pnt(20, 0, 0)), 0.0, 1e-9);

    const QUuid centre = b.add(doc::FeatureType::Point, [&](doc::Feature& f) {
        f.point.kind = doc::PointKind::Reference;
        f.point.ref.edge = kernel::edgeReferenceTo(b.named(), b.holeEdge(10.0));
        f.point.ref.at = doc::PointAt::Centre;
    });
    ASSERT_TRUE(b.point(centre));
    EXPECT_NEAR(b.point(centre)->point.Distance(gp_Pnt(10, 10, 10)), 0.0, 1e-9);

    // A straight edge has no centre.
    const QUuid noCentre = b.add(doc::FeatureType::Point, [&](doc::Feature& f) {
        f.point.kind = doc::PointKind::Reference;
        f.point.ref.edge = edgeRef;
        f.point.ref.at = doc::PointAt::Centre;
    });
    EXPECT_EQ(b.feature(noCentre).message, QStringLiteral("The edge giving the centre is not round."));

    // The centre of the front face (y = 0): x 0..40, z 0..10.
    const TopoDS_Face front = b.face([](const BRepAdaptor_Surface& s) {
        return s.GetType() == GeomAbs_Plane && std::abs(s.Plane().Location().Y()) < 1e-6 &&
               std::abs(std::abs(s.Plane().Axis().Direction().Y()) - 1.0) < 1e-9;
    });
    ASSERT_FALSE(front.IsNull());
    const QUuid faceCentre = b.add(doc::FeatureType::Point, [&](doc::Feature& f) {
        f.point.kind = doc::PointKind::Reference;
        f.point.ref.face = kernel::referenceTo(b.named(), front);
    });
    ASSERT_TRUE(b.point(faceCentre));
    EXPECT_NEAR(b.point(faceCentre)->point.Distance(gp_Pnt(20, 0, 5)), 0.0, 1e-9);

    const QUuid typed = b.add(doc::FeatureType::Point, [](doc::Feature& f) {
        f.point.x = 1.0;
        f.point.y = -2.0;
        f.point.z = 3.0;
    });
    ASSERT_TRUE(b.point(typed));
    EXPECT_NEAR(b.point(typed)->point.Distance(gp_Pnt(1, -2, 3)), 0.0, 1e-12);

    // Picked with nothing picked yet: an error, not the origin.
    const QUuid nothing = b.add(doc::FeatureType::Point, [](doc::Feature& f) { f.point.kind = doc::PointKind::Reference; });
    EXPECT_EQ(b.feature(nothing).state, doc::FeatureState::Error);

    // A longer block: the corner stays on the end it was picked at.
    b.m.equations.push_back({QStringLiteral("Sketch1.D1"), QStringLiteral("60mm")});
    doc::rebuild(b.m);
    ASSERT_TRUE(b.point(corner)) << b.feature(corner).message.toStdString();
    EXPECT_NEAR(b.point(corner)->point.X(), end.X() > start.X() ? 60.0 : 0.0, 1e-6);
    ASSERT_TRUE(b.point(middle)) << b.feature(middle).message.toStdString();
    EXPECT_NEAR(b.point(middle)->point.X(), 30.0, 1e-6);
}

TEST(ReferenceGeometry, PatternAboutAReferenceAxisEquationsAndFiles) {
    Block b;
    const TopoDS_Face bore = b.face([](const BRepAdaptor_Surface& s) { return s.GetType() == GeomAbs_Cylinder; });
    const QUuid axis = b.add(doc::FeatureType::Axis, [&](doc::Feature& f) {
        f.axis.ref.face = kernel::referenceTo(b.named(), bore);
    });
    // A circular pattern about the reference axis turns (20, 10) to (10, 20) for its second copy.
    doc::PatternParams p;
    p.type = doc::PatternType::Circular;
    p.direction.feature = axis;
    p.count = 4;
    QString why;
    const auto moves = doc::patternMoves(p, *b.m.features.back().after, &why);
    ASSERT_TRUE(moves) << why.toStdString();
    ASSERT_EQ(moves->size(), 3u);
    const gp_Pnt moved = gp_Pnt(20, 10, 0).Transformed(moves->front().second);
    EXPECT_NEAR(moved.X(), 10.0, 1e-9);
    EXPECT_NEAR(std::abs(moved.Y() - 10.0), 10.0, 1e-9);
    // An axis made later in the history is not there yet.
    EXPECT_FALSE(doc::resolveAxis(p.direction, *b.m.features[1].after, &why));
    EXPECT_EQ(why, QStringLiteral("The reference axis is gone or comes later in the history."));

    // Coordinates of a point can be driven by equations.
    const QUuid point = b.add(doc::FeatureType::Point, [](doc::Feature& f) { f.point.x = 5.0; });
    b.m.equations.push_back({QStringLiteral("Point1.Y"), QStringLiteral("Sketch1.D1 / 4")});
    doc::rebuild(b.m);
    ASSERT_TRUE(b.m.equations.front().error.isEmpty()) << b.m.equations.front().error.toStdString();
    EXPECT_NEAR(b.point(point)->point.Distance(gp_Pnt(5, 10, 0)), 0.0, 1e-9);

    QTemporaryDir dir;
    const QString file = QDir(dir.path()).filePath(QStringLiteral("reference.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(b.m, file, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    EXPECT_TRUE(loaded.model.feature(axis)->axis == b.feature(axis).axis);
    EXPECT_TRUE(loaded.model.feature(point)->point == b.feature(point).point);
    EXPECT_EQ(loaded.model.axisCount, 1);
    EXPECT_EQ(loaded.model.pointCount, 1);
    ASSERT_EQ(loaded.model.axes.size(), 1u);
    ASSERT_EQ(loaded.model.points.size(), 1u);
    EXPECT_NEAR(offLine(loaded.model.axes.front().axis, gp_Pnt(10, 10, 0)), 0.0, 1e-9);
    EXPECT_NEAR(loaded.model.points.front().point.Y(), 10.0, 1e-9);
}

namespace {

const doc::BuiltPlane* builtPlane(const doc::PartModel& m, const QUuid& id) {
    for (const doc::BuiltPlane& p : m.planes) {
        if (p.id == id) {
            return &p;
        }
    }
    return nullptr;
}

// Distance from `p` to the plane `axes`.
double offPlane(const gp_Ax3& axes, const gp_Pnt& p) {
    return std::abs(gp_Vec(axes.Location(), p).Dot(gp_Vec(axes.Direction())));
}

doc::PlaneRef standardRef(int which) {
    doc::PlaneRef r;
    r.standard = which;
    return r;
}

} // namespace

TEST(ReferencePlane, AtAnAngleThroughALine) {
    Block b;
    // The Top plane (y = 0) turned 30 degrees about the bottom front edge, which runs along it.
    doc::AxisRef edge;
    edge.edge = kernel::edgeReferenceTo(b.named(), b.bottomFront());
    const QUuid tilted = b.add(doc::FeatureType::Plane, [&](doc::Feature& f) {
        f.name = QStringLiteral("Plane1");
        f.plane.kind = doc::PlaneKind::Angle;
        f.plane.base = standardRef(1);
        f.plane.axis = edge;
        f.plane.angle = 30.0;
    });
    const doc::BuiltPlane* p = builtPlane(b.m, tilted);
    ASSERT_NE(p, nullptr) << b.feature(tilted).message.toStdString();
    EXPECT_NEAR(std::abs(p->axes.Direction().Y()), std::cos(kPi / 6), 1e-9);
    EXPECT_NEAR(std::abs(p->axes.Direction().Z()), std::sin(kPi / 6), 1e-9);
    EXPECT_LT(offPlane(p->axes, gp_Pnt(0, 0, 0)), 1e-9);
    EXPECT_LT(offPlane(p->axes, gp_Pnt(40, 0, 0)), 1e-9);

    // Driven by an equation; a default axis works too: the Front plane turned 90 degrees about Y.
    b.m.equations.push_back({QStringLiteral("Plane1.Angle"), QStringLiteral("60deg")});
    doc::rebuild(b.m);
    EXPECT_NEAR(std::abs(builtPlane(b.m, tilted)->axes.Direction().Z()), std::sin(kPi / 3), 1e-9);
    const QUuid upright = b.add(doc::FeatureType::Plane, [&](doc::Feature& f) {
        f.plane.kind = doc::PlaneKind::Angle;
        f.plane.base = standardRef(0);
        f.plane.axis.standard = 1;
        f.plane.angle = 90.0;
    });
    ASSERT_NE(builtPlane(b.m, upright), nullptr);
    EXPECT_TRUE(builtPlane(b.m, upright)->axes.Direction().IsEqual(gp_Dir(1, 0, 0), 1e-9));

    // A line square to the plane does not tilt it.
    const QUuid square = b.add(doc::FeatureType::Plane, [&](doc::Feature& f) {
        f.plane.kind = doc::PlaneKind::Angle;
        f.plane.base = standardRef(0);
        f.plane.axis.standard = 2;
    });
    EXPECT_EQ(b.feature(square).state, doc::FeatureState::Error);
}

TEST(ReferencePlane, ThroughPointsParallelAndSquareToAnEdge) {
    Block b;
    std::vector<QUuid> corners;
    for (const gp_Pnt& at : {gp_Pnt(0, 0, 10), gp_Pnt(40, 0, 10), gp_Pnt(0, 20, 10), gp_Pnt(20, 0, 10)}) {
        corners.push_back(b.add(doc::FeatureType::Point, [&](doc::Feature& f) {
            f.point.x = at.X();
            f.point.y = at.Y();
            f.point.z = at.Z();
        }));
    }
    const auto pointAt = [&](size_t i) {
        doc::PointRef r;
        r.feature = corners[i];
        return r;
    };

    // Three points.
    const QUuid three = b.add(doc::FeatureType::Plane, [&](doc::Feature& f) {
        f.plane.kind = doc::PlaneKind::ThreePoints;
        f.plane.point1 = pointAt(0);
        f.plane.point2 = pointAt(1);
        f.plane.point3 = pointAt(2);
    });
    ASSERT_NE(builtPlane(b.m, three), nullptr) << b.feature(three).message.toStdString();
    EXPECT_TRUE(builtPlane(b.m, three)->axes.Location().IsEqual(gp_Pnt(0, 0, 10), 1e-9));
    EXPECT_TRUE(builtPlane(b.m, three)->axes.Direction().IsEqual(gp_Dir(0, 0, 1), 1e-9));
    b.m.feature(three)->plane.flip = true;
    doc::rebuild(b.m);
    EXPECT_TRUE(builtPlane(b.m, three)->axes.Direction().IsEqual(gp_Dir(0, 0, -1), 1e-9));
    b.m.feature(three)->plane.point3 = pointAt(3); // in line with the first two
    doc::rebuild(b.m);
    EXPECT_EQ(b.feature(three).state, doc::FeatureState::Error);
    EXPECT_EQ(builtPlane(b.m, three), nullptr);

    // Parallel to the Front plane, through the centre of the hole's top edge: it follows the top.
    doc::PointRef centre;
    centre.edge = kernel::edgeReferenceTo(b.named(), b.holeEdge(10.0));
    centre.at = doc::PointAt::Centre;
    const QUuid parallel = b.add(doc::FeatureType::Plane, [&](doc::Feature& f) {
        f.plane.kind = doc::PlaneKind::ParallelAtPoint;
        f.plane.base = standardRef(0);
        f.plane.point1 = centre;
    });
    ASSERT_NE(builtPlane(b.m, parallel), nullptr) << b.feature(parallel).message.toStdString();
    EXPECT_TRUE(builtPlane(b.m, parallel)->axes.Location().IsEqual(gp_Pnt(0, 0, 10), 1e-9));
    EXPECT_TRUE(builtPlane(b.m, parallel)->axes.Direction().IsEqual(gp_Dir(0, 0, 1), 1e-9));
    b.m.features[1].extrude.depth = 25.0;
    doc::rebuild(b.m);
    ASSERT_NE(builtPlane(b.m, parallel), nullptr) << b.feature(parallel).message.toStdString();
    EXPECT_NEAR(builtPlane(b.m, parallel)->axes.Location().Z(), 25.0, 1e-9);

    // Square to the bottom front edge, at its middle and at its start.
    doc::PointRef middle;
    middle.edge = kernel::edgeReferenceTo(b.named(), b.bottomFront());
    middle.at = doc::PointAt::Middle;
    const QUuid normal = b.add(doc::FeatureType::Plane, [&](doc::Feature& f) {
        f.plane.kind = doc::PlaneKind::NormalToCurve;
        f.plane.point1 = middle;
    });
    const doc::BuiltPlane* n = builtPlane(b.m, normal);
    ASSERT_NE(n, nullptr) << b.feature(normal).message.toStdString();
    EXPECT_TRUE(n->axes.Location().IsEqual(gp_Pnt(20, 0, 0), 1e-9));
    EXPECT_NEAR(std::abs(n->axes.Direction().X()), 1.0, 1e-9);
    doc::PointRef start = middle;
    start.at = doc::PointAt::Start;
    start.hint = {40.0, 0.0, 0.0};
    b.m.feature(normal)->plane.point1 = start;
    doc::rebuild(b.m);
    EXPECT_TRUE(builtPlane(b.m, normal)->axes.Location().IsEqual(gp_Pnt(40, 0, 0), 1e-9));
    middle.at = doc::PointAt::Centre; // a straight edge has no centre
    b.m.feature(normal)->plane.point1 = middle;
    doc::rebuild(b.m);
    EXPECT_EQ(b.feature(normal).state, doc::FeatureState::Error);
}

TEST(ReferencePlane, MidwayBetweenTwoPlanesAndSaved) {
    Block b;
    doc::PlaneRef top;
    top.face = kernel::referenceTo(b.named(), b.face([](const BRepAdaptor_Surface& s) {
        return s.GetType() == GeomAbs_Plane && std::abs(s.Plane().Location().Z() - 10.0) < 1e-6 &&
               std::abs(s.Plane().Axis().Direction().Z()) > 0.5;
    }));
    const QUuid mid = b.add(doc::FeatureType::Plane, [&](doc::Feature& f) {
        f.plane.kind = doc::PlaneKind::MidPlane;
        f.plane.base = standardRef(0);
        f.plane.plane2 = top;
    });
    ASSERT_NE(builtPlane(b.m, mid), nullptr) << b.feature(mid).message.toStdString();
    EXPECT_NEAR(builtPlane(b.m, mid)->axes.Location().Z(), 5.0, 1e-9);
    EXPECT_TRUE(builtPlane(b.m, mid)->axes.Direction().IsEqual(gp_Dir(0, 0, 1), 1e-9));
    b.m.features[1].extrude.depth = 30.0;
    doc::rebuild(b.m);
    EXPECT_NEAR(builtPlane(b.m, mid)->axes.Location().Z(), 15.0, 1e-9);

    const QUuid crossing = b.add(doc::FeatureType::Plane, [&](doc::Feature& f) {
        f.plane.kind = doc::PlaneKind::MidPlane;
        f.plane.base = standardRef(0);
        f.plane.plane2 = standardRef(2);
    });
    EXPECT_EQ(b.feature(crossing).state, doc::FeatureState::Error);

    // Every kind saves and loads as it was.
    const QUuid angled = b.add(doc::FeatureType::Plane, [&](doc::Feature& f) {
        f.plane.kind = doc::PlaneKind::Angle;
        f.plane.base = standardRef(1);
        f.plane.axis.edge = kernel::edgeReferenceTo(b.named(), b.bottomFront());
        f.plane.angle = -20.0;
        f.plane.flip = true;
    });
    ASSERT_NE(builtPlane(b.m, angled), nullptr) << b.feature(angled).message.toStdString();
    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("planes.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(b.m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    for (const QUuid& id : {mid, crossing, angled}) {
        EXPECT_TRUE(loaded.model.feature(id)->plane == b.feature(id).plane);
    }
    ASSERT_NE(builtPlane(loaded.model, angled), nullptr);
    EXPECT_TRUE(builtPlane(loaded.model, angled)->axes.IsCoplanar(builtPlane(b.m, angled)->axes, 1e-9, 1e-9));
    EXPECT_TRUE(builtPlane(loaded.model, angled)->axes.Direction().IsEqual(builtPlane(b.m, angled)->axes.Direction(), 1e-9));
}

TEST(CoordinateSystem, FromPicksSquaredUpAndSaved) {
    Block b;
    const auto csys = [&b](const QUuid& id) -> const doc::BuiltCsys* {
        for (const doc::BuiltCsys& c : b.m.csystems) {
            if (c.id == id) {
                return &c;
            }
        }
        return nullptr;
    };
    auto add = [&b](const std::function<void(doc::CsysParams&)>& set) {
        return b.add(doc::FeatureType::Csys, [&b, &set](doc::Feature& f) {
            f.name = QStringLiteral("Coordinate System%1").arg(++b.m.csysCount);
            set(f.csys);
        });
    };

    // Nothing chosen: the model's own axes.
    const QUuid plain = add([](doc::CsysParams&) {});
    ASSERT_TRUE(csys(plain)) << b.feature(plain).message.toStdString();
    EXPECT_NEAR(csys(plain)->axes.Location().Distance(gp_Pnt(0, 0, 0)), 0.0, 1e-12);
    EXPECT_TRUE(csys(plain)->axes.Direction().IsEqual(gp_Dir(0, 0, 1), 1e-12));
    EXPECT_TRUE(csys(plain)->axes.XDirection().IsEqual(gp_Dir(1, 0, 0), 1e-12));

    // At the middle of the hole, Z along it (flipped), X along a tilted pick squared up to Z.
    const TopoDS_Face bore = b.face([](const BRepAdaptor_Surface& s) { return s.GetType() == GeomAbs_Cylinder; });
    const TopoDS_Edge front = b.bottomFront();
    ASSERT_FALSE(bore.IsNull());
    ASSERT_FALSE(front.IsNull());
    const kernel::FaceRef boreRef = kernel::referenceTo(b.named(), bore);
    const kernel::EdgeRef frontRef = kernel::edgeReferenceTo(b.named(), front);
    const QUuid placed = add([&](doc::CsysParams& p) {
        p.origin.face = boreRef;
        p.zAxis = {};
        p.zAxis.face = boreRef;
        p.flipZ = true;
        p.xAxis = {};
        p.xAxis.edge = frontRef;
    });
    ASSERT_EQ(b.feature(placed).state, doc::FeatureState::Ok) << b.feature(placed).message.toStdString();
    const gp_Ax3 axes = csys(placed)->axes;
    EXPECT_NEAR(axes.Location().Distance(gp_Pnt(10, 10, 5)), 0.0, 1e-6);
    const double zSign = csys(placed)->axes.Direction().Z();
    EXPECT_NEAR(std::abs(zSign), 1.0, 1e-9);
    EXPECT_NEAR(std::abs(axes.XDirection().X()), 1.0, 1e-9);
    EXPECT_TRUE(axes.Direct()); // right-handed: Y = Z x X
    EXPECT_TRUE(axes.YDirection().IsEqual(axes.Direction().Crossed(axes.XDirection()), 1e-9));

    // Flipping Z turns it round.
    b.m.feature(placed)->csys.flipZ = false;
    doc::rebuild(b.m);
    ASSERT_TRUE(csys(placed));
    EXPECT_NEAR(csys(placed)->axes.Direction().Z(), -zSign, 1e-9);

    // X along Z: an error.
    const QUuid parallel = add([](doc::CsysParams& p) { p.xAxis.standard = 2; });
    EXPECT_EQ(b.feature(parallel).state, doc::FeatureState::Error);
    EXPECT_FALSE(csys(parallel));

    // A longer block: the origin stays on the hole.
    b.m.equations.push_back({QStringLiteral("Sketch1.D1"), QStringLiteral("60mm")});
    doc::rebuild(b.m);
    ASSERT_TRUE(csys(placed)) << b.feature(placed).message.toStdString();
    EXPECT_NEAR(csys(placed)->axes.Location().Distance(gp_Pnt(10, 10, 5)), 0.0, 1e-6);

    QTemporaryDir dir;
    const QString file = QDir(dir.path()).filePath(QStringLiteral("csys.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(b.m, file, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_EQ(loaded.model.csysCount, b.m.csysCount);
    ASSERT_TRUE(loaded.model.feature(placed));
    EXPECT_EQ(loaded.model.feature(placed)->type, doc::FeatureType::Csys);
    EXPECT_TRUE(loaded.model.feature(placed)->csys == b.feature(placed).csys);
    doc::rebuild(loaded.model);
    EXPECT_EQ(loaded.model.csystems.size(), b.m.csystems.size());
}
