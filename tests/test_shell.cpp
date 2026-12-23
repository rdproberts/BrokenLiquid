// Shell: the kernel operation, the feature in a part's history (references to the removed faces
// survive upstream edits), and saving it in a .blpart file.

#include "TimeLimits.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Features.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>

using namespace bl;
using sketch::P2;

namespace {

const gp_Ax3 kFront(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));

// The face of `shape` with the highest centroid Z.
TopoDS_Face topFace(const kernel::NamedShape& shape) {
    TopoDS_Face best;
    double z = -1e100;
    for (const auto& [face, name] : shape.faces) {
        const double c = kernel::signatureOf(face).centroid.Z();
        if (c > z) {
            z = c;
            best = face;
        }
    }
    return best;
}

int faceCount(const TopoDS_Shape& shape) {
    int n = 0;
    for (TopExp_Explorer ex(shape, TopAbs_FACE); ex.More(); ex.Next()) {
        ++n;
    }
    return n;
}

int namedWith(const kernel::NamedShape& shape, const std::string& prefix) {
    int n = 0;
    for (const auto& [face, name] : shape.faces) {
        n += name.rfind(prefix, 0) == 0 ? 1 : 0;
    }
    return n;
}

// A 40 x 30 x `depth` block extruded from a rectangle on the Front plane, then shelled 2 mm with
// its end cap open.
struct Part {
    doc::PartModel m;
    QUuid sketch, boss, shell;
};
Part makeShelledBlock(double depth = 10.0) {
    Part p;
    doc::SketchFeature s;
    s.name = s.planeName = QStringLiteral("Sketch1");
    s.plane = kFront;
    sketch::addRectangle(s.sketch, P2{0, 0}, P2{40, 30});
    p.sketch = s.id;
    doc::Feature entry;
    entry.id = s.id;
    entry.type = doc::FeatureType::Sketch;
    p.m.features.push_back(entry);
    p.m.sketches.push_back(std::move(s));

    doc::Feature boss;
    boss.type = doc::FeatureType::Extrude;
    boss.name = QStringLiteral("Extrude1");
    boss.body = QUuid::createUuid();
    boss.extrude.sketch = p.sketch;
    boss.extrude.depth = depth;
    p.boss = boss.id;
    p.m.features.push_back(boss);
    doc::rebuild(p.m);

    const kernel::NamedShape& body = p.m.bodies.front().named;
    doc::Feature shell;
    shell.type = doc::FeatureType::Shell;
    shell.name = QStringLiteral("Shell1");
    shell.shell.faces = {kernel::referenceTo(body, topFace(body))};
    shell.shell.thickness = 2.0;
    p.shell = shell.id;
    p.m.features.push_back(shell);
    doc::rebuild(p.m);
    return p;
}

double volumeOf(const doc::PartModel& m) { return kernel::computeStats(m.bodies.front().shape).volume; }

} // namespace

TEST(Shell, HollowsABoxInwards) {
    const kernel::NamedShape box = kernel::namedImport(BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape(), "Box");
    std::string error;
    const kernel::NamedShape r = kernel::shell(box, {topFace(box)}, 2.0, false, "S", &error);
    ASSERT_FALSE(r.isNull()) << error;
    const auto stats = kernel::computeStats(r.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_NEAR(stats.volume, 40.0 * 20.0 * 10.0 - 36.0 * 16.0 * 8.0, 1e-6);
    EXPECT_EQ(faceCount(r.shape), 11); // 5 outside, 5 walls inside, the rim
    EXPECT_EQ(namedWith(r, "S/Wall("), 5);
    EXPECT_EQ(namedWith(r, "S/Face"), 0); // every face has a name from the operation's history
    EXPECT_EQ(namedWith(r, "Box/"), 6);   // the open face's name stays on the rim
}

TEST(Shell, OutwardKeepsTheInside) {
    const kernel::NamedShape box = kernel::namedImport(BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape(), "Box");
    std::string error;
    const kernel::NamedShape r = kernel::shell(box, {topFace(box)}, 2.0, true, "S", &error);
    ASSERT_FALSE(r.isNull()) << error;
    EXPECT_NEAR(kernel::computeStats(r.shape).volume, 44.0 * 24.0 * 12.0 - 40.0 * 20.0 * 10.0, 1e-6);
}

TEST(Shell, RefusesBadInput) {
    const kernel::NamedShape box = kernel::namedImport(BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape(), "Box");
    std::string error;
    EXPECT_TRUE(kernel::shell(box, {}, 2.0, false, "S", &error).isNull());
    EXPECT_FALSE(error.empty());
    error.clear();
    EXPECT_TRUE(kernel::shell(box, {topFace(box)}, 0.0, false, "S", &error).isNull());
    EXPECT_FALSE(error.empty());
    error.clear();
    EXPECT_TRUE(kernel::shell(box, {topFace(box)}, 12.0, false, "S", &error).isNull()); // walls meet
    EXPECT_FALSE(error.empty());
}

TEST(Shell, CopesWithTangentFaces) {
    // A box with its vertical edges rounded: the walls meet the round faces tangentially, which
    // needs the fallback joins.
    const kernel::NamedShape box = kernel::namedImport(BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape(), "Box");
    std::vector<TopoDS_Edge> vertical;
    for (TopExp_Explorer ex(box.shape, TopAbs_EDGE); ex.More(); ex.Next()) {
        const kernel::EdgeSignature sig = kernel::edgeSignatureOf(TopoDS::Edge(ex.Current()));
        if (sig.straight && std::abs(sig.direction.Z()) > 0.999 &&
            std::none_of(vertical.begin(), vertical.end(), [&](const TopoDS_Edge& e) { return e.IsSame(ex.Current()); })) {
            vertical.push_back(TopoDS::Edge(ex.Current()));
        }
    }
    ASSERT_EQ(vertical.size(), 4u);
    std::string error;
    const kernel::NamedShape rounded = kernel::fillet(box, vertical, 5.0, "R", &error);
    ASSERT_FALSE(rounded.isNull()) << error;
    const kernel::NamedShape r = kernel::shell(rounded, {topFace(rounded)}, 1.5, false, "S", &error);
    ASSERT_FALSE(r.isNull()) << error;
    const auto before = kernel::computeStats(rounded.shape);
    const auto after = kernel::computeStats(r.shape);
    EXPECT_TRUE(after.valid);
    EXPECT_LT(after.volume, before.volume * 0.6);
    EXPECT_GT(namedWith(r, "S/Wall("), 0);
}

namespace {

// A 60 x 40 x 20 box with every edge rounded.
kernel::NamedShape roundedBox(double radius) {
    const kernel::NamedShape box = kernel::namedImport(BRepPrimAPI_MakeBox(60.0, 40.0, 20.0).Shape(), "Box");
    std::vector<TopoDS_Edge> edges;
    for (TopExp_Explorer ex(box.shape, TopAbs_EDGE); ex.More(); ex.Next()) {
        if (std::none_of(edges.begin(), edges.end(), [&](const TopoDS_Edge& e) { return e.IsSame(ex.Current()); })) {
            edges.push_back(TopoDS::Edge(ex.Current()));
        }
    }
    std::string error;
    kernel::NamedShape r = kernel::fillet(box, edges, radius, "R", &error);
    EXPECT_FALSE(r.isNull()) << error;
    return r;
}

// The volume of an a x b x c box with every edge rounded to r.
double roundedBoxVolume(double a, double b, double c, double r) {
    const double x = a - 2 * r, y = b - 2 * r, z = c - 2 * r;
    return x * y * z + 2 * r * (x * y + y * z + x * z) + std::numbers::pi * r * r * (x + y + z) +
           4.0 / 3.0 * std::numbers::pi * r * r * r;
}

} // namespace

// The top of a box rounded all round meets the rounds tangentially: OCCT's thick solid cannot open
// it, the shell by booleans can. The opening ends where the flat top did.
TEST(Shell, OpensAFaceBetweenRounds) {
    const kernel::NamedShape rounded = roundedBox(3.0);
    std::string error;
    const kernel::NamedShape in = kernel::shell(rounded, {topFace(rounded)}, 2.0, false, "S", &error);
    ASSERT_FALSE(in.isNull()) << error;
    EXPECT_TRUE(kernel::computeStats(in.shape).valid);
    EXPECT_NEAR(kernel::computeStats(in.shape).volume,
                roundedBoxVolume(60, 40, 20, 3) - roundedBoxVolume(56, 36, 16, 1) - 54.0 * 34.0 * 2.0, 1e-3);
    EXPECT_GT(namedWith(in, "S/Wall("), 0);
    EXPECT_EQ(namedWith(in, "S/Rim("), 4);
    EXPECT_EQ(namedWith(in, "S/Face"), 0);

    const kernel::NamedShape out = kernel::shell(rounded, {topFace(rounded)}, 2.0, true, "S", &error);
    ASSERT_FALSE(out.isNull()) << error;
    EXPECT_TRUE(kernel::computeStats(out.shape).valid);
    EXPECT_NEAR(kernel::computeStats(out.shape).volume,
                roundedBoxVolume(64, 44, 24, 5) - roundedBoxVolume(60, 40, 20, 3) - 54.0 * 34.0 * 2.0, 1e-3);
}

// Walls as thick as the rounds or thicker close up behind them, with sharp corners inside. A pin no
// thicker than its walls leaves nothing. At once: OCCT's offset of the whole body took minutes over a
// round it shrinks to nothing.
TEST(Shell, WallsThickerThanARoundAreSharpInside) {
    for (const double radius : {1.0, 2.0}) {
        const kernel::NamedShape rounded = roundedBox(radius);
        std::string error;
        const auto start = std::chrono::steady_clock::now();
        const kernel::NamedShape in = kernel::shell(rounded, {topFace(rounded)}, 2.0, false, "S", &error);
        ASSERT_FALSE(in.isNull()) << error;
        EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::duration<double>(bl::test::timeLimit(10.0)));
        EXPECT_TRUE(kernel::computeStats(in.shape).valid);
        EXPECT_NEAR(kernel::computeStats(in.shape).volume, roundedBoxVolume(60, 40, 20, radius) - 56.0 * 36.0 * 18.0, 1e-3);
    }
    const kernel::NamedShape pin = kernel::namedImport(BRepPrimAPI_MakeCylinder(2.0, 20.0).Shape(), "Pin");
    std::string error;
    EXPECT_TRUE(kernel::shell(pin, {topFace(pin)}, 2.0, false, "S", &error).isNull());
    EXPECT_NE(error.find("thicker than the radius of a curved face"), std::string::npos) << error;
}

// Long operations ask the stop check (the app: Esc held down) and fail saying they were stopped.
TEST(Shell, StopsWhenAsked) {
    struct Reset {
        ~Reset() { kernel::setStopCheck(nullptr); }
    } reset;
    kernel::setStopCheck([](double) { return true; });
    const kernel::NamedShape rounded = roundedBox(3.0);
    std::string error;
    EXPECT_TRUE(kernel::shell(rounded, {topFace(rounded)}, 2.0, false, "S", &error).isNull());
    EXPECT_EQ(error, "it was stopped (Esc)");
    error.clear();
    const kernel::NamedShape box = kernel::namedImport(BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape(), "Box");
    const kernel::NamedShape tool = kernel::namedImport(BRepPrimAPI_MakeBox(gp_Pnt(10, 10, 5), 5.0, 5.0, 10.0).Shape(), "Tool");
    EXPECT_TRUE(kernel::cut(box, tool, &error).isNull());
    EXPECT_EQ(error, "it was stopped (Esc)");

    kernel::setStopCheck(nullptr);
    EXPECT_FALSE(kernel::cut(box, tool, &error).isNull()) << error;
}

// Also while the surface of a round is worked out: the library's own maker does not look.
TEST(Shell, ARoundCanBeStopped) {
    struct Reset {
        ~Reset() { kernel::setStopCheck(nullptr); }
    } reset;
    const kernel::NamedShape pin = kernel::namedImport(BRepPrimAPI_MakeCylinder(10.0, 40.0).Shape(), "Pin");
    const kernel::NamedShape arm =
        kernel::namedImport(BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 20), gp::DX()), 6.0, 40.0).Shape(), "Arm");
    std::string error;
    const kernel::NamedShape both = kernel::fuse(pin, arm, &error);
    ASSERT_FALSE(both.isNull()) << error;
    std::vector<TopoDS_Edge> joint;
    for (TopExp_Explorer ex(both.shape, TopAbs_EDGE); ex.More() && joint.empty(); ex.Next()) {
        if (kernel::edgeName(both, TopoDS::Edge(ex.Current())).find("Pin") != std::string::npos &&
            kernel::edgeName(both, TopoDS::Edge(ex.Current())).find("Arm") != std::string::npos) {
            joint.push_back(TopoDS::Edge(ex.Current()));
        }
    }
    ASSERT_FALSE(joint.empty());
    static int asked;
    asked = 0;
    kernel::setStopCheck([](double) { return ++asked < 0; });
    EXPECT_FALSE(kernel::fillet(both, joint, 2.0, "R", &error).isNull()) << error;
    EXPECT_GT(asked, 2);

    asked = 0;
    kernel::setStopCheck([](double) { return ++asked >= 2; });
    EXPECT_TRUE(kernel::fillet(both, joint, 2.0, "R", &error).isNull());
    EXPECT_EQ(error, "it was stopped (Esc)");
}

TEST(Shell, FeatureFollowsUpstreamEdits) {
    Part p = makeShelledBlock();
    ASSERT_EQ(p.m.feature(p.shell)->state, doc::FeatureState::Ok) << p.m.feature(p.shell)->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m), 40.0 * 30.0 * 10.0 - 36.0 * 26.0 * 8.0, 1e-6);

    // A deeper block: the open face is still the end cap, found by name.
    p.m.feature(p.boss)->extrude.depth = 25.0;
    doc::rebuild(p.m);
    const doc::Feature* shell = p.m.feature(p.shell);
    EXPECT_EQ(shell->state, doc::FeatureState::Ok) << shell->message.toStdString();
    EXPECT_NEAR(volumeOf(p.m), 40.0 * 30.0 * 25.0 - 36.0 * 26.0 * 23.0, 1e-6);
    EXPECT_TRUE(kernel::computeStats(p.m.bodies.front().shape).valid);

    // Too thick for the block: an error on the feature, the block itself untouched.
    p.m.feature(p.shell)->shell.thickness = 20.0;
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.shell)->state, doc::FeatureState::Error);
    EXPECT_NEAR(volumeOf(p.m), 40.0 * 30.0 * 25.0, 1e-6);

    // No faces: the user is asked to pick some.
    p.m.feature(p.shell)->shell = {};
    doc::rebuild(p.m);
    EXPECT_EQ(p.m.feature(p.shell)->state, doc::FeatureState::Error);
}

TEST(Shell, SavesAndLoads) {
    Part p = makeShelledBlock();
    p.m.feature(p.shell)->shell.outward = true;
    p.m.feature(p.shell)->shell.thickness = 1.5;
    p.m.shellCount = 1;
    doc::rebuild(p.m);
    const double volume = volumeOf(p.m);
    EXPECT_NEAR(volume, 43.0 * 33.0 * 11.5 - 40.0 * 30.0 * 10.0, 1e-6);

    QTemporaryDir dir;
    const QString path = QDir(dir.path()).filePath(QStringLiteral("shell.blpart"));
    QString error;
    ASSERT_TRUE(doc::savePart(p.m, path, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::rebuild(loaded.model);
    const doc::Feature* shell = loaded.model.feature(p.shell);
    ASSERT_NE(shell, nullptr);
    EXPECT_EQ(shell->type, doc::FeatureType::Shell);
    EXPECT_TRUE(shell->shell == p.m.feature(p.shell)->shell);
    EXPECT_EQ(shell->state, doc::FeatureState::Ok);
    EXPECT_EQ(loaded.model.shellCount, 1);
    EXPECT_NEAR(volumeOf(loaded.model), volume, 1e-6);
}
