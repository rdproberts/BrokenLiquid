#include "doc/Configurations.h"
#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"

#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>

using namespace bl;
using Kind = doc::PrimitiveKind;

namespace {

constexpr double pi = std::numbers::pi;

doc::Feature& append(doc::PartModel& m, Kind kind) {
    auto& f = m.features.emplace_back();
    f.type = doc::FeatureType::Primitive;
    f.primitive.kind = kind;
    const size_t i = static_cast<size_t>(kind);
    f.name = QString::fromLatin1(doc::primitiveNames[i]) + QString::number(++m.primitiveCounts[i]);
    return f;
}

void checkSolid(doc::PartModel& m, double volume, const std::array<double, 6>& bounds,
                double relative = 1e-7, double mm = 1e-5) {
    doc::rebuild(m);
    ASSERT_EQ(m.features.back().state, doc::FeatureState::Ok) << m.features.back().message.toStdString();
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto& b = m.bodies.front();
    const auto stats = kernel::computeStats(b.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_EQ(stats.solids, 1);
    EXPECT_NEAR(stats.volume, volume, relative * volume);
    for (int i = 0; i < 6; ++i) {
        EXPECT_NEAR(stats.bbox[i], bounds[i], mm) << i;
    }
    for (TopExp_Explorer it(b.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto names = b.named.namesOf(it.Current());
        ASSERT_FALSE(names.empty());
        EXPECT_EQ(b.named.find(names.front()).size(), 1u) << names.front();
    }
}

doc::PartModel pathPart() {
    doc::PartModel m;
    auto& s = m.sketches.emplace_back();
    s.name = QStringLiteral("Bend");
    s.sketch.addLine(0, 0, 0, 40);
    s.sketch.addArc(20, 40, 20, 60, 0, 40);
    s.sketch.addLine(20, 60, 60, 60);
    auto& entry = m.features.emplace_back();
    entry.type = doc::FeatureType::Sketch;
    entry.id = s.id;
    append(m, Kind::Pipe).primitive.path = s.id;
    return m;
}

} // namespace

TEST(Primitives, VolumesAndBounds) {
    doc::PartModel box, cylinder, sphere, cone, torus;
    auto& b = append(box, Kind::Box).primitive;
    b.x = 10;
    b.y = -5;
    b.angle = 90;
    checkSolid(box, 40 * 30 * 20, {-5, -25, 0, 25, 15, 20});
    append(cylinder, Kind::Cylinder).primitive.plane.standard = 1;
    checkSolid(cylinder, pi * 100 * 20, {-10, 0, -10, 10, 20, 10});
    append(sphere, Kind::Sphere);
    checkSolid(sphere, 4 * pi * 1000 / 3, {-10, -10, -10, 10, 10, 10});
    append(cone, Kind::Cone);
    checkSolid(cone, pi * 225 * 20 / 3, {-15, -15, 0, 15, 15, 20});
    cone.features.front().primitive.topDiameter = 10;
    checkSolid(cone, pi * (225 + 75 + 25) * 20 / 3, {-15, -15, 0, 15, 15, 20});
    append(torus, Kind::Torus);
    checkSolid(torus, 30 * pi * 9 * pi, {-18, -18, -3, 18, 18, 3});
}

TEST(Primitives, SpringBothHands) {
    // The wire ends are normal to the helix. Their height above and below its ends
    // is the projection of the wire radius. Allow 0.1% in volume and 0.01 mm in bounds.
    for (bool left : {true, false}) {
        doc::PartModel m;
        auto& p = append(m, Kind::Spring).primitive;
        p.leftHand = left;
        p.turns = 4.25;
        const double length = std::hypot(20 * pi, 5);
        const double dz = 20 * pi / length;
        checkSolid(m, pi * length * 4.25, {-11, -11, -dz, 11, 11, 21.25 + dz}, 1e-3, 0.01);
        ASSERT_EQ(m.bodies.size(), 1u);
        const auto end = m.bodies[0].named.find(doc::namingKey(m.features[0].id) + "/EndCap");
        ASSERT_EQ(end.size(), 1u);
        EXPECT_NEAR(kernel::signatureOf(end.front()).centroid.Y(), left ? -10 : 10, 0.01);
    }
}

TEST(Primitives, LongSpringKeepsItsFullLength) {
    kernel::PrimitiveSizes sizes;
    sizes.kind = Kind::Spring;
    sizes.turns = 40;
    std::string why;
    const auto coil = kernel::primitive(sizes, gp_Ax2(), {}, "coil", &why);
    ASSERT_FALSE(coil.isNull()) << why;
    GProp_GProps props;
    BRepGProp::VolumeProperties(coil.shape, props);
    const double volume = pi * std::hypot(20 * pi, 5) * sizes.turns;
    EXPECT_NEAR(props.Mass(), volume, volume * 1e-3);
}

TEST(Primitives, SpringRimsKeepTheirNamesWhenTurnsAreAdded) {
    kernel::PrimitiveSizes sizes;
    sizes.kind = Kind::Spring;
    std::string why;
    const auto shortCoil = kernel::primitive(sizes, gp_Ax2(), {}, "coil", &why);
    ASSERT_FALSE(shortCoil.isNull()) << why;
    sizes.turns = 24.5;
    const auto longCoil = kernel::primitive(sizes, gp_Ax2(), {}, "coil", &why);
    ASSERT_FALSE(longCoil.isNull()) << why;
    for (const auto* name : {"coil/StartCap", "coil/EndCap"}) {
        const auto caps = shortCoil.find(name);
        ASSERT_EQ(caps.size(), 1u);
        TopExp_Explorer rim(caps.front(), TopAbs_EDGE);
        ASSERT_TRUE(rim.More());
        const auto ref = kernel::edgeReferenceTo(shortCoil, TopoDS::Edge(rim.Current()));
        EXPECT_EQ(kernel::resolveEdge({&longCoil}, ref).status, kernel::RefStatus::Exact);
    }
}

TEST(Primitives, RefusesAPipeThatCrossesItself) {
    auto m = pathPart();
    auto& s = m.sketches.front().sketch;
    s = {};
    s.addLine(0, 0, 30, 0);
    s.addLine(30, 0, 20, 20);
    s.addLine(20, 20, 10, -10);
    m.features.back().primitive.outerDiameter = 6;
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
    EXPECT_TRUE(m.bodies.empty());
}

TEST(Primitives, SolidAndHollowPipe) {
    auto m = pathPart();
    // Two straights and a quarter circle. Allow 0.01% in volume and 0.001 mm in bounds.
    const double length = 80 + 10 * pi;
    checkSolid(m, pi * 25 * length, {-5, 0, -5, 60, 65, 5}, 1e-4, 0.001);
    m.features.back().primitive.wall = 1;
    checkSolid(m, pi * (25 - 16) * length, {-5, 0, -5, 60, 65, 5}, 1e-4, 0.001);
    m.sketches.front().sketch.addLine(100, 100, 130, 100);
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
    EXPECT_TRUE(m.bodies.empty());
}

TEST(Primitives, PipePreviewRejectsASuppressedPath) {
    auto m = pathPart();
    m.features.front().suppressed = true;
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
    bool cut, merge;
    QString why;
    const auto preview = doc::featureTool(m, m.features.back(), {}, &cut, &merge, &why);
    EXPECT_TRUE(preview.isNull());
    EXPECT_FALSE(why.isEmpty());
}

TEST(Configuration, DirectEditOfAnOverrideInitiallyEqualToThePart) {
    doc::PartModel part;
    append(part, Kind::Box);
    part.configurations.push_back({"Variant", {{"Box1.Width", "40mm"}}});
    part.activeConfiguration = "Variant";
    doc::Document d(doc::DocumentType::Part, "Part", part);
    ASSERT_TRUE(d.transact("Resize", [](doc::PartModel& m) {
        m.features.front().primitive.width = 55;
        m.features.front().primitive.depth = 25;
        return true;
    }));
    EXPECT_DOUBLE_EQ(d.model().features.front().primitive.width, 55);
    ASSERT_TRUE(d.transact("Switch", [](doc::PartModel& m) {
        m.activeConfiguration = "Default";
        return true;
    }));
    EXPECT_DOUBLE_EQ(d.model().features.front().primitive.width, 40);
    EXPECT_DOUBLE_EQ(d.model().features.front().primitive.depth, 25);
}

TEST(Configuration, BracketVolumesTableAndUndo) {
    doc::PartModel m;
    append(m, Kind::Box);
    auto& bore = append(m, Kind::Cylinder).primitive;
    bore.cut = true;
    bore.diameter = 8;
    bore.height = 60;
    m.equations.push_back({"Span", "40mm", {}, {}});
    m.equations.push_back({"Box1.Width", "Span", {}, {}});
    m.properties.push_back({"Stock", "Standard"});
    m.configurations.push_back({"Wide", {{"Span", "65mm"}, {"material", "Aluminium 6061"},
                                        {"property:Stock", "Alloy, \"A\"\nExtruded"}}});
    m.configurations.push_back({"Blank", {{"Box1.Width", "45mm"}, {"Box1.Height", "15mm"},
                                         {"suppress:Cylinder1", "true"}, {"property:Finish", "Plain"}}});
    QTemporaryDir dir;
    const auto csv = dir.filePath("bracket.csv");
    QString why;
    ASSERT_TRUE(doc::writeConfigurations(m.configurations, csv, why)) << why.toStdString();
    std::vector<doc::Configuration> rows;
    ASSERT_TRUE(doc::readConfigurations(m, csv, rows, why)) << why.toStdString();
    ASSERT_EQ(rows, m.configurations);
    doc::rebuild(m);
    const auto check = [](const doc::PartModel& part, double expected) {
        EXPECT_TRUE(part.configurationError.isEmpty()) << part.configurationError.toStdString();
        ASSERT_EQ(part.bodies.size(), 1u);
        EXPECT_NEAR(kernel::computeStats(part.bodies.front().shape).volume, expected, 1e-5);
    };
    for (int i = 0; i < 3; ++i) {
        check(m, (40 * 30 - 16 * pi) * 20);
        EXPECT_FALSE(m.material.isSet());
        ASSERT_EQ(m.properties.size(), 1u);
        EXPECT_EQ(m.properties.front().value, "Standard");
        m.activeConfiguration = "Wide";
        doc::rebuild(m);
        check(m, (65 * 30 - 16 * pi) * 20);
        EXPECT_TRUE(m.material.isSet());
        EXPECT_EQ(m.properties.front().value, "Alloy, \"A\"\nExtruded");
        m.activeConfiguration = "Blank";
        doc::rebuild(m);
        check(m, 45 * 30 * 15);
        EXPECT_EQ(m.properties.size(), 2u);
        m.activeConfiguration = "Default";
        doc::rebuild(m);
    }
    m.activeConfiguration = "Blank";
    doc::rebuild(m);
    const auto path = dir.filePath("bracket.blpart");
    ASSERT_TRUE(doc::savePart(m, path, &why)) << why.toStdString();
    auto loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    doc::Document d(doc::DocumentType::Part, path, std::move(loaded.model));
    EXPECT_EQ(d.model().activeConfiguration, "Blank");
    check(d.model(), 45 * 30 * 15);
    ASSERT_TRUE(d.transact("Switch", [](doc::PartModel& next) {
        next.activeConfiguration = "Default";
        return true;
    }));
    check(d.model(), (40 * 30 - 16 * pi) * 20);
    d.undo();
    check(d.model(), 45 * 30 * 15);
    d.redo();
    check(d.model(), (40 * 30 - 16 * pi) * 20);
}

TEST(Primitives, MitredPipeFollowsTwoModelEdges) {
    doc::PartModel m;
    const QUuid block = append(m, Kind::Box).id;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto& solid = m.bodies[0].named;
    auto& p = append(m, Kind::Pipe).primitive;
    p.merge = false;
    p.wall = 1;
    for (TopExp_Explorer it(solid.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const auto edge = kernel::edgeReferenceTo(solid, TopoDS::Edge(it.Current()));
        const auto& mid = edge.signature.middle;
        if (mid.Z() > 19 && (mid.X() > 19 || mid.Y() > 14) &&
            std::find(p.edges.begin(), p.edges.end(), edge) == p.edges.end()) {
            p.edges.push_back(edge);
        }
    }
    ASSERT_EQ(p.edges.size(), 2u);
    for (double width : {40.0, 55.0}) {
        m.feature(block)->primitive.width = width;
        doc::rebuild(m);
        ASSERT_EQ(m.features.back().state, doc::FeatureState::Ok) << m.features.back().message.toStdString();
        ASSERT_EQ(m.bodies.size(), 2u);
        const auto stats = kernel::computeStats(m.bodies[1].shape);
        EXPECT_TRUE(stats.valid);
        EXPECT_NEAR(stats.volume, (width + 30) * 9 * pi, 0.1);
    }
    m.feature(block)->suppressed = true;
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
}

TEST(Primitives, ClosedPipeAndPlacedPipe) {
    auto m = pathPart();
    auto& s = m.sketches.front().sketch;
    s = {};
    s.addCircle(0, 0, 30);
    checkSolid(m, 60 * pi * 25 * pi, {-35, -35, -5, 35, 35, 5}, 1e-4, 0.001);
    s = {};
    s.addCircle(0, 0, 4);
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
    s = {};
    s.addLine(2, 4, 32, 4);
    auto& p = m.features.back().primitive;
    p.followPath = false;
    p.x = 10;
    p.y = 20;
    p.angle = 90;
    checkSolid(m, 30 * pi * 25, {5, 20, -5, 15, 50, 5}, 1e-4, 0.001);
}

TEST(Primitives, AddAndCutOnAMovingFace) {
    doc::PartModel m;
    const QUuid block = append(m, Kind::Box).id;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto& solid = m.bodies[0].named;
    const auto top = solid.find(doc::namingKey(block) + "/EndCap");
    ASSERT_EQ(top.size(), 1u);
    const auto face = kernel::referenceTo(solid, top.front());
    append(m, Kind::Cylinder).primitive.plane.face = face;
    auto& bore = append(m, Kind::Cylinder).primitive;
    bore.cut = true;
    bore.diameter = 8;
    bore.height = 60;
    m.feature(block)->primitive.height = 25;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    const double volume = 40 * 30 * 25 + pi * (100 * 20 - 16 * 45);
    EXPECT_NEAR(kernel::computeStats(m.bodies[0].shape).volume, volume, 1e-5);
}

TEST(Primitives, FilletAndSketchFollowNamedBoxAfterSaveEditAndUndo) {
    doc::PartModel m;
    const QUuid block = append(m, Kind::Box).id;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto& solid = m.bodies[0].named;
    const auto cap = solid.find(doc::namingKey(block) + "/EndCap");
    ASSERT_EQ(cap.size(), 1u);
    auto& sketch = m.sketches.emplace_back();
    sketch.face = kernel::referenceTo(solid, cap.front());
    auto& entry = m.features.emplace_back();
    entry.type = doc::FeatureType::Sketch;
    entry.id = sketch.id;
    auto& round = m.features.emplace_back();
    round.type = doc::FeatureType::Fillet;
    for (TopExp_Explorer it(solid.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const auto edge = kernel::edgeReferenceTo(solid, TopoDS::Edge(it.Current()));
        if (edge.signature.middle.X() > 19 && edge.signature.middle.Y() > 14) {
            round.fillet.edges.push_back(edge);
            break;
        }
    }
    ASSERT_EQ(round.fillet.edges.size(), 1u);
    doc::rebuild(m);
    ASSERT_EQ(m.features.back().state, doc::FeatureState::Ok);
    QTemporaryDir folder;
    const auto path = folder.filePath(QStringLiteral("box.blpart"));
    QString why;
    ASSERT_TRUE(doc::savePart(m, path, &why)) << why.toStdString();
    auto loaded = doc::loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_EQ(loaded.model.primitiveCounts, m.primitiveCounts);
    doc::Document d(doc::DocumentType::Part, path, std::move(loaded.model));
    ASSERT_TRUE(d.transact(QStringLiteral("Resize"), [&](doc::PartModel& next) {
        next.equations.push_back({QStringLiteral("Box1.Width"), QStringLiteral("65mm"), {}, {}});
        return doc::setModelValue(next, QStringLiteral("Box1.Height"), QStringLiteral("30mm"), &why);
    }));
    EXPECT_EQ(d.model().features.back().state, doc::FeatureState::Ok);
    EXPECT_EQ(d.model().features[1].state, doc::FeatureState::Ok);
    EXPECT_NEAR(d.model().sketches.front().plane.Location().Z(), 30, 1e-7);
    ASSERT_EQ(d.model().bodies.size(), 1u);
    EXPECT_NEAR(kernel::computeStats(d.model().bodies[0].shape).volume, (65 * 30 - 4 + pi) * 30, 1e-5);
    // The volume alone would also pass if the round moved to a different corner.
    const auto& body = d.model().bodies[0];
    const auto& fillet = d.model().features.back();
    const auto blend = body.named.find(doc::namingKey(fillet.id) + "/Blend(" + fillet.fillet.edges[0].name() + ")");
    ASSERT_EQ(blend.size(), 1u);
    const auto centre = kernel::signatureOf(blend.front()).centroid;
    EXPECT_GT(centre.X(), 30.5);
    EXPECT_GT(centre.Y(), 13);
    d.undo();
    EXPECT_DOUBLE_EQ(d.model().feature(block)->primitive.width, 40);
    d.redo();
    EXPECT_DOUBLE_EQ(d.model().feature(block)->primitive.width, 65);
}

TEST(Primitives, BadSizesLeaveThePartAlone) {
    for (auto kind : {Kind::Box, Kind::Cylinder, Kind::Sphere, Kind::Cone, Kind::Torus, Kind::Spring,
                      Kind::Pipe}) {
        auto m = kind == Kind::Pipe ? pathPart() : doc::PartModel{};
        if (kind != Kind::Pipe) {
            append(m, kind);
        }
        auto& p = m.features.back().primitive;
        for (const auto& dim : kernel::primitiveDimensions(kind)) {
            const double was = p.*dim.value;
            p.*dim.value = dim.allowZero ? -1 : 0;
            doc::rebuild(m);
            EXPECT_EQ(m.features.back().state, doc::FeatureState::Error) << dim.name;
            EXPECT_FALSE(m.features.back().message.isEmpty());
            EXPECT_TRUE(m.bodies.empty());
            p.*dim.value = was;
        }
    }
}
