// The ten benchmark parts of PLAN.md section 12, modelled through the document the way a user
// would (sketches, features, picked edges and faces). Each one checks that every feature builds,
// the solid is valid, the volume matches the hand calculation (or, for drafted and lofted shapes,
// a recorded value inside hand-worked bounds), an upstream edit still builds, and the part comes
// back the same from a file. This is the model-regression suite: kernel upgrades and feature
// changes that alter a benchmark part show up here.

#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "kernel/Import.h"
#include "bench/Acceptance.h"
#include "tests/TimeLimits.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cctype>
#include <chrono>
#include <cstdio>
#include <functional>
#include <numbers>
#include <string>
#include <vector>

using namespace bl;

namespace {

constexpr double kPi = std::numbers::pi;
constexpr int kFront = 0, kTop = 1, kRight = 2;

gp_Pnt middleOf(const BRepAdaptor_Curve& c) { return c.Value(0.5 * (c.FirstParameter() + c.LastParameter())); }

gp_Pnt centreOf(const TopoDS_Face& face) {
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    return props.CentreOfMass();
}

bool near(const gp_Pnt& p, double x, double y, double z, double tol = 1e-6) {
    return p.Distance(gp_Pnt(x, y, z)) < tol;
}

// A part built feature by feature, as the user would.
struct Part {
    doc::PartModel m;

    QUuid sketch(int plane, const std::function<void(sketch::Sketch&)>& draw, const QUuid& onPlane = {}) {
        doc::SketchFeature s;
        s.name = s.planeName = QStringLiteral("Sketch%1").arg(m.sketches.size() + 1);
        s.plane = doc::standardPlane(plane);
        s.onPlane = onPlane;
        draw(s.sketch);
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        m.sketches.push_back(std::move(s));
        return entry.id;
    }
    // A sketch on a model face, found again by name (`plane` is where the face is now).
    QUuid sketchOnFace(const kernel::FaceRef& face, const gp_Ax3& plane, const std::function<void(sketch::Sketch&)>& draw) {
        doc::SketchFeature s;
        s.name = s.planeName = QStringLiteral("Sketch%1").arg(m.sketches.size() + 1);
        s.plane = plane;
        s.face = face;
        draw(s.sketch);
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        m.sketches.push_back(std::move(s));
        return entry.id;
    }
    QUuid plane(int base, double distance) {
        return add(doc::FeatureType::Plane, [&](doc::Feature& f) {
            f.plane.base.standard = base;
            f.plane.distance = distance;
        });
    }
    QUuid add(doc::FeatureType type, const std::function<void(doc::Feature&)>& set) {
        doc::Feature f;
        f.type = type;
        f.name = QStringLiteral("F%1").arg(m.features.size() + 1);
        if (type == doc::FeatureType::Extrude || type == doc::FeatureType::Revolve || type == doc::FeatureType::Sweep ||
            type == doc::FeatureType::Loft) {
            f.body = QUuid::createUuid();
        }
        set(f);
        m.features.push_back(f);
        doc::rebuild(m);
        return f.id;
    }
    QUuid extrude(const QUuid& sketch, double depth, const std::function<void(doc::ExtrudeParams&)>& more = {}) {
        return add(doc::FeatureType::Extrude, [&](doc::Feature& f) {
            f.extrude.sketch = sketch;
            f.extrude.depth = depth;
            if (more) {
                more(f.extrude);
            }
        });
    }

    const kernel::NamedShape& named() const { return m.bodies.front().named; }
    kernel::EdgeRef edge(const std::function<bool(const BRepAdaptor_Curve&)>& want) const {
        for (TopExp_Explorer it(named().shape, TopAbs_EDGE); it.More(); it.Next()) {
            const TopoDS_Edge e = TopoDS::Edge(it.Current());
            if (want(BRepAdaptor_Curve(e))) {
                return kernel::edgeReferenceTo(named(), e);
            }
        }
        ADD_FAILURE() << "no such edge";
        return {};
    }
    std::vector<kernel::EdgeRef> edges(const std::function<bool(const BRepAdaptor_Curve&)>& want) const {
        std::vector<kernel::EdgeRef> out;
        std::vector<TopoDS_Shape> seen;
        for (TopExp_Explorer it(named().shape, TopAbs_EDGE); it.More(); it.Next()) {
            const TopoDS_Edge e = TopoDS::Edge(it.Current());
            if (std::any_of(seen.begin(), seen.end(), [&e](const TopoDS_Shape& s) { return s.IsSame(e); })) {
                continue;
            }
            seen.push_back(e);
            if (want(BRepAdaptor_Curve(e))) {
                out.push_back(kernel::edgeReferenceTo(named(), e));
            }
        }
        return out;
    }
    std::vector<kernel::FaceRef> faces(const std::function<bool(const BRepAdaptor_Surface&, const gp_Pnt&)>& want) const {
        std::vector<kernel::FaceRef> out;
        for (TopExp_Explorer it(named().shape, TopAbs_FACE); it.More(); it.Next()) {
            const TopoDS_Face f = TopoDS::Face(it.Current());
            if (want(BRepAdaptor_Surface(f), centreOf(f))) {
                out.push_back(kernel::referenceTo(named(), f));
            }
        }
        return out;
    }
    kernel::FaceRef face(const std::function<bool(const BRepAdaptor_Surface&, const gp_Pnt&)>& want) const {
        const std::vector<kernel::FaceRef> all = faces(want);
        EXPECT_EQ(all.size(), 1u);
        return all.empty() ? kernel::FaceRef{} : all.front();
    }

    double volume() const {
        double v = 0.0;
        for (const doc::Body& b : m.bodies) {
            v += kernel::computeStats(b.shape).volume;
        }
        return v;
    }
    // Every feature built (warnings are reported too: a benchmark part should build cleanly).
    void expectClean() const {
        for (const doc::Feature& f : m.features) {
            EXPECT_EQ(f.state, doc::FeatureState::Ok) << f.name.toStdString() << ": " << f.message.toStdString();
        }
        for (const doc::Body& b : m.bodies) {
            EXPECT_TRUE(kernel::computeStats(b.shape).valid);
        }
    }
    // Saved and loaded, the part rebuilds to the same bodies.
    void expectRoundTrip() const {
        QTemporaryDir dir;
        ASSERT_TRUE(dir.isValid());
        const QString file = QDir(dir.path()).filePath(QStringLiteral("benchmark.blpart"));
        QString error;
        ASSERT_TRUE(doc::savePart(m, file, &error)) << error.toStdString();
        doc::LoadedPart loaded = doc::loadPart(file);
        ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
        doc::rebuild(loaded.model);
        ASSERT_EQ(loaded.model.bodies.size(), m.bodies.size());
        double v = 0.0;
        for (const doc::Body& b : loaded.model.bodies) {
            v += kernel::computeStats(b.shape).volume;
        }
        EXPECT_NEAR(v, volume(), 1e-6 * volume());
        for (const doc::Feature& f : loaded.model.features) {
            EXPECT_EQ(f.state, doc::FeatureState::Ok) << f.name.toStdString() << ": " << f.message.toStdString();
        }
        if (!qgetenv("BL_EXTREMES").isEmpty()) {
            expectExtremesFailCleanly(file);
        }
        if (const QByteArray keep = qgetenv("BL_SAVE_BENCH_PARTS"); !keep.isEmpty()) {
            // BL_SAVE_BENCH_PARTS=<dir>: keep the part, named after its test, for the benchmark
            // runner (bench/parts, PLAN.md 11.3).
            const QString name = QString::fromStdString(kebab(testing::UnitTest::GetInstance()->current_test_info()->name()));
            const QString kept = QDir(QString::fromLocal8Bit(keep)).filePath(name + QStringLiteral(".blpart"));
            QFile::remove(kept);
            EXPECT_TRUE(QFile::copy(file, kept)) << kept.toStdString();
        }
    }

    // LBracketWithHolesAndFillets -> l-bracket-with-holes-and-fillets
    static std::string kebab(const std::string& camel) {
        std::string out;
        for (size_t i = 0; i < camel.size(); ++i) {
            const char c = camel[i];
            const bool upper = std::isupper(static_cast<unsigned char>(c));
            const bool afterLower = i > 0 && !std::isupper(static_cast<unsigned char>(camel[i - 1]));
            const bool beforeLower = i + 1 < camel.size() && std::islower(static_cast<unsigned char>(camel[i + 1]));
            if (upper && i > 0 && (afterLower || beforeLower)) {
                out += '-';
            }
            out += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        }
        return out;
    }

    // BL_EXTREMES=1: every number of every feature in the saved file set in turn to extreme values
    // (zero, negative, tiny, huge); each part opens and rebuilds, with errors where the value does
    // not work, in reasonable time. Slow (hundreds of rebuilds a part), so not part of the suite.
    void expectExtremesFailCleanly(const QString& file) const {
        using nlohmann::json;
        std::vector<std::pair<QString, QByteArray>> others;
        json model;
        {
            QZipReader zip(file);
            for (const QZipReader::FileInfo& info : zip.fileInfoList()) {
                if (!info.isFile) {
                    continue;
                }
                if (info.filePath == QLatin1String("model.json")) {
                    model = json::parse(zip.fileData(info.filePath).toStdString());
                } else {
                    others.emplace_back(info.filePath, zip.fileData(info.filePath));
                }
            }
        }
        std::vector<std::string> paths; // JSON pointers to the numbers of the features
        std::function<void(const json&, const std::string&)> collect = [&](const json& j, const std::string& at) {
            if (j.is_number()) {
                paths.push_back(at);
            } else if (j.is_object()) {
                for (const auto& item : j.items()) {
                    collect(item.value(), at + "/" + item.key());
                }
            } else if (j.is_array()) {
                for (size_t i = 0; i < j.size(); ++i) {
                    collect(j[i], at + "/" + std::to_string(i));
                }
            }
        };
        collect(model.at("features"), "/features");
        const double values[] = {0.0, -1.0, 1e-300, 1e-9, 1e9, 1e300, -1e300, 2147483647.0};
        const QString damaged = file + QStringLiteral(".extreme.blpart");
        double slowest = 0.0;
        std::string slowestCase;
        for (const std::string& path : paths) {
            for (const double v : values) {
                json changed = model;
                changed[json::json_pointer(path)] = v;
                {
                    QZipWriter zip(damaged);
                    for (const auto& [name, bytes] : others) {
                        zip.addFile(name, bytes);
                    }
                    zip.addFile(QStringLiteral("model.json"), QByteArray::fromStdString(changed.dump()));
                }
                char value[32];
                std::snprintf(value, sizeof value, "%g", v);
                const std::string what = path + " = " + value;
                std::fprintf(stderr, "extreme %s\n", what.c_str());
                const auto start = std::chrono::steady_clock::now();
                doc::LoadedPart loaded = doc::loadPart(damaged);
                if (loaded.ok) {
                    doc::rebuild(loaded.model);
                    for (const doc::Body& b : loaded.model.bodies) {
                        kernel::computeStats(b.shape);
                    }
                }
                const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
                EXPECT_LT(seconds, test::timeLimit(10.0)) << what;
                if (seconds > slowest) {
                    slowest = seconds;
                    slowestCase = what;
                }
            }
        }
        std::printf("[ extremes ] %zu numbers x %zu values, slowest %.3f s (%s)\n", paths.size(), std::size(values),
                    slowest, slowestCase.c_str());
    }
};

double hole(double diameter, double length) { return kPi * diameter * diameter / 4.0 * length; }

// Material a fillet of radius r removes from a convex edge of length l (or adds in a concave one).
double filletArea(double r) { return r * r - kPi * r * r / 4.0; }

// The slot of the mounting plate: centres 10 apart along X at y = 15, 6 wide.
void slot(sketch::Sketch& s, double x) {
    s.addLine(x, 12, x + 10, 12);
    s.addArc(x + 10, 15, x + 10, 12, x + 10, 18);
    s.addLine(x + 10, 18, x, 18);
    s.addArc(x, 15, x, 18, x, 12);
}

void lProfile(sketch::Sketch& s) {
    s.addLine(0, 0, 60, 0);
    s.addLine(60, 0, 60, 10);
    s.addLine(60, 10, 10, 10);
    s.addLine(10, 10, 10, 40);
    s.addLine(10, 40, 0, 40);
    s.addLine(0, 40, 0, 0);
}

} // namespace

// Phase 8. Each case uses the benchmark's build and hand checks.
class BenchmarkPartsAcceptance : public testing::TestWithParam<const char*> {};

TEST_P(BenchmarkPartsAcceptance, Phase8) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto result = bench::acceptance(QString::fromLatin1(GetParam()), dir.path());
    ASSERT_TRUE(result.error.isEmpty()) << result.error.toStdString();
    if (QLatin1String(GetParam()) == QLatin1String("plate")) {
        RecordProperty("editSeconds", std::to_string(result.editSeconds));
        EXPECT_LT(result.editSeconds, bl::test::kPlateEditSeconds);
    }
}
INSTANTIATE_TEST_SUITE_P(Models, BenchmarkPartsAcceptance,
                         testing::Values("threads", "bracket", "bottle", "housing", "weld", "rows", "mesh", "plate"),
                         [](const auto& info) { return std::string(info.param); });

// 1. L-bracket with holes and fillets.
TEST(BenchmarkParts, LBracketWithHolesAndFillets) {
    Part p;
    const QUuid profile = p.sketch(kFront, lProfile);
    const QUuid boss = p.extrude(profile, 20.0);
    // The inside corner (a concave edge along Z at x = y = 10) and the outer top corner of the
    // upright (convex, at x = 0, y = 40).
    const kernel::EdgeRef inside = p.edge([](const BRepAdaptor_Curve& c) {
        return c.GetType() == GeomAbs_Line && near(middleOf(c), 10, 10, 10);
    });
    const kernel::EdgeRef outside = p.edge([](const BRepAdaptor_Curve& c) {
        return c.GetType() == GeomAbs_Line && near(middleOf(c), 0, 40, 10);
    });
    const QUuid fillet = p.add(doc::FeatureType::Fillet, [&](doc::Feature& f) {
        f.fillet.edges = {inside, outside};
        f.fillet.radius = 5.0;
    });
    // Two holes down through the foot, from a plane on its top.
    const QUuid top = p.plane(kTop, 10.0);
    const QUuid points = p.sketch(
        kTop,
        [](sketch::Sketch& s) {
            s.addPoint(35, -10); // the Top plane's sketch Y is -Z
            s.addPoint(50, -10);
        },
        top);
    p.add(doc::FeatureType::Hole, [&](doc::Feature& f) {
        f.hole.sketch = points;
        f.hole.diameter = 6.6;
    });
    ASSERT_EQ(p.m.bodies.size(), 1u);
    p.expectClean();
    // The inside fillet adds what the outside one takes away.
    auto expected = [](double depth) { return 900.0 * depth - 2 * hole(6.6, 10.0); };
    EXPECT_NEAR(p.volume(), expected(20.0), 1e-6 * expected(20.0));

    // Deeper: the fillets follow their edges, the holes stay in the foot.
    p.m.feature(boss)->extrude.depth = 30.0;
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_NEAR(p.volume(), expected(30.0), 1e-6 * expected(30.0));
    EXPECT_EQ(p.m.feature(fillet)->fillet.edges.size(), 2u);
    p.expectRoundTrip();
}

// 2. Flanged shaft: revolved, with chamfers.
TEST(BenchmarkParts, FlangedShaftRevolvedWithChamfers) {
    Part p;
    const QUuid profile = p.sketch(kFront, [](sketch::Sketch& s) {
        const sketch::Id axis = s.addLine(0, 0, 80, 0);
        s.curve(axis)->construction = true;
        s.addLine(0, 0, 80, 0);
        s.addLine(80, 0, 80, 10);
        s.addLine(80, 10, 8, 10);
        s.addLine(8, 10, 8, 30);
        s.addLine(8, 30, 0, 30);
        s.addLine(0, 30, 0, 0);
    });
    const QUuid shaft = p.add(doc::FeatureType::Revolve, [&](doc::Feature& f) { f.revolve.sketch = profile; });
    ASSERT_EQ(p.m.bodies.size(), 1u) << p.m.feature(shaft)->message.toStdString();
    const auto circleAt = [](double x, double r) {
        return [x, r](const BRepAdaptor_Curve& c) {
            return c.GetType() == GeomAbs_Circle && std::abs(c.Circle().Radius() - r) < 1e-6 &&
                   std::abs(c.Circle().Location().X() - x) < 1e-6;
        };
    };
    const kernel::EdgeRef end = p.edge(circleAt(80, 10));
    const kernel::EdgeRef flangeBack = p.edge(circleAt(0, 30));
    const kernel::EdgeRef flangeFront = p.edge(circleAt(8, 30));
    const QUuid chamfer = p.add(doc::FeatureType::Chamfer, [&](doc::Feature& f) {
        f.chamfer.edges = {end, flangeBack, flangeFront};
        f.chamfer.distance = 1.0;
    });
    p.expectClean();
    // Pappus: a 1 x 1 corner off a ring of radius r takes 2 pi (r - 1/3) * 1/2.
    const auto ring = [](double r) { return kPi * (r - 1.0 / 3.0); };
    const double expected = kPi * (30.0 * 30.0 * 8.0 + 10.0 * 10.0 * 72.0) - ring(10.0) - 2 * ring(30.0);
    EXPECT_NEAR(p.volume(), expected, 1e-6 * expected);

    // A bigger chamfer is an edit of the same edges.
    p.m.feature(chamfer)->chamfer.distance = 2.0;
    doc::rebuild(p.m);
    p.expectClean();
    const auto ring2 = [](double r) { return 2 * kPi * (r - 2.0 / 3.0) * 2.0; };
    const double expected2 = kPi * (30.0 * 30.0 * 8.0 + 10.0 * 10.0 * 72.0) - ring2(10.0) - 2 * ring2(30.0);
    EXPECT_NEAR(p.volume(), expected2, 1e-6 * expected2);
    p.expectRoundTrip();
}

// 3. Shelled enclosure with draft and bosses.
TEST(BenchmarkParts, ShelledEnclosureWithDraftAndBosses) {
    Part p;
    const QUuid profile = p.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, {0, 0}, {80, 50}); });
    const QUuid box = p.extrude(profile, 30.0);
    const kernel::FaceRef bottom = p.face([](const BRepAdaptor_Surface& s, const gp_Pnt& c) {
        return s.GetType() == GeomAbs_Plane && std::abs(c.Z()) < 1e-6;
    });
    const std::vector<kernel::FaceRef> sides = p.faces([](const BRepAdaptor_Surface& s, const gp_Pnt& c) {
        return s.GetType() == GeomAbs_Plane && std::abs(c.Z() - 15.0) < 1e-6;
    });
    ASSERT_EQ(sides.size(), 4u);
    p.add(doc::FeatureType::Draft, [&](doc::Feature& f) {
        f.draft.neutral = bottom;
        f.draft.faces = sides;
        f.draft.angle = 3.0;
    });
    const kernel::FaceRef top = p.face([](const BRepAdaptor_Surface& s, const gp_Pnt& c) {
        return s.GetType() == GeomAbs_Plane && std::abs(c.Z() - 30.0) < 1e-6;
    });
    const QUuid shell = p.add(doc::FeatureType::Shell, [&](doc::Feature& f) {
        f.shell.faces = {top};
        f.shell.thickness = 2.0;
    });
    // Four screw bosses standing on the floor (z = 2).
    const QUuid floor = p.plane(kFront, 2.0);
    const QUuid bosses = p.sketch(
        kFront,
        [](sketch::Sketch& s) {
            for (const auto& [x, y] : {std::pair{12.0, 12.0}, {68.0, 12.0}, {12.0, 38.0}, {68.0, 38.0}}) {
                s.addCircle(x, y, 4.0);
            }
        },
        floor);
    p.extrude(bosses, 15.0);
    ASSERT_EQ(p.m.bodies.size(), 1u);
    p.expectClean();

    // Bounds: the shell leaves a floor and four walls 2 thick, a little less than those of the
    // undrafted box; the bosses add 4 pi 4^2 15.
    const double bossVolume = 4.0 * kPi * 16.0 * 15.0;
    const double v = p.volume();
    EXPECT_GT(v, bossVolume + 2.0 * (80.0 * 50.0) * 0.8);
    EXPECT_LT(v, bossVolume + 2.0 * (80.0 * 50.0 + 2.0 * 30.0 * (80.0 + 50.0)));
    const double recorded = v;

    // Thicker walls build too and weigh more.
    p.m.feature(shell)->shell.thickness = 3.0;
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_GT(p.volume(), recorded);
    p.m.feature(shell)->shell.thickness = 2.0;
    p.m.feature(box)->extrude.depth = 35.0; // taller: the draft, shell and bosses follow
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_GT(p.volume(), recorded);
    p.expectRoundTrip();
}

// 4. Mounting plate with a linear pattern of slots.
TEST(BenchmarkParts, MountingPlateWithLinearPatternOfSlots) {
    Part p;
    const QUuid profile = p.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, {0, 0}, {100, 60}); });
    const QUuid plate = p.extrude(profile, 5.0);
    const QUuid slotSketch = p.sketch(kFront, [](sketch::Sketch& s) { slot(s, 10.0); });
    const QUuid cut = p.extrude(slotSketch, 5.0, [](doc::ExtrudeParams& e) {
        e.cut = true;
        e.end = doc::EndCondition::ThroughAll;
    });
    const QUuid pattern = p.add(doc::FeatureType::Pattern, [&](doc::Feature& f) {
        f.pattern.type = doc::PatternType::Linear;
        f.pattern.features = {cut};
        f.pattern.direction = doc::standardAxis(0);
        f.pattern.spacing = 20.0;
        f.pattern.count = 4;
        f.pattern.useDirection2 = true;
        f.pattern.direction2 = doc::standardAxis(1);
        f.pattern.spacing2 = 30.0;
        f.pattern.count2 = 2;
    });
    ASSERT_EQ(p.m.bodies.size(), 1u);
    p.expectClean();
    const double slotArea = 10.0 * 6.0 + kPi * 9.0;
    EXPECT_NEAR(p.volume(), 100.0 * 60.0 * 5.0 - 8.0 * slotArea * 5.0, 1e-6 * 30000.0);

    // One left out, then a thicker plate: every slot still goes through.
    p.m.feature(pattern)->pattern.skip = {5};
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_NEAR(p.volume(), 100.0 * 60.0 * 5.0 - 7.0 * slotArea * 5.0, 1e-6 * 30000.0);
    p.m.feature(plate)->extrude.depth = 8.0;
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_NEAR(p.volume(), 100.0 * 60.0 * 8.0 - 7.0 * slotArea * 8.0, 1e-6 * 48000.0);
    p.expectRoundTrip();
}

// 5. Flange with a circular pattern of holes.
TEST(BenchmarkParts, FlangeWithCircularHolePattern) {
    Part p;
    const QUuid profile = p.sketch(kFront, [](sketch::Sketch& s) {
        s.addCircle(0, 0, 50.0);
        s.addCircle(0, 0, 15.0);
    });
    p.extrude(profile, 10.0);
    const QUuid top = p.plane(kFront, 10.0);
    const QUuid point = p.sketch(kFront, [](sketch::Sketch& s) { s.addPoint(35, 0); }, top);
    const QUuid drill = p.add(doc::FeatureType::Hole, [&](doc::Feature& f) {
        f.hole.sketch = point;
        f.hole.diameter = 8.0;
    });
    const QUuid pattern = p.add(doc::FeatureType::Pattern, [&](doc::Feature& f) {
        f.pattern.type = doc::PatternType::Circular;
        f.pattern.features = {drill};
        f.pattern.direction = doc::standardAxis(2);
        f.pattern.count = 6;
    });
    ASSERT_EQ(p.m.bodies.size(), 1u);
    p.expectClean();
    const auto expected = [](int holes) { return kPi * (2500.0 - 225.0) * 10.0 - holes * hole(8.0, 10.0); };
    EXPECT_NEAR(p.volume(), expected(6), 1e-6 * expected(6));

    // Eight holes, driven by an equation on the pattern's count.
    p.m.equations.push_back({p.m.feature(pattern)->name + QStringLiteral(".Count"), QStringLiteral("8")});
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_EQ(p.m.feature(pattern)->pattern.count, 8);
    EXPECT_NEAR(p.volume(), expected(8), 1e-6 * expected(8));
    p.expectRoundTrip();
}

// 6. Lofted handle.
TEST(BenchmarkParts, LoftedHandle) {
    Part p;
    const QUuid base = p.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, {-10, -5}, {10, 5}); });
    const QUuid midPlane = p.plane(kFront, 40.0);
    const QUuid middle = p.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(0, 0, 6.0); }, midPlane);
    const QUuid endPlane = p.plane(kFront, 80.0);
    const QUuid end = p.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, {-10, -5}, {10, 5}); }, endPlane);
    const QUuid loft = p.add(doc::FeatureType::Loft, [&](doc::Feature& f) { f.loft.profiles = {base, middle, end}; });
    ASSERT_EQ(p.m.bodies.size(), 1u) << p.m.feature(loft)->message.toStdString();
    p.expectClean();
    // Smooth: between a waist of the circle all the way (80 pi 36) and a box of the ends (80 * 200).
    const double v = p.volume();
    EXPECT_GT(v, 80.0 * kPi * 36.0);
    EXPECT_LT(v, 80.0 * 200.0);
    // Ruled: two straight-sided pieces, each blending a 20 x 10 rectangle into the circle.
    p.m.feature(loft)->loft.ruled = true;
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_GT(p.volume(), 80.0 * kPi * 36.0);
    EXPECT_LT(p.volume(), 80.0 * 200.0);
    // A longer handle.
    p.m.feature(endPlane)->plane.distance = 100.0;
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_GT(p.volume(), v);
    p.expectRoundTrip();
}

// 7. Swept tube.
TEST(BenchmarkParts, SweptTube) {
    Part p;
    // The rail: up the Y axis 40, a quarter turn of radius 20, then 40 along X.
    const QUuid path = p.sketch(kFront, [](sketch::Sketch& s) {
        s.addLine(0, 0, 0, 40);
        s.addArc(20, 40, 20, 60, 0, 40);
        s.addLine(20, 60, 60, 60);
    });
    // The tube section, square to the start of the rail: outside radius 5, wall 1.
    const QUuid section = p.sketch(kTop, [](sketch::Sketch& s) {
        s.addCircle(0, 0, 5.0);
        s.addCircle(0, 0, 4.0);
    });
    const QUuid sweep = p.add(doc::FeatureType::Sweep, [&](doc::Feature& f) {
        f.sweep.profile = section;
        f.sweep.path = path;
    });
    ASSERT_EQ(p.m.bodies.size(), 1u) << p.m.feature(sweep)->message.toStdString();
    p.expectClean();
    const double area = kPi * (25.0 - 16.0);
    EXPECT_NEAR(p.volume(), area * (80.0 + 10.0 * kPi), 1e-5 * area * 111.0);
    p.expectRoundTrip();
}

// 8. Mirrored symmetrical bracket.
TEST(BenchmarkParts, MirroredSymmetricalBracket) {
    Part p;
    // The right half: a base 30 x 10 with an upright 10 wide at its outer end.
    const QUuid half = p.sketch(kFront, [](sketch::Sketch& s) {
        s.addLine(0, 0, 30, 0);
        s.addLine(30, 0, 30, 40);
        s.addLine(30, 40, 20, 40);
        s.addLine(20, 40, 20, 10);
        s.addLine(20, 10, 0, 10);
        s.addLine(0, 10, 0, 0);
    });
    const QUuid boss = p.extrude(half, 15.0);
    const QUuid mirror = p.add(doc::FeatureType::Mirror, [&](doc::Feature& f) {
        f.mirror.plane.standard = kRight; // x = 0
    });
    ASSERT_EQ(p.m.bodies.size(), 1u) << p.m.feature(mirror)->message.toStdString();
    p.expectClean();
    EXPECT_NEAR(p.volume(), 2.0 * 600.0 * 15.0, 1e-6 * 18000.0);
    // Symmetric: the centre of mass on the mirror plane.
    GProp_GProps props;
    BRepGProp::VolumeProperties(p.m.bodies.front().shape, props);
    EXPECT_NEAR(props.CentreOfMass().X(), 0.0, 1e-6);

    // A fillet on the half before the mirror shows on both sides.
    const kernel::EdgeRef corner = [&] {
        Part probe;
        probe.m = p.m;
        probe.m.features.erase(probe.m.features.end() - 1); // without the mirror
        doc::rebuild(probe.m);
        return probe.edge([](const BRepAdaptor_Curve& c) {
            return c.GetType() == GeomAbs_Line && near(middleOf(c), 20, 10, 7.5);
        });
    }();
    doc::Feature fillet;
    fillet.type = doc::FeatureType::Fillet;
    fillet.name = QStringLiteral("Fillet1");
    fillet.fillet.edges = {corner};
    fillet.fillet.radius = 4.0;
    p.m.features.insert(p.m.features.end() - 1, fillet);
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_NEAR(p.volume(), 2.0 * (600.0 + filletArea(4.0)) * 15.0, 1e-6 * 18000.0);
    p.m.feature(boss)->extrude.depth = 20.0;
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_NEAR(p.volume(), 2.0 * (600.0 + filletArea(4.0)) * 20.0, 1e-6 * 24000.0);
    p.expectRoundTrip();
}

// 9. Counterbored and countersunk holes.
TEST(BenchmarkParts, CounterboreAndCountersinkHoles) {
    Part p;
    const QUuid profile = p.sketch(kFront, [](sketch::Sketch& s) { sketch::addRectangle(s, {0, 0}, {80, 40}); });
    const QUuid block = p.extrude(profile, 20.0);
    kernel::FaceRef endCap;
    endCap.name = doc::namingKey(block) + "/EndCap";
    const gp_Ax3 topPlane(gp_Pnt(0, 0, 20), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));
    const QUuid cbPoints = p.sketchOnFace(endCap, topPlane, [](sketch::Sketch& s) {
        s.addPoint(15, 10);
        s.addPoint(15, 30);
    });
    p.add(doc::FeatureType::Hole, [&](doc::Feature& f) {
        f.hole.sketch = cbPoints;
        f.hole.type = doc::HoleType::Counterbore; // 6.6, 11 x 6.4 deep
    });
    const QUuid cskPoints = p.sketchOnFace(endCap, topPlane, [](sketch::Sketch& s) {
        s.addPoint(65, 10);
        s.addPoint(65, 30);
    });
    const QUuid csk = p.add(doc::FeatureType::Hole, [&](doc::Feature& f) {
        f.hole.sketch = cskPoints;
        f.hole.type = doc::HoleType::Countersink; // 6.6, 13.7 at 90 degrees
    });
    ASSERT_EQ(p.m.bodies.size(), 1u);
    p.expectClean();
    const auto counterbore = [](double depth) { return hole(6.6, depth) + hole(11.0, 6.4) - hole(6.6, 6.4); };
    const auto countersink = [](double depth) {
        const double R = 13.7 / 2.0, r = 3.3, h = R - r; // 90 degrees: as deep as it is wide
        return hole(6.6, depth) + kPi * h / 3.0 * (R * R + R * r + r * r) - kPi * r * r * h;
    };
    const auto expected = [&](double depth) { return 80.0 * 40.0 * depth - 2 * counterbore(depth) - 2 * countersink(depth); };
    EXPECT_NEAR(p.volume(), expected(20.0), 1e-6 * expected(20.0));

    // A thicker block: the sketches follow the top face up, so the holes start from it again.
    p.m.feature(block)->extrude.depth = 25.0;
    doc::rebuild(p.m);
    EXPECT_NEAR(p.m.sketch(cbPoints)->plane.Location().Z(), 25.0, 1e-9);
    p.expectClean();
    EXPECT_NEAR(p.volume(), expected(25.0), 1e-6 * expected(25.0));
    // A 100 degree countersink is a different cone: less material goes.
    p.m.feature(csk)->hole.countersinkAngle = 100.0;
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_GT(p.volume(), expected(25.0));
    p.expectRoundTrip();
}

// 10. An imported STEP part with features added.
TEST(BenchmarkParts, ImportedStepPartWithAddedFeatures) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const std::filesystem::path step = QDir(dir.path()).filePath(QStringLiteral("block.step")).toStdWString();
    std::string error;
    ASSERT_TRUE(kernel::exportStep(BRepPrimAPI_MakeBox(60.0, 40.0, 20.0).Shape(), step, &error)) << error;
    const kernel::ImportResult imported = kernel::importStep(step);
    ASSERT_TRUE(imported.ok) << imported.error;
    ASSERT_EQ(imported.roots.size(), 1u);

    Part p;
    p.add(doc::FeatureType::Import, [&](doc::Feature& f) {
        f.body = QUuid::createUuid();
        f.import.shape = imported.roots.front().shape;
        f.import.sourceFile = QStringLiteral("block.step");
    });
    ASSERT_EQ(p.m.bodies.size(), 1u);
    EXPECT_NEAR(p.volume(), 48000.0, 1e-6 * 48000.0);
    // A bore through the middle and the four upright edges rounded.
    const QUuid circle = p.sketch(kFront, [](sketch::Sketch& s) { s.addCircle(30, 20, 5.0); });
    p.extrude(circle, 10.0, [](doc::ExtrudeParams& e) {
        e.cut = true;
        e.end = doc::EndCondition::ThroughAll;
    });
    const std::vector<kernel::EdgeRef> uprights = p.edges([](const BRepAdaptor_Curve& c) {
        const gp_Pnt mid = middleOf(c); // the box's corners, not the bore's seam
        return c.GetType() == GeomAbs_Line && std::abs(c.Line().Direction().Z()) > 0.999 &&
               (std::abs(mid.X()) < 1e-6 || std::abs(mid.X() - 60.0) < 1e-6) &&
               (std::abs(mid.Y()) < 1e-6 || std::abs(mid.Y() - 40.0) < 1e-6);
    });
    ASSERT_EQ(uprights.size(), 4u);
    const QUuid fillet = p.add(doc::FeatureType::Fillet, [&](doc::Feature& f) {
        f.fillet.edges = uprights;
        f.fillet.radius = 3.0;
    });
    p.expectClean();
    const double expected = 48000.0 - hole(10.0, 20.0) - 4.0 * filletArea(3.0) * 20.0;
    EXPECT_NEAR(p.volume(), expected, 1e-6 * expected);
    p.m.feature(fillet)->fillet.radius = 5.0;
    doc::rebuild(p.m);
    p.expectClean();
    EXPECT_NEAR(p.volume(), 48000.0 - hole(10.0, 20.0) - 4.0 * filletArea(5.0) * 20.0, 1e-6 * expected);
    p.expectRoundTrip();
}
