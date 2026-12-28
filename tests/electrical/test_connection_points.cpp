// Connection points and clips (docs/adr/0019-connection-points.md).

#include "assembly/MateGeometry.h"
#include "bench/ConnectorFixture.h"
#include "doc/Configurations.h"
#include "doc/Connection.h"
#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <GeomAbs_CurveType.hxx>
#include <GeomAbs_SurfaceType.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <map>
#include <set>

namespace bl::doc {
namespace {

constexpr double kMicron = 1e-3;
using bench::Header;

ConnectionParams numbers(const gp_Pnt& first, const gp_Pnt& last, int perRow, int rows, PinOrder order = PinOrder::AlongRows) {
    ConnectionParams p;
    p.at = {PointKind::Coordinates, {}, first.X(), first.Y(), first.Z()};
    p.corner = {PointKind::Coordinates, {}, last.X(), last.Y(), last.Z()};
    p.perRow = perRow;
    p.rows = rows;
    p.order = order;
    return p;
}

BuiltConnection built(const ConnectionParams& p, const BuildState& state = {}) {
    QString why;
    const auto c = connectionOf(p, state, &why);
    EXPECT_TRUE(c) << why.toStdString();
    return c.value_or(BuiltConnection{});
}

std::map<std::string, gp_Pnt> byNumber(const BuiltConnection& c) {
    std::map<std::string, gp_Pnt> all;
    for (const BuiltPin& p : c.pins) {
        all.emplace(p.number.toStdString(), p.at);
    }
    return all;
}

// A part of one imported body.
PartModel importOf(const TopoDS_Shape& shape) {
    PartModel m;
    addImport(m, shape, QStringLiteral("Header"), QStringLiteral("header.step"), {});
    rebuild(m);
    return m;
}

// The flat face of the first body with this middle and way out.
PointRef faceAt(const PartModel& m, const gp_Pnt& middle, const gp_Dir& out) {
    PointRef r;
    const kernel::NamedShape& named = m.bodies.front().named;
    for (TopExp_Explorer it(named.shape, TopAbs_FACE); it.More(); it.Next()) {
        const kernel::FaceSignature s = kernel::signatureOf(TopoDS::Face(it.Current()));
        if (s.planar && s.centroid.Distance(middle) < 1e-6 && s.normal.IsEqual(out, 1e-6)) {
            r.face = kernel::referenceTo(named, TopoDS::Face(it.Current()));
        }
    }
    EXPECT_TRUE(r.face) << middle.X() << ' ' << middle.Y() << ' ' << middle.Z();
    return r;
}

TEST(ElectricalConnection, TwoPicksAndACountNumberTwoRowsOfEight) {
    const Header header;
    PartModel m = importOf(header.shape());
    const BuildState& state = *m.features.back().after;
    ConnectionParams p;
    p.perRow = 8;
    p.rows = 2;
    p.at.kind = p.corner.kind = PointKind::Reference;
    p.at.ref = faceAt(m, header.end(0, 0), gp::DZ());
    p.corner.ref = faceAt(m, header.end(1, 7), gp::DZ());
    EXPECT_TRUE(namedByFile(m, p.at.ref));
    ASSERT_TRUE(outOf(p.at.ref, state));
    p.out = *outOf(p.at.ref, state);
    p.up = upFor(p, state);

    struct Pattern {
        PinOrder order;
        std::map<int, std::pair<int, int>> pins; // number: row, column
    };
    const Pattern patterns[]{
        {PinOrder::AlongRows, {{1, {0, 0}}, {2, {0, 1}}, {8, {0, 7}}, {9, {1, 0}}, {16, {1, 7}}}},
        {PinOrder::Zigzag, {{1, {0, 0}}, {2, {1, 0}}, {3, {0, 1}}, {4, {1, 1}}, {15, {0, 7}}, {16, {1, 7}}}},
        {PinOrder::Around, {{1, {0, 0}}, {8, {0, 7}}, {9, {1, 7}}, {10, {1, 6}}, {16, {1, 0}}}},
    };
    for (const Pattern& pattern : patterns) {
        p.order = pattern.order;
        const BuiltConnection c = built(p, state);
        ASSERT_EQ(c.pins.size(), 16u);
        EXPECT_TRUE(c.axes.Direction().IsEqual(gp::DZ(), 1e-9));
        EXPECT_LT(c.axes.Location().Distance(header.first), kMicron);
        const auto pins = byNumber(c);
        ASSERT_EQ(pins.size(), 16u) << "a number twice";
        for (const auto& [number, place] : pattern.pins) {
            EXPECT_LT(pins.at(std::to_string(number)).Distance(header.end(place.first, place.second)), kMicron) << number;
        }
        for (const BuiltPin& pin : c.pins) {
            EXPECT_LT(pin.at.Distance(header.end(pin.row, pin.column)), kMicron) << pin.number.toStdString();
        }
    }
}

TEST(ElectricalConnection, EveryPlaceIsCountedOnce) {
    for (const PinOrder order : {PinOrder::AlongRows, PinOrder::Zigzag, PinOrder::Around}) {
        for (int rows = 1; rows < 6; ++rows) {
            for (int perRow = 1; perRow < 6; ++perRow) {
                std::set<std::pair<int, int>> seen;
                for (int i = 0; i < rows * perRow; ++i) {
                    const PinPlace p = pinPlace(order, i, perRow, rows);
                    EXPECT_TRUE(p.row >= 0 && p.row < rows && p.column >= 0 && p.column < perRow);
                    seen.insert({p.row, p.column});
                }
                EXPECT_EQ(seen.size(), static_cast<size_t>(rows * perRow));
            }
        }
    }
}

TEST(ElectricalConnection, RowsInAnyDirectionAndAtTwoDepths) {
    // A row that lies askew runs straight from pick to pick, whatever Up is.
    ConnectionParams p = numbers({0, 0, 0}, {9, 3, 0}, 4, 1);
    EXPECT_LT(built(p).pins[1].at.Distance(gp_Pnt(3, 1, 0)), 1e-9);
    // The second row is deeper, as in a connector with steps.
    p = numbers({0, 0, 0}, {6, 2, -5}, 4, 2);
    const BuiltConnection c = built(p);
    EXPECT_LT(c.pins[3].at.Distance(gp_Pnt(6, 0, 0)), 1e-9);
    EXPECT_LT(c.pins[4].at.Distance(gp_Pnt(0, 2, -5)), 1e-9);
    EXPECT_LT(c.pins[7].at.Distance(gp_Pnt(6, 2, -5)), 1e-9);
    // Turned by 30 degrees, with Up from the connector.
    const gp_Vec along(std::cos(0.5), std::sin(0.5), 0), up(-std::sin(0.5), std::cos(0.5), 0);
    p = numbers({0, 0, 0}, gp_Pnt(0, 0, 0).Translated(along * 14 + up * 2), 8, 2);
    p.up.along = {up.X(), up.Y(), up.Z()};
    EXPECT_LT(built(p).pins[7].at.Distance(gp_Pnt(0, 0, 0).Translated(along * 14)), 1e-9);
}

TEST(ElectricalConnection, UpIsFoundFromThePicks) {
    const auto up = [](const ConnectionParams& p) { return upFor(p, {}).along; };
    using V = std::array<double, 3>;
    EXPECT_EQ(up(numbers({0, 0, 0}, {14, 2, 0}, 8, 2)), (V{0, 1, 0})); // rows along X
    EXPECT_EQ(up(numbers({0, 0, 0}, {2, 14, 0}, 8, 2)), (V{1, 0, 0})); // rows along Y
    EXPECT_EQ(up(numbers({0, 0, 0}, {14, 0, 0}, 8, 1)), (V{0, 1, 0}));
    EXPECT_EQ(up(numbers({0, 0, 0}, {-14, 0, 0}, 8, 1)), (V{0, 1, 0})); // not upside down when picked from the other end
    ConnectionParams single = numbers({0, 0, 0}, {0, 0, 0}, 1, 1);
    EXPECT_EQ(up(single), (V{0, 1, 0}));
    single.out.along = {0, 1, 0};
    EXPECT_EQ(up(single), (V{0, 0, -1}));
}

TEST(ElectricalConnection, WhatCannotBeIsSaid) {
    QString why;
    const auto refused = [&](const ConnectionParams& p) {
        why.clear();
        return !connectionOf(p, {}, &why) && !why.isEmpty();
    };
    EXPECT_TRUE(refused(numbers({0, 0, 0}, {0, 0, 0}, 4, 1))) << "both picks on one pin";
    EXPECT_TRUE(refused(numbers({0, 0, 0}, {6, 0, 0}, 4, 2))) << "two rows in one line";
    EXPECT_TRUE(refused(numbers({0, 0, 0}, {6, 2, 0}, 0, 2)));
    EXPECT_TRUE(refused(numbers({0, 0, 0}, {6, 2, 0}, 100'000, 100'000)));
    ConnectionParams p;
    p.up = p.out;
    EXPECT_TRUE(refused(p)) << "up is out";
    p = {};
    p.out.along = {0, 0, 0};
    EXPECT_TRUE(refused(p));
    p = {};
    p.straight = -1;
    EXPECT_TRUE(refused(p));

    p = numbers({0, 0, 0}, {6, 0, 0}, 4, 1);
    p.pins.resize(2);
    p.pins[1].number = QStringLiteral("4");
    EXPECT_EQ(numberedTwice(built(p)), QStringLiteral("4"));
    PartModel m;
    m.features.push_back({});
    m.features.back().type = FeatureType::Connection;
    m.features.back().connection = p;
    rebuild(m);
    EXPECT_EQ(m.features.back().state, FeatureState::Warning);
    EXPECT_EQ(m.connections.size(), 1u);
}

TEST(ElectricalConnection, NumbersStayWhenTheFileIsReplaced) {
    const Header header;
    PartModel m = importOf(header.shape());
    Feature f;
    f.type = FeatureType::Connection;
    f.connection.perRow = 8;
    f.connection.rows = 2;
    f.connection.at.kind = f.connection.corner.kind = PointKind::Reference;
    f.connection.at.ref = faceAt(m, header.end(0, 0), gp::DZ());
    f.connection.corner.ref = faceAt(m, header.end(1, 7), gp::DZ());
    const BuildState before = *m.features.back().after;
    Heading out = *outOf(f.connection.at.ref, before);
    ASSERT_TRUE(fix(f.connection.at, before) && fix(f.connection.corner, before) && fix(out, before));
    f.connection.out = out;
    m.features.push_back(f);
    const PartModel old = m;
    rebuild(m, &old);
    const auto pins = byNumber(m.connections.at(0));

    // The maker's new file: the pins come in another order, the block is thicker and a key sticks out.
    Header changed = header;
    changed.block = 3.1;
    TopoDS_Compound shape;
    BRep_Builder builder;
    builder.MakeCompound(shape);
    builder.Add(shape, BRepPrimAPI_MakeBox(gp_Pnt(-5, 0, -4), 3, 3, 3).Shape());
    builder.Add(shape, changed.shape());
    const PartModel first = m;
    m.features.front().import.shape = shape;
    rebuild(m, &first);
    ASSERT_EQ(m.features.back().state, FeatureState::Ok) << m.features.back().message.toStdString();
    for (const auto& [number, at] : byNumber(m.connections.at(0))) {
        EXPECT_LT(at.Distance(pins.at(number)), 1e-12) << number;
    }
    EXPECT_TRUE(m.connections[0].axes.Direction().IsEqual(gp::DZ(), 1e-12));
}

TEST(ElectricalConnection, OwnBodiesAreFollowed) {
    PartModel m;
    Feature box;
    box.type = FeatureType::Primitive;
    box.name = QStringLiteral("Box1");
    box.body = QUuid::createUuid();
    m.features.push_back(box);
    rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    const kernel::NamedShape& named = m.bodies[0].named;
    PointRef top;
    double highest = -1e9;
    for (TopExp_Explorer it(named.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto s = kernel::signatureOf(TopoDS::Face(it.Current()));
        if (s.normal.IsEqual(gp::DZ(), 1e-6) && s.centroid.Z() > highest) {
            highest = s.centroid.Z();
            top.face = kernel::referenceTo(named, TopoDS::Face(it.Current()));
        }
    }
    ASSERT_TRUE(top.face);
    EXPECT_FALSE(namedByFile(m, top));
    Feature f;
    f.type = FeatureType::Connection;
    f.connection.at.kind = PointKind::Reference;
    f.connection.at.ref = top;
    f.connection.out = *outOf(top, *m.features.back().after);
    m.features.push_back(f);
    PartModel old = m;
    rebuild(m, &old);
    EXPECT_NEAR(m.connections.at(0).axes.Location().Z(), highest, 1e-9);
    old = m;
    m.features[0].primitive.height += 7.0;
    rebuild(m, &old);
    ASSERT_EQ(m.features.back().state, FeatureState::Ok) << m.features.back().message.toStdString();
    EXPECT_GT(m.connections.at(0).axes.Location().Z(), highest + 1.0);
}

TEST(ElectricalConnection, WiresLeaveAwayFromTheBody) {
    // A socket: a hole in the top of a block. Its rim gives the flat face round it, its wall the way out of the block.
    const TopoDS_Shape block = BRepPrimAPI_MakeBox(gp_Pnt(-5, -5, 0), 10, 10, 10).Shape();
    const PartModel m = importOf(BRepAlgoAPI_Cut(block, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, 4), gp::DZ()), 1.0, 10).Shape()).Shape());
    const kernel::NamedShape& named = m.bodies.front().named;
    const BuildState& state = *m.features.back().after;
    int edges = 0, walls = 0;
    for (TopExp_Explorer it(named.shape, TopAbs_EDGE); it.More(); it.Next()) {
        PointRef r;
        r.edge = kernel::edgeReferenceTo(named, TopoDS::Edge(it.Current()));
        r.at = PointAt::Centre;
        if (r.edge->signature.curve == GeomAbs_Circle && r.edge->signature.middle.Z() > 9.9) {
            const auto h = outOf(r, state);
            ASSERT_TRUE(h && h->ref && h->ref->face);
            ConnectionParams p;
            p.out = *h;
            EXPECT_TRUE(built(p, state).axes.Direction().IsEqual(gp::DZ(), 1e-9));
            ++edges;
        }
    }
    for (TopExp_Explorer it(named.shape, TopAbs_FACE); it.More(); it.Next()) {
        PointRef r;
        r.face = kernel::referenceTo(named, TopoDS::Face(it.Current()));
        if (r.face->signature.surface == GeomAbs_Cylinder) {
            ConnectionParams p;
            p.out = *outOf(r, state);
            EXPECT_TRUE(built(p, state).axes.Direction().IsEqual(gp::DZ(), 1e-9));
            ++walls;
        }
    }
    EXPECT_GE(edges, 1);
    EXPECT_EQ(walls, 1);
}

TEST(ElectricalConnection, SavedOpenedAndUndone) {
    Document d(DocumentType::Part, QStringLiteral("Plug"), {});
    Feature pins = Header{}.connection(), clip;
    pins.connection.pins = {{QStringLiteral("A1"), QStringLiteral("GND"), {}}, {}, {{}, QStringLiteral("+5V"), QStringLiteral("SUPPLY")}};
    pins.connection.order = PinOrder::Zigzag;
    clip.type = FeatureType::Connection;
    clip.name = QStringLiteral("Clip1");
    clip.connection.kind = ConnectionKind::Clip;
    clip.connection.largest = 6.5;
    clip.connection.out.flip = true;
    clip.connection.up.ref = standardAxis(0);
    d.transact(QStringLiteral("New"), [&](PartModel& m) {
        m.features = {pins, clip};
        m.connectionCount = 1;
        m.clipCount = 1;
        return true;
    });
    ASSERT_EQ(d.model().connections.size(), 2u);
    EXPECT_EQ(d.model().connections[0].pins[0].number, QStringLiteral("A1"));
    EXPECT_EQ(d.model().connections[0].pins[1].number, QStringLiteral("2"));
    EXPECT_EQ(d.model().connections[0].pins[2].signal, QStringLiteral("SUPPLY"));

    QTemporaryDir folder;
    const QString path = folder.filePath(QStringLiteral("plug.blpart"));
    QString error;
    ASSERT_TRUE(savePart(d.model(), path, &error)) << error.toStdString();
    LoadedPart loaded = loadPart(path);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    rebuild(loaded.model);
    ASSERT_EQ(loaded.model.features.size(), 2u);
    EXPECT_TRUE(loaded.model.features[0].connection == pins.connection);
    EXPECT_TRUE(loaded.model.features[1].connection == clip.connection);
    EXPECT_EQ(loaded.model.connectionCount, 1);
    EXPECT_EQ(loaded.model.clipCount, 1);
    EXPECT_EQ(loaded.model.connections.size(), 2u);

    d.undo();
    EXPECT_TRUE(d.model().connections.empty());
    d.redo();
    EXPECT_EQ(d.model().connections.size(), 2u);
}

TEST(ElectricalConnection, ValuesEquationsAndConfigurations) {
    PartModel m;
    m.features.push_back(Header{}.connection());
    m.equations = {{QStringLiteral("Connection1.Straight"), QStringLiteral("2 * 4 mm")}};
    rebuild(m);
    ASSERT_EQ(m.connections.size(), 1u);
    EXPECT_NEAR(m.connections[0].straight, 8.0, 1e-12) << m.equations[0].error.toStdString();
    const auto values = modelValues(m);
    const auto has = [&](const char* name) {
        return std::ranges::any_of(values, [&](const ModelValue& v) { return v.name == QLatin1String(name); });
    };
    for (const char* name : {"Connection1.X", "Connection1.LastY", "Connection1.PinsPerRow", "Connection1.Rows", "Connection1.FirstNumber"}) {
        EXPECT_TRUE(has(name)) << name;
    }
    m.configurations.push_back({QStringLiteral("Short"), {{QStringLiteral("Connection1.PinsPerRow"), QStringLiteral("4")}}});
    m.activeConfiguration = QStringLiteral("Short");
    rebuild(m);
    ASSERT_EQ(m.connections.size(), 1u) << m.configurationError.toStdString();
    EXPECT_EQ(m.connections[0].pins.size(), 8u);
    m.activeConfiguration = QStringLiteral("Default");
    rebuild(m);
    EXPECT_EQ(m.connections[0].pins.size(), 16u);
}

TEST(ElectricalConnection, AMateTakesItAsAFrame) {
    PartModel m;
    m.features.push_back(Header{}.connection());
    rebuild(m);
    const auto axes = assembly::datumAxes(m, {m.features[0].id, "frame"});
    ASSERT_TRUE(axes);
    EXPECT_LT(axes->Location().Distance(Header{}.first), 1e-9);
    EXPECT_TRUE(axes->Direction().IsEqual(gp::DZ(), 1e-9));
    EXPECT_TRUE(axes->XDirection().IsEqual(gp::DX(), 1e-9));
    EXPECT_FALSE(assembly::datumAxes(m, {m.features[0].id, "point"}));
}

TEST(ElectricalConnection, TwoHundredPins) { // the benchmark's model
    Header header;
    header.perRow = 100;
    PartModel m = importOf(header.shape());
    m.features.push_back(header.connection());
    const PartModel old = m;
    rebuild(m, &old);
    ASSERT_EQ(m.connections.at(0).pins.size(), 200u);
    EXPECT_LT(m.connections[0].pins.back().at.Distance(header.end(1, 99)), kMicron);
}

} // namespace
} // namespace bl::doc
