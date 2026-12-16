// Closed meshes back as bodies with true faces (PLAN.md 12.1): parts written as STL, OBJ or 3MF and
// read again have their planes, cylinders and cones, can be filleted, and measure as the part did.

#include "kernel/Export.h"
#include "kernel/Import.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRepFilletAPI_MakeFillet.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <BRep_Tool.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <chrono>
#include <filesystem>
#include <gp_Ax2.hxx>
#include <gtest/gtest.h>
#include <map>
#include <numbers>

namespace fs = std::filesystem;
using namespace bl::kernel;

namespace {

fs::path testDir() {
    const fs::path dir = fs::temp_directory_path() / "bl_tests" / "mesh-solid";
    fs::create_directories(dir);
    return dir;
}

// The first solid of `shape` written as `extension` and read back.
TopoDS_Shape roundTrip(const TopoDS_Shape& shape, const char* extension,
                       MeshQuality quality = MeshQuality::Normal) {
    const fs::path file = testDir() / (std::string("part.") + extension);
    ExportOptions options;
    options.quality = quality;
    const ExportResult out =
        exportBodies({ExportBody{"Part", detachedCopy(shape)}}, file, *exportFormatFor(file), options);
    EXPECT_TRUE(out.ok) << out.error;
    const ImportResult in = importFile(file);
    EXPECT_TRUE(in.ok) << in.error;
    for (const ImportedRoot& root : in.roots) {
        for (TopExp_Explorer it(root.shape, TopAbs_SOLID); it.More(); it.Next()) {
            return it.Current();
        }
    }
    ADD_FAILURE() << "no solid came back";
    return {};
}

std::map<GeomAbs_SurfaceType, int> faceKinds(const TopoDS_Shape& shape) {
    std::map<GeomAbs_SurfaceType, int> kinds;
    for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
        ++kinds[BRepAdaptor_Surface(TopoDS::Face(it.Current())).GetType()];
    }
    return kinds;
}

double volumeOf(const TopoDS_Shape& shape) {
    return massProperties(shape, 0).volume;
}

// A plate with a countersunk hole through it and a round boss on top.
TopoDS_Shape plate() {
    TopoDS_Shape s = BRepPrimAPI_MakeBox(60.0, 40.0, 10.0).Shape();
    s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20, 20, -1), gp::DZ()), 6.0, 12.0).Shape())
            .Shape();
    s = BRepAlgoAPI_Cut(s, BRepPrimAPI_MakeCone(gp_Ax2(gp_Pnt(20, 20, 7), gp::DZ()), 6.0, 10.0, 4.0).Shape())
            .Shape();
    s = BRepAlgoAPI_Fuse(s, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(45, 20, 10), gp::DZ()), 8.0, 12.0).Shape())
            .Shape();
    return s;
}

} // namespace

TEST(MeshSolid, PlanesCylindersAndConesComeBack) {
    const TopoDS_Shape original = plate();
    for (const char* extension : {"stl", "obj", "3mf"}) {
        SCOPED_TRACE(extension);
        const TopoDS_Shape back = roundTrip(original, extension);
        ASSERT_FALSE(back.IsNull());
        EXPECT_TRUE(BRepCheck_Analyzer(back).IsValid());
        std::map<GeomAbs_SurfaceType, int> kinds = faceKinds(back);
        EXPECT_EQ(kinds[GeomAbs_Cylinder], 2); // the hole and the boss
        EXPECT_EQ(kinds[GeomAbs_Cone], 1);     // the countersink
        EXPECT_EQ(kinds[GeomAbs_Plane], 7);    // the plate's six sides and the boss's top
        EXPECT_EQ(kinds.size(), 3u);
        // The true faces measure as the part did, not as its facets.
        EXPECT_NEAR(volumeOf(back), volumeOf(original), 1e-3 * volumeOf(original));
    }
}

TEST(MeshSolid, ItCanBeFilleted) {
    const TopoDS_Shape back = roundTrip(plate(), "stl");
    ASSERT_FALSE(back.IsNull());
    // Round the foot of the boss: the circle where it meets the plate's top.
    // One edge of it is enough: the round runs on round the circle.
    BRepFilletAPI_MakeFillet fillet(back);
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> edges;
    TopExp::MapShapes(back, TopAbs_EDGE, edges);
    int circles = 0;
    for (int i = 1; i <= edges.Extent(); ++i) {
        double first = 0, last = 0;
        const Handle(Geom_Curve) c = BRep_Tool::Curve(TopoDS::Edge(edges(i)), first, last);
        const gp_Pnt mid = c.IsNull() ? gp_Pnt() : c->Value((first + last) / 2);
        if (!c.IsNull() && std::abs(mid.Z() - 10) < 1e-3 &&
            std::abs(mid.Distance(gp_Pnt(45, 20, 10)) - 8) < 1e-3) {
            if (circles++ == 0) {
                fillet.Add(2.0, TopoDS::Edge(edges(i)));
            }
        }
    }
    ASSERT_GE(circles, 1);
    fillet.Build();
    ASSERT_TRUE(fillet.IsDone());
    EXPECT_TRUE(BRepCheck_Analyzer(fillet.Shape()).IsValid());
    // The ring the round adds: the corner's spandrel swept round the boss, 8 to 10 mm from its axis.
    const double spandrel = 4 - std::numbers::pi;
    const double added = volumeOf(fillet.Shape()) - volumeOf(back);
    EXPECT_GT(added, spandrel * 2 * std::numbers::pi * 8);
    EXPECT_LT(added, spandrel * 2 * std::numbers::pi * 10);
}

TEST(MeshSolid, RoundedEdgesAreCylinders) {
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(50.0, 30.0, 20.0).Shape();
    BRepFilletAPI_MakeFillet f(box);
    for (TopExp_Explorer it(box, TopAbs_EDGE); it.More(); it.Next()) {
        TopoDS_Vertex a, b;
        TopExp::Vertices(TopoDS::Edge(it.Current()), a, b);
        if (std::abs(BRep_Tool::Pnt(a).Z() - BRep_Tool::Pnt(b).Z()) > 1) {
            f.Add(6.0, TopoDS::Edge(it.Current())); // the four upright edges
        }
    }
    const TopoDS_Shape rounded = f.Shape();
    const TopoDS_Shape back = roundTrip(rounded, "stl", MeshQuality::Coarse);
    ASSERT_FALSE(back.IsNull());
    EXPECT_EQ(faceKinds(back)[GeomAbs_Cylinder], 4);
    EXPECT_EQ(faceKinds(back)[GeomAbs_Plane], 6);
    EXPECT_NEAR(volumeOf(back), volumeOf(rounded), 1e-3 * volumeOf(rounded));
}

TEST(MeshSolid, CrossingHolesAndFreeformStillMakeSolids) {
    // A hole across a round bar: the two cylinders meet along a curve that is not a circle.
    TopoDS_Shape bar = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 0), gp::DZ()), 20.0, 60.0).Shape();
    bar = BRepAlgoAPI_Cut(bar,
                          BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(-30, 0, 30), gp::DX()), 5.0, 60.0).Shape())
              .Shape();
    const TopoDS_Shape back = roundTrip(bar, "stl");
    ASSERT_FALSE(back.IsNull());
    EXPECT_TRUE(BRepCheck_Analyzer(back).IsValid());
    EXPECT_NEAR(volumeOf(back), volumeOf(bar), 0.01 * volumeOf(bar));

    // A ball: one sphere again.
    const TopoDS_Shape ball = BRepPrimAPI_MakeSphere(15.0).Shape();
    const auto start = std::chrono::steady_clock::now();
    const TopoDS_Shape round = roundTrip(ball, "stl");
    ASSERT_FALSE(round.IsNull());
    EXPECT_TRUE(BRepCheck_Analyzer(round).IsValid());
    EXPECT_EQ(faceKinds(round)[GeomAbs_Sphere], 1);
    EXPECT_NEAR(volumeOf(round), volumeOf(ball), 1e-3 * volumeOf(ball));
    EXPECT_LT(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count(), 5.0);

    // A torus is none of them: its facets stay, as a solid.
    const TopoDS_Shape ring = BRepPrimAPI_MakeTorus(20.0, 5.0).Shape();
    const TopoDS_Shape facets = roundTrip(ring, "stl", MeshQuality::Coarse);
    ASSERT_FALSE(facets.IsNull());
    EXPECT_TRUE(BRepCheck_Analyzer(facets).IsValid());
    EXPECT_NEAR(volumeOf(facets), volumeOf(ring), 0.05 * volumeOf(ring));
}
