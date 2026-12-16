// Curves in space: helices, spirals, projected and intersection curves (PLAN.md 12.1).

#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Curves.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_CompCurve.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <Geom_Circle.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <functional>

#include <cmath>
#include <numbers>

using namespace bl::kernel;

namespace {

constexpr double kPi = std::numbers::pi;

double lengthOf(const TopoDS_Wire& w) {
    BRepAdaptor_CompCurve c(w);
    return GCPnts_AbscissaPoint::Length(c);
}

gp_Pnt startOf(const TopoDS_Wire& w) {
    BRepAdaptor_CompCurve c(w);
    return c.Value(c.FirstParameter());
}

gp_Pnt endOf(const TopoDS_Wire& w) {
    BRepAdaptor_CompCurve c(w);
    return c.Value(c.LastParameter());
}

gp_Pnt along(const TopoDS_Wire& w, double fraction) {
    BRepAdaptor_CompCurve c(w);
    return c.Value(c.FirstParameter() + fraction * (c.LastParameter() - c.FirstParameter()));
}

int wiresIn(const TopoDS_Shape& s) {
    int n = 0;
    for (TopExp_Explorer it(s, TopAbs_WIRE); it.More(); it.Next()) {
        ++n;
    }
    return n;
}

double totalLength(const TopoDS_Shape& s) {
    double total = 0.0;
    for (TopExp_Explorer it(s, TopAbs_WIRE); it.More(); it.Next()) {
        total += lengthOf(TopoDS::Wire(it.Current()));
    }
    return total;
}

std::vector<TopoDS_Face> facesOf(const TopoDS_Shape& s) {
    std::vector<TopoDS_Face> out;
    for (TopExp_Explorer it(s, TopAbs_FACE); it.More(); it.Next()) {
        out.push_back(TopoDS::Face(it.Current()));
    }
    return out;
}

void expectAt(const gp_Pnt& p, double x, double y, double z, double tol = 1e-6) {
    EXPECT_NEAR(p.X(), x, tol);
    EXPECT_NEAR(p.Y(), y, tol);
    EXPECT_NEAR(p.Z(), z, tol);
}

} // namespace

TEST(Curves, Helix) {
    std::string error;
    HelixSizes s;
    s.radius = 10.0;
    s.pitch = 5.0;
    s.turns = 20.0; // more than one piece
    const TopoDS_Wire w = helix(gp_Ax3(), s, error);
    ASSERT_FALSE(w.IsNull()) << error;
    EXPECT_NEAR(lengthOf(w), 20.0 * std::hypot(2 * kPi * 10.0, 5.0), 1e-4);
    expectAt(startOf(w), 10, 0, 0);
    expectAt(endOf(w), 10, 0, 100);
    expectAt(along(w, 0.25 / 20.0), 0, 10, 1.25, 1e-4); // a quarter turn counter-clockwise

    s.turns = 1.0;
    s.clockwise = true;
    s.startAngle = 90.0;
    const TopoDS_Wire left = helix(gp_Ax3(gp_Pnt(1, 2, 3), gp_Dir(0, 0, 1)), s, error);
    ASSERT_FALSE(left.IsNull()) << error;
    expectAt(startOf(left), 1, 12, 3);
    expectAt(along(left, 0.25), 11, 2, 4.25, 1e-4); // a quarter turn clockwise from +y is +x

    // Tapered out by 10 degrees: 20 high, it ends 20 tan 10 further out.
    s = {};
    s.radius = 10.0;
    s.pitch = 5.0;
    s.turns = 4.0;
    s.taper = 10.0;
    const TopoDS_Wire cone = helix(gp_Ax3(), s, error);
    ASSERT_FALSE(cone.IsNull()) << error;
    expectAt(endOf(cone), 10.0 + 20.0 * std::tan(10.0 * kPi / 180.0), 0, 20, 1e-5);
    s.taper = -40.0; // closes to a point before the top
    EXPECT_TRUE(helix(gp_Ax3(), s, error).IsNull());
    EXPECT_FALSE(error.empty());
    s.taper = 0.0;
    s.pitch = 0.0;
    EXPECT_TRUE(helix(gp_Ax3(), s, error).IsNull());
}

TEST(Curves, Spiral) {
    std::string error;
    HelixSizes s;
    s.radius = 5.0;
    s.pitch = 2.0;
    s.turns = 3.0;
    const TopoDS_Wire w = spiral(gp_Ax3(), s, error);
    ASSERT_FALSE(w.IsNull()) << error;
    expectAt(startOf(w), 5, 0, 0);
    expectAt(endOf(w), 11, 0, 0);
    // Through the points half a turn and a turn and a half out.
    for (const double x : {-6.0, -8.0}) {
        BRepAdaptor_CompCurve c(w);
        double nearest = 1e300;
        for (int i = 0; i <= 20000; ++i) {
            nearest = std::min(nearest, c.Value(c.FirstParameter() + i * (c.LastParameter() - c.FirstParameter()) / 20000).Distance(gp_Pnt(x, 0, 0)));
        }
        EXPECT_LT(nearest, 0.01) << x;
    }
    // Its length: the integral of sqrt(r^2 + r'^2) over the angle.
    double expected = 0.0;
    const int n = 200000;
    for (int i = 0; i < n; ++i) {
        const double t = 6 * kPi * (i + 0.5) / n, r = 5.0 + t / kPi;
        expected += std::hypot(r, 1.0 / kPi) * 6 * kPi / n;
    }
    EXPECT_NEAR(lengthOf(w), expected, 1e-3);
    s.pitch = -2.0; // inwards, into the centre
    EXPECT_TRUE(spiral(gp_Ax3(), s, error).IsNull());
    EXPECT_FALSE(error.empty());
}

TEST(Curves, ProjectedOntoFaces) {
    std::string error;
    // A circle of radius 5 above a box, projected down onto its top face.
    const Handle(Geom_Circle) circle = new Geom_Circle(gp_Ax2(gp_Pnt(10, 10, 50), gp_Dir(0, 0, 1)), 5.0);
    const TopoDS_Edge edge = BRepBuilderAPI_MakeEdge(circle).Edge();
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(20, 20, 10).Shape();
    std::vector<TopoDS_Face> top;
    for (const TopoDS_Face& f : facesOf(box)) {
        BRepAdaptor_Surface a(f);
        if (a.GetType() == GeomAbs_Plane && std::abs(a.Value(a.FirstUParameter(), a.FirstVParameter()).Z() - 10.0) < 1e-9) {
            top.push_back(f);
        }
    }
    ASSERT_EQ(top.size(), 1u);
    const TopoDS_Shape flat = projectOnto({edge}, top, gp_Dir(0, 0, -1), error);
    ASSERT_FALSE(flat.IsNull()) << error;
    EXPECT_EQ(wiresIn(flat), 1);
    EXPECT_NEAR(totalLength(flat), 2 * kPi * 5.0, 1e-5);
    EXPECT_FALSE(onlyWire(flat).IsNull());

    // Onto the round face of a cylinder lying along x: once on top and once underneath.
    const TopoDS_Shape rod = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 10, 0), gp_Dir(1, 0, 0)), 20.0, 30.0).Shape();
    std::vector<TopoDS_Face> round;
    for (const TopoDS_Face& f : facesOf(rod)) {
        if (BRepAdaptor_Surface(f).GetType() == GeomAbs_Cylinder) {
            round.push_back(f);
        }
    }
    ASSERT_EQ(round.size(), 1u);
    const TopoDS_Shape both = projectOnto({edge}, round, gp_Dir(0, 0, -1), error);
    ASSERT_FALSE(both.IsNull()) << error;
    EXPECT_EQ(wiresIn(both), 2);
    EXPECT_TRUE(onlyWire(both).IsNull()); // not one path
    EXPECT_GT(totalLength(both), 2 * 2 * kPi * 5.0); // each longer than the circle

    EXPECT_TRUE(projectOnto({edge}, {}, gp_Dir(0, 0, -1), error).IsNull());
    const Handle(Geom_Circle) away = new Geom_Circle(gp_Ax2(gp_Pnt(100, 100, 50), gp_Dir(0, 0, 1)), 5.0);
    EXPECT_TRUE(projectOnto({BRepBuilderAPI_MakeEdge(away).Edge()}, top, gp_Dir(0, 0, -1), error).IsNull());
    EXPECT_FALSE(error.empty());
}

TEST(Curves, WhereFacesMeet) {
    std::string error;
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
    const TopoDS_Shape square = intersection(facesOf(box), gp_Pln(gp_Pnt(0, 0, 5), gp_Dir(0, 0, 1)), {}, error);
    ASSERT_FALSE(square.IsNull()) << error;
    EXPECT_EQ(wiresIn(square), 1);
    EXPECT_NEAR(totalLength(square), 40.0, 1e-7);
    EXPECT_TRUE(BRepAdaptor_CompCurve(onlyWire(square)).IsClosed());

    // Two rods crossing at right angles, the same size: two closed curves where they meet.
    const TopoDS_Shape a = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(-20, 0, 0), gp_Dir(1, 0, 0)), 5.0, 40.0).Shape();
    const TopoDS_Shape b = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, -20, 0), gp_Dir(0, 1, 0)), 4.0, 40.0).Shape();
    const TopoDS_Shape crossing = intersection(facesOf(a), std::nullopt, facesOf(b), error);
    ASSERT_FALSE(crossing.IsNull()) << error;
    EXPECT_EQ(wiresIn(crossing), 2);

    EXPECT_TRUE(intersection(facesOf(box), gp_Pln(gp_Pnt(0, 0, 50), gp_Dir(0, 0, 1)), {}, error).IsNull());
    EXPECT_FALSE(error.empty());
    EXPECT_TRUE(intersection(facesOf(box), std::nullopt, {}, error).IsNull());
}


// ---- Curve features in a part ----

namespace {

using bl::doc::FeatureType;

QUuid addSketch(bl::doc::PartModel& m, int plane, const std::function<void(bl::sketch::Sketch&)>& draw) {
    auto& sk = m.sketches.emplace_back();
    sk.plane = bl::doc::standardPlane(plane);
    draw(sk.sketch);
    auto& entry = m.features.emplace_back();
    entry.type = FeatureType::Sketch;
    entry.id = sk.id;
    return sk.id;
}

// A circle of radius 10 on Top, a helix on it (pitch 5, 4 turns) and a 2 mm round sweep along it.
bl::doc::PartModel springPart() {
    bl::doc::PartModel m;
    const QUuid base = addSketch(m, 1, [](bl::sketch::Sketch& s) { s.addCircle(0, 0, 10); });
    auto& helix = m.features.emplace_back();
    helix.type = FeatureType::Curve;
    helix.name = QStringLiteral("Helix1");
    helix.curve.kind = bl::doc::CurveKind::Helix;
    helix.curve.sketch = base;
    helix.curve.pitch = 5;
    helix.curve.turns = 4;
    const QUuid path = helix.id;
    const QUuid profile = addSketch(m, 0, [](bl::sketch::Sketch& s) { s.addCircle(10, 0, 1); });
    auto& sweep = m.features.emplace_back();
    sweep.type = FeatureType::Sweep;
    sweep.name = QStringLiteral("Sweep1");
    sweep.sweep.profile = profile;
    sweep.sweep.path = path;
    return m;
}

// The profile lies square to Front, the helix leans through it by its lead angle: the swept
// section is the circle's area times the cosine of that angle.
double springVolume(double turns) {
    const double lead = std::atan2(5.0, 2 * kPi * 10);
    return kPi * std::cos(lead) * turns * std::hypot(2 * kPi * 10, 5.0);
}

double volumeOf(const bl::doc::PartModel& m) {
    double v = 0.0;
    for (const auto& b : m.bodies) {
        v += bl::kernel::computeStats(b.shape).volume;
    }
    return v;
}

} // namespace

TEST(CurveFeature, SweptAlongAHelix) {
    auto m = springPart();
    bl::doc::rebuild(m);
    for (const auto& f : m.features) {
        ASSERT_EQ(f.state, bl::doc::FeatureState::Ok) << f.message.toStdString();
    }
    ASSERT_EQ(m.curves.size(), 1u);
    ASSERT_EQ(m.bodies.size(), 1u);
    EXPECT_NEAR(volumeOf(m), springVolume(4), 1e-3);
    const auto stats = bl::kernel::computeStats(m.bodies.front().shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_NEAR(stats.bbox[4], 20 + 1 / std::cos(std::atan2(5.0, 2 * kPi * 10)), 0.05); // top of the coil
}

TEST(CurveFeature, FileEquationsAndUndo) {
    auto m = springPart();
    bl::doc::rebuild(m);
    QTemporaryDir dir;
    const QString file = dir.filePath(QStringLiteral("spring.blpart"));
    QString why;
    ASSERT_TRUE(bl::doc::savePart(m, file, &why)) << why.toStdString();
    auto loaded = bl::doc::loadPart(file);
    ASSERT_TRUE(loaded.ok);
    EXPECT_EQ(loaded.model.features[1].curve, m.features[1].curve);
    bl::doc::Document d(bl::doc::DocumentType::Part, file, std::move(loaded.model));
    EXPECT_NEAR(volumeOf(d.model()), springVolume(4), 1e-3);
    ASSERT_TRUE(d.transact(QStringLiteral("More turns"), [&](bl::doc::PartModel& model) {
        return bl::doc::setModelValue(model, QStringLiteral("Helix1.Turns"), QStringLiteral("6"), &why);
    })) << why.toStdString();
    EXPECT_NEAR(volumeOf(d.model()), springVolume(6), 2e-3);
    d.undo();
    EXPECT_NEAR(volumeOf(d.model()), springVolume(4), 1e-3);
    // Height and turns: the pitch follows.
    ASSERT_TRUE(d.transact(QStringLiteral("By height"), [&](bl::doc::PartModel& model) {
        model.features[1].curve.by = bl::doc::HelixBy::HeightAndTurns;
        model.features[1].curve.height = 30;
        return bl::doc::setModelValue(model, QStringLiteral("Helix1.Height"), QStringLiteral("20"), &why);
    })) << why.toStdString();
    EXPECT_NEAR(volumeOf(d.model()), springVolume(4), 1e-3);
}

TEST(CurveFeature, SaysWhatIsWrong) {
    // Two circles: which one?
    auto m = springPart();
    m.sketches.front().sketch.addCircle(30, 0, 5);
    bl::doc::rebuild(m);
    EXPECT_EQ(m.features[1].state, bl::doc::FeatureState::Error);
    EXPECT_TRUE(m.features[1].message.contains(QStringLiteral("one circle")));
    EXPECT_EQ(m.features[3].state, bl::doc::FeatureState::Error);
    // No pitch.
    m = springPart();
    m.features[1].curve.pitch = 0;
    bl::doc::rebuild(m);
    EXPECT_EQ(m.features[1].state, bl::doc::FeatureState::Error);
    EXPECT_FALSE(m.features[1].message.isEmpty());
    // A suppressed path.
    m = springPart();
    m.features[1].suppressed = true;
    bl::doc::rebuild(m);
    EXPECT_EQ(m.features[3].state, bl::doc::FeatureState::Error);
    EXPECT_TRUE(m.features[3].message.contains(QStringLiteral("suppressed"))) << m.features[3].message.toStdString();
    // A projected curve in two pieces is no path.
    m = bl::doc::PartModel();
    auto& rod = m.features.emplace_back();
    rod.type = FeatureType::Primitive;
    rod.primitive.kind = bl::doc::PrimitiveKind::Cylinder;
    rod.primitive.height = 40;
    bl::doc::rebuild(m);
    const auto& body = m.bodies.front().named;
    const auto side = body.find(bl::doc::namingKey(rod.id) + "/Side");
    ASSERT_FALSE(side.empty());
    const QUuid line = addSketch(m, 1, [](bl::sketch::Sketch& s) { s.addLine(3, -100, 3, 100); });
    auto& projected = m.features.emplace_back();
    projected.type = FeatureType::Curve;
    projected.name = QStringLiteral("Projected Curve1");
    projected.curve.kind = bl::doc::CurveKind::Projected;
    projected.curve.sketch = line;
    projected.curve.faces.push_back(bl::kernel::referenceTo(body, side.front()));
    const QUuid path = projected.id; // `projected` dangles once another feature is added
    auto& pipe = m.features.emplace_back();
    pipe.type = FeatureType::Primitive;
    pipe.primitive.kind = bl::doc::PrimitiveKind::Pipe;
    pipe.primitive.path = path;
    pipe.primitive.outerDiameter = 1;
    bl::doc::rebuild(m);
    EXPECT_EQ(m.features[2].state, bl::doc::FeatureState::Ok) << m.features[2].message.toStdString();
    EXPECT_EQ(m.features[3].state, bl::doc::FeatureState::Error);
}
