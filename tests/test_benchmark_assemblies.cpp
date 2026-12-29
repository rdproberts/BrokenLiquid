// The benchmark assemblies of PLAN.md section 12 (Phase 4 exit criterion: fully mated and moving
// correctly) and the open-time metric for a 200-component assembly (PLAN.md 11.2).

#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyDocument.h"
#include "assembly/Context.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/Interference.h"
#include "assembly/MateGeometry.h"
#include "bench/BenchAssemblies.h"
#include "bench/Acceptance.h"
#include "tests/TimeLimits.h"

#include <QDir>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <numbers>

using namespace bl;
using assembly::AssemblyModel;
using assembly::Component;
using assembly::MateType;

namespace {

struct Opened {
    QTemporaryDir dir;
    AssemblyModel model;
    assembly::PartCache cache;

    explicit Opened(bench::BenchAssembly (*make)(const QString&)) {
        bench::BenchAssembly made = make(dir.path());
        for (const std::string& p : made.problems) {
            ADD_FAILURE() << p;
        }
        model = std::move(made.model);
        assembly::rebuild(model, cache, dir.path());
    }
    const Component& component(size_t i) const { return model.components.at(i); }
};

gp_Pnt at(const Component& c, double x, double y, double z) { return gp_Pnt(x, y, z).Transformed(c.placement.trsf()); }

void expectAt(const gp_Pnt& p, double x, double y, double z, const char* what) {
    EXPECT_LT(p.Distance(gp_Pnt(x, y, z)), 1e-6) << what << " at " << p.X() << ", " << p.Y() << ", " << p.Z();
}

// Every component found and every mate holding, none adding nothing.
void expectFullyMated(const AssemblyModel& m) {
    for (const Component& c : m.components) {
        EXPECT_EQ(c.state, assembly::ComponentState::Ok) << c.name.toStdString() << ": " << c.message.toStdString();
    }
    for (const assembly::Mate& mate : m.mates) {
        EXPECT_EQ(mate.state, assembly::MateState::Ok) << mate.name.toStdString() << ": " << mate.message.toStdString();
        EXPECT_FALSE(mate.warning) << mate.name.toStdString() << ": " << mate.message.toStdString();
    }
}

// The parts fit: they touch, but none runs into another.
void expectNoInterference(const AssemblyModel& m, const char* when) {
    const assembly::InterferenceResult result = assembly::findInterferences(m);
    EXPECT_GT(result.pairs, 0);
    EXPECT_EQ(result.failed, 0);
    for (const assembly::Interference& i : result.found) {
        ADD_FAILURE() << m.component(i.first)->name.toStdString() << " and " << m.component(i.second)->name.toStdString()
                      << " share " << i.volume << " mm3 " << when;
    }
}

// Saved and opened again (with nothing cached), it comes back where it was.
void expectRoundTrip(Opened& a) {
    const QString path = a.dir.filePath(QStringLiteral("benchmark.blasm"));
    QString error;
    ASSERT_TRUE(assembly::saveAssembly(a.model, path, &error)) << error.toStdString();
    assembly::LoadedAssembly loaded = assembly::loadAssembly(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    assembly::PartCache cache;
    assembly::rebuild(loaded.model, cache, a.dir.path());
    expectFullyMated(loaded.model);
    ASSERT_EQ(loaded.model.components.size(), a.model.components.size());
    for (size_t i = 0; i < a.model.components.size(); ++i) {
        const gp_Pnt was = at(a.model.components[i], 1, 2, 3);
        const gp_Pnt is = at(loaded.model.components[i], 1, 2, 3);
        EXPECT_LT(was.Distance(is), 1e-6) << a.model.components[i].name.toStdString();
    }
}

double distanceToLine(const gp_Pnt& p, const gp_Pnt& on, const gp_Dir& d) {
    const gp_Vec v(on, p);
    return v.Crossed(gp_Vec(d)).Magnitude();
}

} // namespace

// Phase 8. Each case uses the benchmark's build and hand checks.
class BenchmarkAssembliesAcceptance : public testing::TestWithParam<const char*> {};

TEST_P(BenchmarkAssembliesAcceptance, Phase8) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto result = bench::acceptance(QString::fromLatin1(GetParam()), dir.path());
    ASSERT_TRUE(result.error.isEmpty()) << result.error.toStdString();
}
INSTANTIATE_TEST_SUITE_P(Models, BenchmarkAssembliesAcceptance,
                         testing::Values("gears", "vice", "bolted"),
                         [](const auto& info) { return std::string(info.param); });

TEST(Context, TenLinkedPlatesFollowAndRefuseLoops) {
    QTemporaryDir dir;
    auto made = bench::linkedPlates(dir.path());
    for (const auto& error : made.problems) {
        ADD_FAILURE() << error;
    }
    auto& m = made.model;
    ASSERT_EQ(m.components.size(), 10u);
    assembly::PartCache cache;
    assembly::rebuild(m, cache, dir.path());
    EXPECT_TRUE(bench::changeFirstPlate(m, cache, 55));
    auto first = *m.components.front().part;
    doc::ExternalReference r;
    r.source = m.components.back().id;
    r.standard = 0;
    // A new sketch after the base can follow the last plate. Its own support cannot.
    EXPECT_TRUE(assembly::addReference(m, m.components.front(), first, r).isEmpty());
    auto last = *m.components.back().part;
    r.feature = last.sketches.front().id;
    r.source = m.components.back().id;
    EXPECT_TRUE(assembly::addReference(m, m.components.back(), last, r).contains("circular"));
    EXPECT_EQ(last.external, m.components.back().part->external);
}

TEST(Context, TheOutlinesOfAFaceFollowHolesMadeLater) {
    QTemporaryDir dir;
    const auto box = [](double width) {
        doc::Feature f;
        f.type = doc::FeatureType::Primitive;
        f.name = QStringLiteral("Box1");
        f.primitive.kind = doc::PrimitiveKind::Box;
        f.primitive.width = width;
        f.primitive.depth = 30;
        f.primitive.height = 5;
        return f;
    };
    assembly::AssemblyModel m;
    const auto add = [&](const char* name, const std::shared_ptr<doc::PartModel>& part) {
        assembly::Component c;
        c.name = QString::fromLatin1(name);
        c.file = dir.filePath(c.name + QStringLiteral(".blpart"));
        c.fileId = part->fileId;
        c.fixed = true;
        c.part = part;
        m.components.push_back(c);
    };
    auto body = std::make_shared<doc::PartModel>();
    body->features.push_back(box(40));
    doc::rebuild(*body);
    add("Body", body);
    // A gasket on the body's top: its sketch is that face, whatever edges it has.
    const auto& shape = body->bodies.front().named;
    const auto top = shape.find(doc::namingKey(body->features.back().id) + "/EndCap");
    ASSERT_EQ(top.size(), 1u);
    auto gasket = std::make_shared<doc::PartModel>();
    assembly::Component owner;
    doc::ExternalReference support;
    support.source = m.components[0].id;
    support.face = kernel::referenceTo(shape, top.front());
    ASSERT_EQ(assembly::addReference(m, owner, *gasket, support).toStdString(), "");
    doc::ExternalReference outline;
    outline.kind = doc::ExternalReference::Kind::Projection;
    outline.feature = support.feature;
    outline.source = support.source;
    outline.face = support.face;
    ASSERT_EQ(assembly::addReference(m, owner, *gasket, outline).toStdString(), "");
    auto& f = gasket->features.emplace_back();
    f.type = doc::FeatureType::Extrude;
    f.name = QStringLiteral("Extrude1");
    f.extrude.sketch = support.feature;
    f.extrude.depth = 2;
    doc::rebuild(*gasket);
    ASSERT_EQ(gasket->bodies.size(), 1u);
    EXPECT_NEAR(kernel::computeStats(gasket->bodies.front().shape).volume, 40 * 30 * 2, 1e-6);
    add("Gasket", gasket);
    m.components.back().id = owner.id;
    for (const auto& c : m.components) {
        ASSERT_TRUE(doc::savePart(*c.part, c.file));
    }
    const auto gasketVolume = [&] {
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        const auto& made = m.components[1].part;
        EXPECT_TRUE(made && made->bodies.size() == 1);
        return made && made->bodies.size() == 1 ? kernel::computeStats(made->bodies.front().shape).volume : 0.0;
    };
    // A hole and another width: both arrive, and leave again.
    doc::Feature hole;
    hole.type = doc::FeatureType::Primitive;
    hole.name = QStringLiteral("Cylinder1");
    hole.primitive.kind = doc::PrimitiveKind::Cylinder;
    hole.primitive.diameter = 10;
    hole.primitive.height = 5;
    hole.primitive.cut = true;
    auto drilled = *body;
    drilled.features.front().primitive.width = 50;
    drilled.features.push_back(hole);
    doc::rebuild(drilled);
    ASSERT_TRUE(doc::savePart(drilled, m.components[0].file));
    EXPECT_NEAR(gasketVolume(), (50 * 30 - std::numbers::pi * 25) * 2, 1e-4);
    drilled.features.pop_back();
    doc::rebuild(drilled);
    ASSERT_TRUE(doc::savePart(drilled, m.components[0].file));
    EXPECT_NEAR(gasketVolume(), 50 * 30 * 2, 1e-6);
}

TEST(Context, FreezeCatchUpBreakSaveAndUndo) {
    QTemporaryDir dir;
    auto m = bench::linkedPlates(dir.path()).model;
    ASSERT_EQ(m.components.size(), 10u);
    m.components.resize(2);
    const auto file = dir.filePath("pair.blasm");
    ASSERT_TRUE(assembly::saveAssembly(m, file));
    auto loaded = assembly::loadAssembly(file);
    ASSERT_TRUE(loaded.ok);
    assembly::PartCache cache;
    assembly::AssemblyDocument a("Stack", loaded.model, cache, file);
    auto open = [&](int i) {
        const auto& c = a.model().components[i];
        auto p = std::make_unique<doc::Document>(doc::DocumentType::Part, c.name, *c.part);
        p->setFilePath(c.file);
        a.watchPart(*p);
        return p;
    };
    auto base = open(0), lid = open(1);
    const auto width = [&](double w) {
        ASSERT_TRUE(base->transact("Width", [&](auto& part) {
            part.features.front().primitive.width = w;
            return true;
        }));
    };
    const auto check = [&](double w) {
        ASSERT_EQ(lid->model().bodies.size(), 1u);
        EXPECT_NEAR(kernel::computeStats(lid->model().bodies.front().shape).volume, w * 30 * 5, 1e-5);
    };
    const auto alter = [&](bool freeze, bool remove) {
        ASSERT_TRUE(lid->transact("References", [&](auto& part) {
            return assembly::changeReference(part, {}, freeze, remove, &a.model()).isEmpty();
        }));
    };
    width(50);
    a.regenerate(); // neither document has saved its new width
    EXPECT_DOUBLE_EQ(base->model().features.front().primitive.width, 50);
    check(50);
    alter(true, false);
    width(60);
    check(50);
    alter(false, false);
    check(60);
    const auto path = dir.filePath("lid.blpart");
    ASSERT_TRUE(doc::savePart(lid->model(), path));
    auto alone = doc::loadPart(path);
    ASSERT_TRUE(alone.ok);
    doc::rebuild(alone.model);
    ASSERT_EQ(alone.model.external.size(), 2u);
    EXPECT_EQ(assembly::referenceState(alone.model.external.front()), "Out of context");
    EXPECT_NEAR(kernel::computeStats(alone.model.bodies.at(0).shape).volume, 60 * 30 * 5, 1e-5);
    alter(false, true);
    width(75);
    check(60);
    EXPECT_TRUE(lid->model().external.empty());
    lid->undo();
    check(75);
    EXPECT_EQ(lid->model().external.size(), 2u);
}

TEST(BenchmarkAssemblies, HingeTurnsOnItsPin) {
    Opened a(bench::hingeAssembly);
    expectFullyMated(a.model);
    expectNoInterference(a.model, "as mated");
    ASSERT_EQ(a.model.components.size(), 3u);
    const Component& other = a.component(1);
    const Component& pin = a.component(2);
    expectAt(at(other, 10, 0, 1.5), 30, 0, 1.5, "second leaf's knuckle axis");
    expectAt(at(other, 20, 0, 1.5), 20, 0, 1.5, "second leaf's knuckle end");
    expectAt(at(pin, 0, 0, 0), 0, 0, 1.5, "pin end");
    expectAt(at(pin, 40, 0, 0), 40, 0, 1.5, "pin end");
    EXPECT_EQ(a.component(0).freedom, 0);
    EXPECT_EQ(other.freedom, 1);
    EXPECT_EQ(pin.freedom, 1);

    // Dragging the second leaf's far corner up swings it about the hinge's axis, nothing else.
    const gp_Pnt corner(0, 33, 3);
    const gp_Pnt before = at(other, corner.X(), corner.Y(), corner.Z());
    const gp_Pnt axis(0, 0, 1.5);
    assembly::solve(a.model, assembly::Drag{other.id, corner, gp_Pnt(40, -10, 40)});
    const gp_Pnt after = at(a.component(1), corner.X(), corner.Y(), corner.Z());
    EXPECT_NEAR(after.X(), before.X(), 1e-6);
    EXPECT_NEAR(distanceToLine(after, axis, gp::DX()), distanceToLine(before, axis, gp::DX()), 1e-6);
    EXPECT_GT(after.Z(), before.Z() + 10.0); // it did swing up
    expectAt(at(a.component(1), 10, 0, 1.5), 30, 0, 1.5, "knuckle axis after the swing");
    expectFullyMated(a.model);
    expectRoundTrip(a);

    // An angle mate between the leaves' flat sides holds the hinge open, and turns it as it changes.
    const auto flatSide = [&a](size_t i) {
        const doc::Body& body = a.component(i).part->bodies.front();
        for (const auto& [face, name] : body.named.faces) {
            const std::optional<gp_Pln> p = kernel::planeOfFace(face);
            if (p && p->Axis().Direction().IsEqual(gp::DZ(), 1e-9) && std::abs(p->Location().Z() - 3.0) < 1e-6) {
                assembly::MateRef ref;
                ref.component = a.component(i).id;
                ref.face = kernel::referenceTo(body.named, face);
                return ref;
            }
        }
        ADD_FAILURE() << "the leaf has no flat side";
        return assembly::MateRef{};
    };
    assembly::Mate open;
    open.type = assembly::MateType::Angle;
    open.name = assembly::mateName(a.model, open.type);
    open.refs = {flatSide(1), flatSide(0)};
    open.value = 60.0;
    assembly::orient(a.model, open);
    a.model.mates.push_back(open);
    double tip = 0.0;
    for (const double degrees : {60.0, 75.0, 90.0, 110.0}) {
        a.model.mates.back().value = degrees;
        assembly::solve(a.model);
        expectFullyMated(a.model);
        EXPECT_EQ(a.component(1).freedom, 0); // the angle takes the hinge's last freedom
        expectAt(at(a.component(1), 10, 0, 1.5), 30, 0, 1.5, "knuckle axis at an angle");
        const double between = gp_Dir(0, 0, 1).Transformed(a.component(1).placement.trsf()).Angle(gp::DZ());
        EXPECT_NEAR(between * 180.0 / std::numbers::pi, degrees, 1e-6);
        const double height = at(a.component(1), corner.X(), corner.Y(), corner.Z()).Z();
        EXPECT_NE(height, tip);
        tip = height;
    }
}

TEST(BenchmarkAssemblies, ShaftTurnsInItsBearings) {
    Opened a(bench::shaftAssembly);
    expectFullyMated(a.model);
    expectNoInterference(a.model, "as mated");
    ASSERT_EQ(a.model.components.size(), 6u);
    expectAt(at(a.component(1), 0, 0, 0), 0, 45, 0, "left bearing");
    expectAt(at(a.component(2), 10, 0, 0), 120, 45, 0, "right bearing");
    expectAt(at(a.component(3), 0, 0, 0), -20, 45, 0, "shaft's left end");
    expectAt(at(a.component(3), 160, 0, 0), 140, 45, 0, "shaft's right end");
    expectAt(at(a.component(4), 0, 0, 0), -20, 45, 0, "left pulley");
    expectAt(at(a.component(5), 12, 0, 0), 140, 45, 0, "right pulley");
    for (size_t i = 1; i < a.model.components.size(); ++i) {
        EXPECT_EQ(a.component(i).freedom, 1) << a.component(i).name.toStdString(); // each turns about the shaft's axis
    }

    // A pulley pulled by its rim only turns; pulled along the shaft, it stays.
    const Component& pulley = a.component(4);
    const gp_Pnt rim(0, 25, 0);
    assembly::solve(a.model, assembly::Drag{pulley.id, rim, gp_Pnt(-20, 45, 40)});
    const gp_Pnt after = at(a.component(4), rim.X(), rim.Y(), rim.Z());
    EXPECT_NEAR(after.X(), -20.0, 1e-6);
    EXPECT_NEAR(distanceToLine(after, gp_Pnt(0, 45, 0), gp::DX()), 25.0, 1e-6);
    EXPECT_GT(after.Z(), 20.0);
    assembly::solve(a.model, assembly::Drag{pulley.id, rim, gp_Pnt(-80, 45, 40)});
    expectAt(at(a.component(4), 0, 0, 0), -20, 45, 0, "left pulley after a pull along the shaft");
    expectFullyMated(a.model);
    expectRoundTrip(a);
}

TEST(BenchmarkAssemblies, ViceJawSlidesAndHandleTurnsTheScrew) {
    Opened a(bench::viceAssembly);
    expectFullyMated(a.model);
    expectNoInterference(a.model, "as mated");
    ASSERT_EQ(a.model.components.size(), 10u);
    const Component& jaw = a.component(1);
    const double x = at(jaw, 0, 0, 0).X();
    expectAt(at(jaw, 0, 0, 0), x, 15, 0, "jaw corner");
    expectAt(at(jaw, 30, 40, 30), x + 30, 55, 30, "jaw corner");
    expectAt(at(a.component(2), 0, 0, 0), 0, 35, 0, "screw head");
    expectAt(at(a.component(2), 120, 0, 0), 120, 35, 0, "screw tip");
    // The handle may stand anywhere along its cross hole, but crosses the screw's axis at right angles.
    const gp_Pnt handleMiddle = at(a.component(3), 0, 0, 0);
    EXPECT_NEAR(handleMiddle.X(), -5.0, 1e-6);
    const gp_Vec handleAxis(handleMiddle, at(a.component(3), 0, 0, 10));
    EXPECT_NEAR(handleAxis.X(), 0.0, 1e-6);
    EXPECT_NEAR(distanceToLine(gp_Pnt(-5, 35, 0), handleMiddle, gp_Dir(handleAxis)), 0.0, 1e-6);
    expectAt(at(a.component(6), 0, 0, 0), 25, 25, 0, "fixed jaw plate");
    expectAt(at(a.component(7), 0, 0, 0), x, 25, 0, "sliding jaw plate");
    expectAt(at(a.component(8), 0, 0, 0), 29, 40, 18, "cap screw");
    expectAt(at(a.component(9), 0, 0, 0), 29, 40, -18, "cap screw");
    EXPECT_EQ(a.component(0).freedom, 0);
    EXPECT_EQ(jaw.freedom, 1);           // slides along the base
    EXPECT_EQ(a.component(2).freedom, 1); // the screw turns
    EXPECT_EQ(a.component(6).freedom, 0); // the fixed jaw's plate is held
    EXPECT_EQ(a.component(7).freedom, 1); // the sliding jaw's plate goes with it
    EXPECT_EQ(a.component(8).freedom, 1); // cap screws turn in their holes
    EXPECT_GE(a.component(3).freedom, 2); // the handle slides and turns in the screw, and goes round with it

    // Pull the jaw open: it slides along X, its plate with it, nothing else moves.
    const gp_Pnt grip(30, 40, 0);
    const gp_Pnt start = at(jaw, grip.X(), grip.Y(), grip.Z());
    assembly::solve(a.model, assembly::Drag{jaw.id, grip, start.Translated(gp_Vec(25, 30, 20))});
    const double moved = at(a.component(1), 0, 0, 0).X() - x;
    EXPECT_NEAR(moved, 25.0, 1e-6);
    expectAt(at(a.component(1), 30, 40, 30), x + 25 + 30, 55, 30, "jaw corner after the pull");
    expectAt(at(a.component(7), 0, 0, 0), x + 25, 25, 0, "sliding jaw plate after the pull");
    expectAt(at(a.component(6), 0, 0, 0), 25, 25, 0, "fixed jaw plate after the pull");

    // Swing the handle's end up: the screw turns with it and stays on its axis.
    const Component& handle = a.component(3);
    const gp_Pnt end(0, 0, 50);
    const gp_Pnt endBefore = at(handle, end.X(), end.Y(), end.Z());
    assembly::solve(a.model, assembly::Drag{handle.id, end, gp_Pnt(-5, 85, 0)});
    const gp_Pnt endAfter = at(a.component(3), end.X(), end.Y(), end.Z());
    EXPECT_GT(endAfter.Y(), endBefore.Y() + 20.0);
    expectAt(at(a.component(2), 0, 0, 0), 0, 35, 0, "screw head after the swing");
    expectAt(at(a.component(2), 120, 0, 0), 120, 35, 0, "screw tip after the swing");
    expectFullyMated(a.model);
    expectRoundTrip(a);
}

TEST(BenchmarkAssemblies, TwoHundredComponentsOpenQuickly) {
    QTemporaryDir dir;
    bench::BenchAssembly made = bench::largeAssembly(dir.path(), 200);
    for (const std::string& p : made.problems) {
        ADD_FAILURE() << p;
    }
    ASSERT_EQ(made.model.components.size(), 200u);
    const QString path = dir.filePath(QStringLiteral("large.blasm"));
    ASSERT_TRUE(assembly::saveAssembly(made.model, path));

    const auto started = std::chrono::steady_clock::now();
    assembly::LoadedAssembly loaded = assembly::loadAssembly(path);
    ASSERT_TRUE(loaded.ok);
    assembly::PartCache cache;
    assembly::rebuild(loaded.model, cache, dir.path());
    const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
    std::printf("200-component assembly (%zu mates) opened in %.3f s\n", loaded.model.mates.size(), seconds);
    EXPECT_LT(seconds, test::timeLimit(10.0)); // PLAN.md 11.2
    expectFullyMated(loaded.model);
    for (size_t i = 0; i < loaded.model.components.size(); i += 2) {
        const double x = 25.0 * static_cast<double>(i / 2);
        expectAt(at(loaded.model.components[i], 0, 0, 0), x, 0, 0, "plate");
        expectAt(at(loaded.model.components[i + 1], 0, 0, 0), x + 10, 0, 10, "pin");
    }
}

// PLAN.md 12: "bench vice exploded, with explode lines in its drawing" (the drawing in test_drawing.cpp).
TEST(BenchmarkAssemblies, ViceExplodesWithoutMovingItsComponents) {
    Opened assembled(bench::viceAssembly);
    Opened a(bench::explodedVice);
    expectFullyMated(a.model);
    ASSERT_EQ(a.model.components.size(), 10u);
    // Where the mates put them is the same exploded or not; only where they are shown moves.
    for (size_t i = 0; i < a.model.components.size(); ++i) {
        EXPECT_LT(at(a.component(i), 1, 2, 3).Distance(at(assembled.component(i), 1, 2, 3)), 1e-6) << i;
    }
    const auto shown = [&a](size_t i) { return gp_Pnt(0, 0, 0).Transformed(a.component(i).shown()); };
    const auto placed = [&a](size_t i) { return gp_Pnt(0, 0, 0).Transformed(a.component(i).placement.trsf()); };
    EXPECT_LT(a.component(0).exploded.Magnitude(), 1e-9); // the base stays
    EXPECT_LT(shown(2).Distance(placed(2).Translated(gp_Vec(-120, 0, 0))), 1e-6);         // the screw
    EXPECT_LT(shown(7).Distance(placed(7).Translated(gp_Vec(80, 0, 0))), 1e-6);           // the sliding jaw's plate
    EXPECT_LT(shown(6).Distance(placed(6).Translated(gp_Vec(0, 70, 0))), 1e-6);           // the fixed jaw's plate
    EXPECT_LT(shown(8).Distance(placed(8).Translated(gp_Vec(40, 70, 0))), 1e-6);          // a cap screw, after two steps
    ASSERT_EQ(a.model.explodeLines.size(), 11u);
    for (const assembly::ExplodeLine& l : a.model.explodeLines) {
        EXPECT_GT(l.from.Distance(l.to), 39.0);
    }
    // A cap screw's two lines join: the second starts where the first ends.
    std::vector<const assembly::ExplodeLine*> cap;
    for (const assembly::ExplodeLine& l : a.model.explodeLines) {
        if (l.component == a.component(8).id) {
            cap.push_back(&l);
        }
    }
    ASSERT_EQ(cap.size(), 2u);
    EXPECT_LT(cap[0]->to.Distance(cap[1]->from), 1e-6);
    expectNoInterference(assembled.model, "as mated");

    // Kept in the file, shown again when opened; collapsed, everything is back.
    expectRoundTrip(a);
    const QString path = a.dir.filePath(QStringLiteral("exploded.blasm"));
    ASSERT_TRUE(assembly::saveAssembly(a.model, path));
    assembly::LoadedAssembly loaded = assembly::loadAssembly(path);
    ASSERT_TRUE(loaded.ok);
    assembly::rebuild(loaded.model, a.cache, a.dir.path());
    EXPECT_EQ(loaded.model.exploded, a.model.exploded);
    ASSERT_EQ(loaded.model.explodedViews.size(), 1u);
    EXPECT_EQ(loaded.model.explodedViews[0].name.toStdString(), "Taken apart");
    EXPECT_EQ(loaded.model.explodedViews[0].steps, a.model.explodedViews[0].steps);
    EXPECT_EQ(loaded.model.explodeLines.size(), 11u);
    loaded.model.exploded = {};
    assembly::explode(loaded.model);
    EXPECT_TRUE(loaded.model.explodeLines.empty());
    for (const Component& c : loaded.model.components) {
        EXPECT_LT(c.exploded.Magnitude(), 1e-12) << c.name.toStdString();
    }

    // Dragging the sliding jaw while it is exploded moves it where it is shown.
    const Component& jaw = a.component(1);
    const gp_Pnt grip(30, 40, 0);
    const gp_Pnt before = grip.Transformed(jaw.shown());
    assembly::solve(a.model, assembly::Drag{jaw.id, grip, before.Translated(gp_Vec(10, 0, 0) - jaw.exploded)});
    EXPECT_LT(grip.Transformed(a.component(1).shown()).Distance(before.Translated(gp_Vec(10, 0, 0))), 1e-6);

    // A deleted component leaves its steps; a step with nothing left goes; a step whose direction is
    // gone says so and moves nothing.
    assembly::deleteComponents(a.model, {a.component(7).id});
    ASSERT_EQ(a.model.explodedViews[0].steps.size(), 4u);
    EXPECT_EQ(a.model.explodedViews[0].steps[1].components.size(), 1u);
    assembly::deleteComponents(a.model, {a.model.components.at(1).id}); // the sliding jaw
    EXPECT_EQ(a.model.explodedViews[0].steps.size(), 3u);
    a.model.explodedViews[0].steps[0].direction = assembly::MateRef{.kind = assembly::MateRef::Kind::Face,
                                                                    .component = QUuid::createUuid()};
    assembly::rebuild(a.model, a.cache, a.dir.path());
    EXPECT_TRUE(a.model.explodedViews[0].message.startsWith(QStringLiteral("Step 1:")))
        << a.model.explodedViews[0].message.toStdString();
    EXPECT_LT(a.model.components.at(1).exploded.Magnitude(), 1e-9); // the screw stays
    EXPECT_EQ(a.model.explodeLines.size(), 5u);
}

// PLAN.md 12.1: mechanical mates. Turning the vice's handle moves its jaw by the screw's pitch a turn.
TEST(BenchmarkAssemblies, ViceScrewDrivesTheJaw) {
    Opened a(bench::screwVice);
    expectFullyMated(a.model);
    ASSERT_EQ(a.model.mates.back().type, assembly::MateType::Screw);
    EXPECT_EQ(a.component(1).freedom, 1); // the jaw and the screw move together
    EXPECT_EQ(a.component(2).freedom, 1);
    const double x = at(a.component(1), 0, 0, 0).X();
    // The handle's end pulled round the screw's axis, a twelfth of a turn at a time.
    const gp_Pnt end(0, 0, 50);
    double turned = 0.0;
    for (int i = 0; i < 24; ++i) {
        const gp_Pnt now = at(a.component(3), end.X(), end.Y(), end.Z());
        gp_Trsf step;
        step.SetRotation(gp_Ax1(gp_Pnt(0, 35, 0), gp::DX()), std::numbers::pi / 6.0);
        assembly::solve(a.model, assembly::Drag{a.component(3).id, end, now.Transformed(step)});
        turned += std::numbers::pi / 6.0;
    }
    expectFullyMated(a.model);
    // Two turns: 3.5 mm along the screw, which way depends on the screw's hand.
    EXPECT_NEAR(std::abs(at(a.component(1), 0, 0, 0).X() - x), 3.5, 1e-3);
    expectAt(at(a.component(2), 0, 0, 0), 0, 35, 0, "screw head stays");
    expectRoundTrip(a);
}

TEST(BenchmarkAssemblies, CamTurnsAndItsFollowerRidesOnIt) {
    Opened a(bench::camFollower);
    expectFullyMated(a.model);
    expectNoInterference(a.model, "as mated");
    ASSERT_EQ(a.model.components.size(), 3u);
    EXPECT_EQ(a.component(1).freedom, 1); // the cam turns
    EXPECT_EQ(a.component(2).freedom, 2); // the roller spins on its pin, and rides up and down as the cam turns
    // The mate panel offers a slot for the pin and the slot's side, a cam for the cam's side and the
    // roller, and neither for the shaft in its bore.
    const auto offers = [&a](size_t mate, MateType type) {
        const std::vector<MateType> types = assembly::matesFor(a.model, a.model.mates[mate].refs[0], a.model.mates[mate].refs[1]);
        return std::find(types.begin(), types.end(), type) != types.end();
    };
    EXPECT_TRUE(offers(2, MateType::Slot));
    EXPECT_TRUE(offers(4, MateType::Cam));
    EXPECT_FALSE(offers(0, MateType::Slot));
    EXPECT_FALSE(offers(0, MateType::Cam));
    // Where the follower's centre is for the cam turned to `angle`: as high up the slot as keeps the
    // roller (5) on the cam (20 round the segment between its ends' centres).
    const auto expected = [](double angle) {
        const gp_XY nose(-10.0 * std::sin(angle), 10.0 * std::cos(angle));
        const auto away = [&nose](double y) {
            const gp_XY p(0.0, y);
            const double t = std::clamp(p.Dot(nose) / nose.SquareModulus(), 0.0, 1.0);
            return (p - nose * t).Modulus();
        };
        double low = std::max(0.0, nose.Y()), high = 60.0;
        for (int i = 0; i < 60; ++i) {
            (away(0.5 * (low + high)) < 25.0 ? low : high) = 0.5 * (low + high);
        }
        return 0.5 * (low + high);
    };
    const auto angle = [&a] {
        const gp_Vec x = gp_Vec(1, 0, 0).Transformed(a.component(1).placement.trsf());
        return std::atan2(x.Y(), x.X());
    };
    double lowest = 1e9, highest = -1e9;
    const gp_Pnt rim(20, 0, 3);
    for (int i = 0; i <= 36; ++i) {
        if (i > 0) { // the cam's rim pulled round its axis, 10 degrees at a time
            gp_Trsf step;
            step.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp::DZ()), std::numbers::pi / 18.0);
            const gp_Pnt now = at(a.component(1), rim.X(), rim.Y(), rim.Z());
            assembly::solve(a.model, assembly::Drag{a.component(1).id, rim, now.Transformed(step)});
        }
        const gp_Pnt centre = at(a.component(2), 0, 0, 0);
        EXPECT_NEAR(centre.X(), 0.0, 1e-6) << "in the slot at step " << i;
        EXPECT_NEAR(centre.Y(), expected(angle()), 1e-6) << "on the cam at step " << i;
        EXPECT_NEAR(centre.Z(), 6.0, 1e-6);
        lowest = std::min(lowest, centre.Y());
        highest = std::max(highest, centre.Y());
    }
    expectFullyMated(a.model);
    // A full turn takes it from the cam's round end on the shaft (25 up) to near the other's (35).
    EXPECT_NEAR(lowest, 25.0, 1e-6);
    EXPECT_GT(highest, 34.5);
    EXPECT_LE(highest, 35.0 + 1e-9);
    expectRoundTrip(a);
}

TEST(BenchmarkAssemblies, GearTrainTurnsTogetherAndMovesTheRack) {
    Opened a(bench::gearTrain);
    expectFullyMated(a.model);
    expectNoInterference(a.model, "as mated");
    ASSERT_EQ(a.model.components.size(), 5u);
    for (size_t i = 1; i < 5; ++i) {
        EXPECT_EQ(a.component(i).freedom, 1) << a.component(i).name.toStdString(); // all move as one
    }
    const auto angle = [&a](size_t i) {
        const gp_Vec x = gp_Vec(1, 0, 0).Transformed(a.component(i).placement.trsf());
        return std::atan2(x.Y(), x.X());
    };
    const std::array<double, 3> start{angle(1), angle(2), angle(3)};
    const double rack = at(a.component(4), 0, 0, 0).X();
    // The first gear's rim pulled round its axis by 90 degrees, 10 at a time.
    const gp_Pnt rim(10, 0, 2.5);
    for (int i = 0; i < 9; ++i) {
        const gp_Pnt now = at(a.component(1), rim.X(), rim.Y(), rim.Z());
        gp_Trsf step;
        step.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp::DZ()), std::numbers::pi / 18.0);
        assembly::solve(a.model, assembly::Drag{a.component(1).id, rim, now.Transformed(step)});
    }
    expectFullyMated(a.model);
    const double quarter = std::numbers::pi / 2.0;
    const auto turned = [&](size_t i) { return std::remainder(angle(i) - start[i - 1], 2.0 * std::numbers::pi); };
    EXPECT_NEAR(turned(1), quarter, 1e-6);
    EXPECT_NEAR(turned(2), -quarter * 20.0 / 40.0, 1e-6); // the other way, half as far
    EXPECT_NEAR(turned(3), quarter * 20.0 / 30.0, 1e-6);  // the first's way again
    // The rack goes as far as the first gear's pitch circle: 10 mm a radian.
    EXPECT_NEAR(std::abs(at(a.component(4), 0, 0, 0).X() - rack), 10.0 * quarter, 1e-6);
    for (size_t i = 1; i < 4; ++i) {
        expectAt(at(a.component(i), 0, 0, 0), i == 1 ? 0.0 : i == 2 ? 30.0 : 65.0, 0, 6, "gear axis stays");
    }
    expectRoundTrip(a);
}
