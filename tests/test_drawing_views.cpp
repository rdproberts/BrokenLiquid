// Drawing views (PLAN.md 6.9, ADR 0004): hidden-line projection, what each drawn line comes from,
// sections, and the 2D curves underneath.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "drawing/LineWork.h"
#include "drawing/Projection.h"
#include "kernel/Features.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRep_Tool.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Cylinder.hxx>

#include <QDir>
#include <QFileInfo>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <future>
#include <numbers>

using namespace bl;
using namespace bl::drawing;

namespace {

constexpr double kPi = std::numbers::pi;

// A 60 x 40 x 10 plate (X, Y, Z from 0) with a round hole of radius 5 through it at (20, 15).
kernel::NamedShape plate() {
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(60.0, 40.0, 10.0).Shape();
    const TopoDS_Shape hole = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20, 15, -1), gp::DZ()), 5.0, 12.0).Shape();
    return kernel::namedImport(BRepAlgoAPI_Cut(box, hole).Shape(), "plate");
}

kernel::NamedShape box(double x, double y, double z, double dx, double dy, double dz, const char* name = "box") {
    return kernel::namedImport(BRepPrimAPI_MakeBox(gp_Pnt(x, y, z), dx, dy, dz).Shape(), name);
}

int count(const Projection& p, LineKind kind) {
    return static_cast<int>(
        std::count_if(p.lines.begin(), p.lines.end(), [kind](const ViewLine& l) { return l.kind == kind; }));
}

double lengthOf(const Projection& p, LineKind kind) {
    double sum = 0.0;
    for (const ViewLine& l : p.lines) {
        sum += l.kind == kind ? l.curve.length() : 0.0;
    }
    return sum;
}

void expectBox(const Box2& b, double x0, double y0, double x1, double y1, double tol = 1e-6) {
    EXPECT_NEAR(b.x0, x0, tol);
    EXPECT_NEAR(b.y0, y0, tol);
    EXPECT_NEAR(b.x1, x1, tol);
    EXPECT_NEAR(b.y1, y1, tol);
}

} // namespace

TEST(DrawingCurves, LinesArcsAndPolylines) {
    const Curve2 arc = Curve2::arc({10, 0}, 5, 1.75 * kPi, kPi); // from lower right, over the right, to the upper left
    EXPECT_NEAR(arc.length(), 5 * kPi, 1e-12);
    expectBox(arc.box(), 10 - 5 * std::sqrt(0.5), -5 * std::sqrt(0.5), 15, 5);
    EXPECT_NEAR(distanceTo(arc, {20, 0}), 5.0, 1e-12);
    EXPECT_NEAR(distanceTo(arc, {10, 0}), 5.0, 1e-12);
    P2 nearest;
    EXPECT_NEAR(distanceTo(arc, {10, -9}, &nearest), sketch::length(P2{10, -9} - arc.a), 1e-12); // the open side: an end

    const Curve2 half = arc.part(0.0, 0.5);
    EXPECT_NEAR(half.length(), 2.5 * kPi, 1e-12);
    const Curve2 placed = arc.placed(2.0, {1, 1});
    EXPECT_NEAR(placed.radius, 10.0, 1e-12);
    EXPECT_NEAR(placed.center.x, 21.0, 1e-12);

    const Curve2 poly = Curve2::polyline({{0, 0}, {10, 0}, {10, 10}});
    EXPECT_NEAR(poly.at(0.75).y, 5.0, 1e-12);
    EXPECT_EQ(poly.part(0.25, 0.75).points.size(), 3u);

    for (const P2& p : Curve2::circle({0, 0}, 100).tessellate(0.1)) {
        EXPECT_NEAR(sketch::length(p), 100.0, 1e-9);
    }
}

TEST(DrawingCurves, RecognisesLinesAndArcsInPoints) {
    std::vector<P2> pts;
    for (int i = 0; i <= 20; ++i) {
        pts.push_back({3 + 4 * std::cos(0.1 * i), 2 + 4 * std::sin(0.1 * i)});
    }
    const Curve2 arc = simplified(pts, 1e-3);
    ASSERT_EQ(arc.type, Curve2::Type::Arc);
    EXPECT_NEAR(arc.radius, 4.0, 1e-9);
    EXPECT_NEAR(arc.sweep, 2.0, 1e-9);
    std::reverse(pts.begin(), pts.end());
    EXPECT_NEAR(simplified(pts, 1e-3).start, 0.0, 1e-9); // the same arc, run the other way

    std::vector<P2> flat; // a circle seen edge on: there and back
    for (int i = 0; i <= 20; ++i) {
        flat.push_back({5 * std::cos(0.1 * kPi * i), 1.0});
    }
    const Curve2 line = simplified(flat, 1e-3);
    ASSERT_EQ(line.type, Curve2::Type::Line);
    EXPECT_NEAR(line.length(), 10.0, 1e-9);

    std::vector<P2> wave;
    for (int i = 0; i <= 20; ++i) {
        wave.push_back({0.5 * i, std::sin(0.5 * i)});
    }
    EXPECT_EQ(simplified(wave, 1e-3).type, Curve2::Type::Polyline);
}

TEST(DrawingCurves, DetailCirclesClip) {
    const auto inside = clippedToCircle(Curve2::line({-10, 0}, {10, 0}), {0, 0}, 3);
    ASSERT_EQ(inside.size(), 1u);
    EXPECT_NEAR(inside[0].length(), 6.0, 1e-9);
    EXPECT_EQ(clippedToCircle(Curve2::line({-10, 0}, {10, 0}), {0, 0}, 3, false).size(), 2u);
    EXPECT_TRUE(clippedToCircle(Curve2::line({-10, 5}, {10, 5}), {0, 0}, 3).empty());

    // Two circles of the same size crossing: a third of each is inside the other.
    const auto arcs = clippedToCircle(Curve2::circle({0, 0}, 5), {5, 0}, 5);
    double length = 0.0;
    for (const Curve2& c : arcs) {
        length += c.length();
        EXPECT_LE(sketch::length(c.at(0.5) - P2{5, 0}), 5.0 + 1e-9);
    }
    EXPECT_NEAR(length, 5 * 2 * kPi / 3, 1e-6);
    EXPECT_NEAR(clippedToCircle(Curve2::polyline({{-10, 0}, {0, 0}, {0, 10}}), {0, 0}, 4).front().length(), 8.0, 1e-6);
}

TEST(DrawingCurves, HatchStaysInsideAndLinesUp) {
    const std::vector<P2> outer{{0, 0}, {20, 0}, {20, 20}, {0, 20}}, hole{{5, 5}, {15, 5}, {15, 15}, {5, 15}};
    const auto lines = hatch({outer, hole}, 0.25 * kPi, 2.0);
    EXPECT_GT(lines.size(), 10u);
    double length = 0.0;
    for (const Curve2& l : lines) {
        length += l.length();
        const P2 m = l.at(0.5);
        EXPECT_TRUE(m.x > 0 && m.x < 20 && m.y > 0 && m.y < 20);
        EXPECT_FALSE(m.x > 5 && m.x < 15 && m.y > 5 && m.y < 15);
    }
    EXPECT_NEAR(length * 2.0, 300.0, 15.0); // lines times spacing: about the area
}

TEST(DrawingViews, PlateFromTheFrontAndAbove) {
    const Projection front = project({plate()}, axesOf(Orientation::Front));
    ASSERT_TRUE(front.error.empty()) << front.error;
    expectBox(front.box, 0, 0, 60, 40, 1e-4);
    EXPECT_EQ(count(front, LineKind::Visible), 5); // the outline and the hole
    EXPECT_EQ(count(front, LineKind::Hidden), 0);  // the back edges lie behind the front ones
    const auto hole = std::find_if(front.lines.begin(), front.lines.end(),
                                   [](const ViewLine& l) { return l.curve.type == Curve2::Type::Arc; });
    ASSERT_NE(hole, front.lines.end());
    EXPECT_TRUE(hole->curve.isCircle());
    EXPECT_NEAR(hole->curve.radius, 5.0, 1e-6);
    EXPECT_NEAR(hole->curve.center.x, 20.0, 1e-6);
    EXPECT_NEAR(hole->curve.center.y, 15.0, 1e-6);

    // From above: X to the right, the front (+Z) at the bottom.
    const Projection top = project({plate()}, axesOf(Orientation::Top));
    expectBox(top.box, 0, -10, 60, 0, 1e-4);
    EXPECT_EQ(count(top, LineKind::Visible), 4);
    EXPECT_EQ(count(top, LineKind::HiddenSilhouette), 2); // the hole's sides
    EXPECT_NEAR(lengthOf(top, LineKind::HiddenSilhouette), 20.0, 1e-3);
    for (const ViewLine& l : top.lines) {
        if (l.kind == LineKind::HiddenSilhouette) {
            ASSERT_FALSE(l.face.IsNull());
            EXPECT_NEAR(BRepAdaptor_Surface(l.face).Cylinder().Radius(), 5.0, 1e-9);
        }
    }
}

// A rounded corner runs smoothly into the sides: from the front its side is still the outline, and the
// other smooth edge is a tangent line.
TEST(DrawingViews, SmoothEdgesOnTheOutlineAreOutlines) {
    const kernel::NamedShape block = box(0, 0, 0, 40, 30, 20);
    std::vector<TopoDS_Edge> corner;
    for (TopExp_Explorer ex(block.shape, TopAbs_EDGE); ex.More(); ex.Next()) {
        const BRepAdaptor_Curve c(TopoDS::Edge(ex.Current()));
        const gp_Pnt m = c.Value(0.5 * (c.FirstParameter() + c.LastParameter()));
        if (corner.empty() && m.Distance(gp_Pnt(40, 15, 20)) < 1e-6) {
            corner.push_back(TopoDS::Edge(ex.Current()));
        }
    }
    const kernel::NamedShape rounded = kernel::fillet(block, corner, 6.0, "fillet");
    ASSERT_FALSE(rounded.isNull());
    const Projection p = project({rounded}, axesOf(Orientation::Front));
    expectBox(p.box, 0, 0, 40, 30, 1e-4);
    EXPECT_NEAR(lengthOf(p, LineKind::Visible) + lengthOf(p, LineKind::Silhouette), 140.0, 1e-2);
    EXPECT_NEAR(lengthOf(p, LineKind::Tangent), 30.0, 1e-2); // at x = 34
    EXPECT_EQ(lengthOf(p, LineKind::Hidden), 0.0);
}

// Every line of every view knows its edge, and of edges behind each other it is the nearest.
TEST(DrawingViews, LinesKnowTheEdgeTheyShow) {
    const kernel::NamedShape body = plate();
    for (int o = 0; o < kOrientations; ++o) {
        const ViewAxes axes = axesOf(static_cast<Orientation>(o));
        const Projection p = project({body}, axes);
        double nearest = -1e9;
        for (TopExp_Explorer ex(body.shape, TopAbs_VERTEX); ex.More(); ex.Next()) {
            nearest = std::max(nearest, axes.depth(BRep_Tool::Pnt(TopoDS::Vertex(ex.Current()))));
        }
        for (const ViewLine& l : p.lines) {
            if (l.kind == LineKind::Silhouette || l.kind == LineKind::HiddenSilhouette) {
                continue;
            }
            ASSERT_FALSE(l.edge.IsNull()) << orientationName(static_cast<Orientation>(o));
            EXPECT_EQ(l.body, 0);
            const std::optional<Curve2> edge = projectEdge(l.edge, axes, 1e-3);
            ASSERT_TRUE(edge);
            EXPECT_LT(distanceTo(*edge, l.curve.at(0.5)), 2e-2);
            if (o != static_cast<int>(Orientation::Isometric) && !l.hidden()) {
                const BRepAdaptor_Curve c(l.edge);
                EXPECT_NEAR(axes.depth(c.Value(0.5 * (c.FirstParameter() + c.LastParameter()))), nearest, 1e-6)
                    << orientationName(static_cast<Orientation>(o));
            }
        }
    }
}

TEST(DrawingViews, HiddenLinesGiveWayToVisibleOnes) {
    // Two blocks making an L: their back edges are behind the front ones.
    const Projection p = project({box(0, 0, 0, 40, 10, 30, "a"), box(0, 10, 0, 10, 20, 30, "b")}, axesOf(Orientation::Front));
    expectBox(p.box, 0, 0, 40, 30, 1e-4);
    EXPECT_EQ(count(p, LineKind::Hidden), 0);
    EXPECT_NEAR(lengthOf(p, LineKind::Visible), 2 * 40 + 2 * 30 + 10, 1e-2); // the outline, and the joint once

    // A block hidden behind a larger one, narrower: its sides and top show as hidden lines.
    const Projection q = project({box(0, 0, 0, 40, 40, 10, "front"), box(10, 10, -20, 20, 20, 10, "back")},
                                 axesOf(Orientation::Front));
    EXPECT_NEAR(lengthOf(q, LineKind::Visible), 160.0, 1e-2);
    EXPECT_NEAR(lengthOf(q, LineKind::Hidden), 80.0, 1e-2);
    EXPECT_EQ(count(q, LineKind::Hidden), 4);
    ProjectionOptions noHidden;
    noHidden.hidden = false;
    EXPECT_EQ(project(q.bodies, axesOf(Orientation::Front), noHidden).lines.size(), 4u);
}

TEST(DrawingViews, SectionsCutAndHatchTheBodies) {
    // Cut across the hole, looking up the Y axis at the half that stays.
    ProjectionOptions options;
    options.section = gp_Pln(gp_Pnt(0, 15, 0), gp_Dir(0, -1, 0));
    const ViewAxes axes{gp_Dir(0, -1, 0), gp_Dir(1, 0, 0)};
    const Projection p = project({plate(), box(100, 0, 0, 5, 5, 5, "gone"), box(100, 20, 0, 5, 5, 5, "kept")}, axes, options);
    ASSERT_TRUE(p.error.empty()) << p.error;
    ASSERT_EQ(p.bodies.size(), 2u); // the first small box is in front of the cut
    EXPECT_EQ(p.source, (std::vector<int>{0, 2}));
    ASSERT_EQ(p.cuts.size(), 2u); // either side of the hole
    Box2 cut;
    for (const CutFace& f : p.cuts) {
        EXPECT_EQ(f.body, 0);
        for (const P2& q : f.loops.front()) {
            cut.add(q);
            EXPECT_TRUE(q.x < 15.0 + 1e-6 || q.x > 25.0 - 1e-6); // not in the hole
        }
    }
    expectBox(cut, 0, 0, 60, 10, 1e-6);
    // The hole's wall shows between them: its edges are visible now, and named after the cut.
    const auto rim = std::find_if(p.lines.begin(), p.lines.end(), [](const ViewLine& l) {
        return l.kind == LineKind::Visible && std::abs(l.curve.at(0.5).x - 15.0) < 1e-3;
    });
    ASSERT_NE(rim, p.lines.end());
    EXPECT_NE(kernel::edgeReferenceTo(p.bodies[0], rim->edge).name().find(kSectionKey), std::string::npos);
}

TEST(DrawingViews, CurvedOutlinesKnowTheirFace) {
    const kernel::NamedShape cylinder =
        kernel::namedImport(BRepPrimAPI_MakeCylinder(gp_Ax2(gp::Origin(), gp::DX()), 8.0, 30.0).Shape(), "c");
    const Projection p = project({cylinder}, axesOf(Orientation::Front));
    EXPECT_EQ(count(p, LineKind::Silhouette), 2); // also where the seam lies on the outline
    EXPECT_NEAR(lengthOf(p, LineKind::Silhouette), 60.0, 1e-3);
    for (const ViewLine& l : p.lines) {
        if (l.kind == LineKind::Silhouette) {
            EXPECT_FALSE(l.face.IsNull());
        }
    }
    const Projection ball =
        project({kernel::namedImport(BRepPrimAPI_MakeSphere(gp_Pnt(1, 2, 3), 6.0).Shape(), "s")}, axesOf(Orientation::Isometric));
    ASSERT_GE(count(ball, LineKind::Silhouette), 1);
    EXPECT_NEAR(lengthOf(ball, LineKind::Silhouette), 12 * kPi, 0.05);
    EXPECT_FALSE(ball.lines.front().face.IsNull());
}

// The mesh engine, for very large models, shows the same part: same size, the hole round, sources found.
TEST(DrawingViews, MeshEngineAgrees) {
    ProjectionOptions mesh;
    mesh.engine = ProjectionOptions::Engine::Mesh;
    for (const Orientation o : {Orientation::Front, Orientation::Top, Orientation::Isometric}) {
        const Projection a = project({plate()}, axesOf(o)), b = project({plate()}, axesOf(o), mesh);
        ASSERT_TRUE(b.error.empty()) << b.error;
        EXPECT_FALSE(b.exact);
        expectBox(b.box, a.box.x0, a.box.y0, a.box.x1, a.box.y1, 0.2);
        EXPECT_NEAR(lengthOf(b, LineKind::Visible) + lengthOf(b, LineKind::Silhouette),
                    lengthOf(a, LineKind::Visible) + lengthOf(a, LineKind::Silhouette), 2.0)
            << orientationName(o);
        EXPECT_LT(b.lines.size(), 2 * a.lines.size() + 4) << orientationName(o);
    }
}

// From the side, a straight edge and the round corners at its ends are one line, which no edge covers alone.
TEST(DrawingViews, MeshLinesAlongSeveralEdgesHaveTheirSources) {
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(80.0, 1.6, 92.0).Shape();
    BRepFilletAPI_MakeFillet corners(box);
    for (TopExp_Explorer ex(box, TopAbs_EDGE); ex.More(); ex.Next()) {
        const BRepAdaptor_Curve edge(TopoDS::Edge(ex.Current()));
        if (std::abs(edge.Line().Direction().Y()) > 0.5) {
            corners.Add(3.0, TopoDS::Edge(ex.Current()));
        }
    }
    ProjectionOptions mesh;
    mesh.engine = ProjectionOptions::Engine::Mesh;
    const Projection p = project({kernel::namedImport(corners.Shape(), "p")}, axesOf(Orientation::Front), mesh);
    ASSERT_FALSE(p.exact);
    for (const double y : {0.0, 1.6}) { // 74 of the 80 are straight
        const auto line = std::ranges::find_if(p.lines, [y](const ViewLine& l) {
            return l.curve.type == Curve2::Type::Line && std::abs(l.curve.a.y - y) < 1e-3 && std::abs(l.curve.length() - 74.0) < 1e-2;
        });
        ASSERT_NE(line, p.lines.end()) << y;
        EXPECT_EQ(line->body, 0);
        EXPECT_FALSE(line->edge.IsNull());
    }
    EXPECT_NEAR(lengthOf(p, LineKind::Visible) + lengthOf(p, LineKind::Silhouette), 2 * (80.0 + 1.6), 0.5);
}

// The ten benchmark parts in four views at once: no errors, every visible line with its source.
TEST(DrawingViews, BenchmarkParts) {
    int lines = 0, unknown = 0;
    for (const QFileInfo& file : QDir(QStringLiteral(BL_BENCH_PARTS)).entryInfoList({QStringLiteral("*.blpart")})) {
        doc::LoadedPart part = doc::loadPart(file.filePath());
        ASSERT_TRUE(part.ok) << part.error.toStdString();
        doc::rebuild(part.model);
        std::vector<kernel::NamedShape> bodies;
        for (const doc::Body& b : part.model.bodies) {
            bodies.push_back(b.named);
        }
        std::vector<std::future<Projection>> views;
        for (const Orientation o : {Orientation::Front, Orientation::Top, Orientation::Right, Orientation::Isometric}) {
            views.push_back(std::async(std::launch::async, [&bodies, o] { return project(bodies, axesOf(o)); }));
        }
        for (std::future<Projection>& v : views) {
            const Projection p = v.get();
            EXPECT_TRUE(p.error.empty()) << file.fileName().toStdString() << ": " << p.error;
            EXPECT_GE(p.lines.size(), 4u) << file.fileName().toStdString();
            for (const ViewLine& l : p.lines) {
                if (l.kind == LineKind::Visible) {
                    ++lines;
                    unknown += l.edge.IsNull() ? 1 : 0;
                }
            }
        }
    }
    EXPECT_GT(lines, 350);
    EXPECT_LE(unknown * 100, lines) << unknown << " of " << lines << " visible lines have no edge";
}
