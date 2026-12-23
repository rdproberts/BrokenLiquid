#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/Motion.h"
#include "bench/BenchAssemblies.h"
#include "doc/Rebuild.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <QFile>
#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bl;
using namespace bl::assembly;

TEST(Motion, GearedCamBenchmarkAndPlayback) {
    QTemporaryDir folder;
    auto fixture = bench::drivenCam(folder.path());
    ASSERT_TRUE(fixture.problems.empty());
    auto& m = fixture.model;
    PartCache cache;
    rebuild(m, cache, folder.path());
    auto& study = m.studies.front();
    study.result = recordMotion(m, study);
    const auto& r = *study.result;
    ASSERT_TRUE(r.stopped.isEmpty()) << r.stopped.toStdString();
    ASSERT_EQ(r.frames.size(), 360u);
    EXPECT_GT(std::abs(r.frames.front().poses.back().position.Y() -
                       r.frames[180].poses.back().position.Y()), 8);
    const auto a = motionValues(r, {MotionQuantity::Angle, m.components[1].id});
    const auto b = motionValues(r, {MotionQuantity::Angle, m.components[2].id});
    ASSERT_EQ(a.size(), r.frames.size());
    EXPECT_NEAR(std::abs(a.back()), 360, 1e-4);
    for (size_t i = 0; i < a.size(); ++i) {
        ASSERT_NEAR(a[i], -2 * b[i], 1e-4);
    }
    const auto file = folder.filePath(QStringLiteral("motion.blasm"));
    ASSERT_TRUE(saveAssembly(m, file));
    auto opened = loadAssembly(file);
    ASSERT_TRUE(opened.ok) << opened.error.toStdString();
    ASSERT_EQ(opened.model.studies.size(), 1u);
    const auto& back = opened.model.studies.front();
    ASSERT_TRUE(back.result);
    EXPECT_EQ(back.motors, study.motors);
    ASSERT_EQ(back.result->frames.size(), r.frames.size());
    ASSERT_TRUE(restoreFrame(opened.model, *back.result, 123));
    for (size_t i = 0; i < m.components.size(); ++i) {
        EXPECT_EQ(opened.model.components[i].placement, r.frames[123].poses[i]);
    }
    const auto csv = folder.filePath(QStringLiteral("frames.csv"));
    ASSERT_TRUE(exportMotionCsv(m, r, csv));
    QFile input(csv);
    ASSERT_TRUE(input.open(QIODevice::ReadOnly));
    const QByteArray text = input.readAll();
    EXPECT_EQ(text.count('\n'), 361);
    EXPECT_TRUE(text.startsWith("time_s,contact," + m.components[0].name.toUtf8() + ".x_mm,")) << text.left(80).toStdString();

    // The recording says when the assembly is not what it was made from any more.
    rebuild(opened.model, cache, folder.path());
    auto& again = *opened.model.studies.front().result;
    AssemblyModel asMade = loadAssembly(file).model;
    rebuild(asMade, cache, folder.path());
    EXPECT_FALSE(outOfDate(asMade, again));
    AssemblyModel moved = asMade;
    moved.components.back().placement.position.SetX(moved.components.back().placement.position.X() + 0.5);
    EXPECT_TRUE(outOfDate(moved, again));
    AssemblyModel mated = asMade;
    mated.mates.back().suppressed = true;
    EXPECT_TRUE(outOfDate(mated, again));
    AssemblyModel fewer = asMade;
    deleteComponents(fewer, {fewer.components.back().id});
    EXPECT_TRUE(outOfDate(fewer, again));
}

namespace {
MateRef plane(const Component& c, int index) {
    MateRef r;
    r.component = c.id;
    r.kind = MateRef::Kind::Plane;
    r.plane = index;
    return r;
}

Component part(double x, bool fixed, std::initializer_list<TopoDS_Shape> shapes) {
    auto p = std::make_shared<doc::PartModel>();
    for (const auto& shape : shapes) {
        doc::addImport(*p, shape, QStringLiteral("Stock"), {});
    }
    doc::rebuild(*p);
    Component c;
    c.part = p;
    c.fixed = fixed;
    c.placement.position.SetX(x);
    return c;
}

MateRef journal(const Component& c, size_t i) {
    const auto& shape = c.part->bodies.at(i).named;
    for (const auto& [face, name] : shape.faces) {
        if (BRepAdaptor_Surface(face).GetType() == GeomAbs_Cylinder) {
            MateRef r;
            r.component = c.id;
            r.face = kernel::referenceTo(shape, face);
            return r;
        }
    }
    return {};
}

Mate& join(AssemblyModel& m, MateType type, MateRef a, MateRef b) {
    auto& mate = m.mates.emplace_back();
    mate.type = type;
    mate.refs = {a, b};
    return mate;
}
} // namespace

TEST(Motion, SliderCrank) {
    const auto pin = [](double x) {
        return BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, 0, 0), gp::DZ()), 2, 5).Shape();
    };
    const auto base = part(0, true, {pin(0)});
    const auto crank = part(0, false, {pin(0), pin(10)});
    const auto link = part(10, false, {pin(0), pin(40)});
    const auto slider = part(50, false, {pin(0)});
    AssemblyModel m;
    m.components = {base, crank, link, slider};
    const auto hinge = join(m, MateType::Hinge, journal(base, 0), journal(crank, 0)).id;
    join(m, MateType::Concentric, journal(crank, 1), journal(link, 0));
    join(m, MateType::Concentric, journal(link, 1), journal(slider, 0));
    for (const auto* c : {&crank, &link, &slider}) {
        join(m, MateType::Coincident, plane(base, 0), plane(*c, 0));
    }
    join(m, MateType::Coincident, plane(base, 1), plane(slider, 1));
    solve(m);
    MotionStudy study;
    study.name = QStringLiteral("Crank");
    study.fps = 24;
    study.seconds = 1;
    auto& motor = study.motors.emplace_back();
    motor.mate = hinge;
    motor.expression = QStringLiteral("360*t");
    const auto r = recordMotion(m, study);
    ASSERT_TRUE(r->stopped.isEmpty()) << r->stopped.toStdString();
    ASSERT_EQ(r->frames.size(), 25u);
    for (const auto& frame : r->frames) {
        double a = frame.time * 2 * std::numbers::pi;
        double y = 10 * std::sin(a);
        EXPECT_NEAR(frame.poses[3].position.X(), 10 * std::cos(a) + std::sqrt(1600 - y*y), 1e-4);
    }
}

TEST(Motion, TableAndStop) {
    const auto block = BRepPrimAPI_MakeBox(4, 4, 4).Shape();
    const auto base = part(0, true, {block});
    const auto slider = part(6, false, {block});
    const auto stop = part(20, true, {block});
    AssemblyModel m;
    m.components = {base, slider, stop};
    join(m, MateType::Coincident, plane(base, 0), plane(slider, 0));
    join(m, MateType::Coincident, plane(base, 1), plane(slider, 1));
    join(m, MateType::Distance, plane(base, 2), plane(slider, 2)).value = 6;
    solve(m);
    MotionStudy study;
    study.name = QStringLiteral("Travel");
    study.fps = 4;
    study.seconds = 1;
    auto& motor = study.motors.emplace_back();
    motor.mate = m.mates[0].id;
    EXPECT_FALSE(motorError(m, motor).isEmpty());
    motor.mate = m.mates.back().id;
    motor.keys = {{0, 6}, {0.5, 30}, {1, 10}};
    motor.smooth = true;
    const auto free = recordMotion(m, study);
    ASSERT_TRUE(free->stopped.isEmpty()) << free->stopped.toStdString();
    EXPECT_NEAR(free->frames[2].poses[1].position.X(), 30, 1e-5);
    study.solids = {slider.id, stop.id};
    const auto limited = recordMotion(m, study);
    ASSERT_TRUE(limited->stopped.isEmpty()) << limited->stopped.toStdString();
    for (int i : {1, 2, 3}) {
        EXPECT_TRUE(limited->frames[i].contact);
        EXPECT_NEAR(limited->frames[i].poses[1].position.X(), 16, 2e-4);
    }
    EXPECT_NEAR(limited->frames.back().poses[1].position.X(), 10, 1e-5);
    EXPECT_NEAR(m.components[1].placement.position.X(), 6, 1e-5);

    auto second = part(6, false, {block});
    second.placement.position.SetY(20);
    m.components.push_back(second);
    auto& independent = study.motors.emplace_back();
    independent.mate = join(m, MateType::Distance, plane(base, 2), plane(second, 2)).id;
    m.mates.back().value = independent.start = 6;
    independent.speed = 8;
    solve(m);
    auto both = recordMotion(m, study);
    ASSERT_TRUE(both->stopped.isEmpty()) << both->stopped.toStdString();
    EXPECT_NEAR(both->frames[2].poses[1].position.X(), 16, 2e-4);
    EXPECT_NEAR(both->frames[2].poses[3].position.X(), 10, 1e-5);
}
