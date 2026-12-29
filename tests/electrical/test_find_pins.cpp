#include "bench/ConnectorFixture.h"
#include "doc/Document.h"
#include "doc/FindPins.h"
#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/PointFile.h"
#include "doc/Rebuild.h"
#include "kernel/Import.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <TopExp_Explorer.hxx>

#include <QFile>
#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

namespace bl::doc {
namespace {

struct Plug {
    TopoDS_Compound shape;
    BRep_Builder builder;
    Plug() { builder.MakeCompound(shape); }
    void row(int n, double y, double pitch = 2.54, int missing = -1, bool uneven = false) {
        for (int i = 0; i < n; ++i) {
            if (i == missing) continue;
            auto point = gp_Pnt(i * pitch - 0.3, y - 0.3 + (uneven && i == 2 ? 0.13 : 0), 0);
            builder.Add(shape, BRepPrimAPI_MakeBox(point, 0.6, 0.6, 4).Shape());
        }
    }
    void round(double x, double y) {
        builder.Add(shape, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, 0), gp::DZ()), 0.4, 4).Shape());
    }
};

PartModel read(const QString& path) {
    PartModel m;
    auto result = kernel::importFile(path.toStdWString());
    EXPECT_TRUE(result.ok) << result.error;
    if (result.ok) addImported(m, result, path);
    rebuild(m);
    return m;
}

const BuildState& stateOf(const PartModel& m) { return *m.features.back().after; }

class ElectricalFindPins : public testing::Test {
protected:
    QTemporaryDir folder;
    QString step = folder.filePath("pin.step");

    PartModel viaStep(const TopoDS_Shape& shape) {
        EXPECT_TRUE(kernel::exportStep(shape, step.toStdWString()));
        return read(step);
    }

    // Exercise the panel's Find, group selection and acceptance without picking individual faces.
    PinGroup choose(const PartModel& m, size_t count, int& picks) {
        const auto click = [&](auto action) {
            ++picks;
            return action();
        };
        auto groups = click([&] { return findPins(stateOf(m)); });
        for (auto& g : groups) {
            if (g.ends.size() == count && g.out.Z() > 0.99) {
                auto selected = click([&] { return g.take(); });
                auto c = click([&] { return connectionOf(selected, stateOf(m)); });
                EXPECT_TRUE(c);
                if (c) EXPECT_EQ(c->pins.size(), count);
                EXPECT_LE(picks, 3);
                return g;
            }
        }
        ADD_FAILURE() << "No group with " << count << " pins";
        return {};
    }

    Feature separate(const PartModel& m, const QString& source, int n) {
        int picks = 0;
        Feature f;
        f.type = FeatureType::Connection;
        f.name = "Connection1";
        f.connection = choose(m, n, picks).take();
        f.connection.beside = source;
        return f;
    }
};

TEST_F(ElectricalFindPins, OneRowTwoPicksKeepTheUnevenPin) {
    Plug plug;
    plug.row(6, 0, 2.54, -1, true);
    auto m = viaStep(plug.shape);
    int picks = 0;
    auto g = choose(m, 6, picks);
    ASSERT_EQ(g.ends.size(), 6u);
    EXPECT_NEAR(g.pitch, 2.54, 0.01);
    auto p = g.take();
    p.seats.clear();
    ASSERT_TRUE(measurePins(p, stateOf(m)));
    auto c = connectionOf(p, stateOf(m));
    ASSERT_TRUE(c);
    EXPECT_NEAR(c->pins[2].at.Y(), 0.13, 1e-6);
    EXPECT_TRUE(missingPins(*c, stateOf(m)).isEmpty());
    EXPECT_THROW(g.take({7}), std::invalid_argument);
}

TEST_F(ElectricalFindPins, KeyGapFlipOmitAndZigzag) {
    Plug plug;
    plug.row(10, 0, 2.54, 4);
    plug.row(10, 2.54);
    auto m = viaStep(plug.shape);
    int picks = 0;
    auto g = choose(m, 19, picks);
    EXPECT_EQ(g.rows, 2);
    EXPECT_EQ(g.columns, 10);
    auto p = g.take({3}, true, PinOrder::Zigzag);
    p.firstNumber = 10;
    auto c = connectionOf(p, {});
    ASSERT_TRUE(c);
    ASSERT_EQ(c->pins.size(), 18u);
    EXPECT_LT(c->axes.Direction().Z(), -0.99);
    EXPECT_EQ(c->pins[1].number, "11");
    EXPECT_EQ(c->pins[1].row, 1);
    for (auto& pin : c->pins) EXPECT_FALSE(pin.row == 0 && (pin.column == 3 || pin.column == 4));
}

TEST_F(ElectricalFindPins, SevenRoundEnds) {
    Plug plug;
    for (int i = 0; i < 6; ++i) {
        double a = i * std::numbers::pi / 3;
        plug.round(3 * std::cos(a), 3 * std::sin(a));
    }
    plug.round(0, 0);
    auto m = viaStep(plug.shape);
    int picks = 0;
    auto g = choose(m, 7, picks);
    EXPECT_TRUE(g.ring && g.round);
    ASSERT_EQ(g.ends.size(), 7u);
    EXPECT_NEAR(g.ends.back().at.Distance(gp_Pnt(0, 0, 4)), 0, 1e-6);
}

TEST_F(ElectricalFindPins, TwoBanks) {
    Plug plug;
    plug.row(5, 0);
    plug.row(5, 2.54);
    plug.row(4, 22, 1.27);
    plug.row(4, 23.27, 1.27);
    auto m = viaStep(plug.shape);
    int picks = 0;
    EXPECT_NEAR(choose(m, 10, picks).pitch, 2.54, 1e-6);
    picks = 0;
    EXPECT_NEAR(choose(m, 8, picks).pitch, 1.27, 1e-6);
}

// A chip carrier: the rows are three pitches apart. "Around" goes back along the second one, whatever is between them.
TEST_F(ElectricalFindPins, AroundWithRowsFarApart) {
    for (const double apart : {2.54, 5.08}) {
        Plug plug;
        plug.row(4, 0);
        plug.row(4, apart);
        auto m = viaStep(plug.shape);
        int picks = 0;
        auto g = choose(m, 8, picks);
        EXPECT_EQ(g.rows, 2);
        const auto c = connectionOf(g.take({}, false, PinOrder::Around), {});
        ASSERT_TRUE(c);
        ASSERT_EQ(c->pins.size(), 8u);
        EXPECT_NEAR(c->pins[3].at.Distance(c->pins[4].at), apart, 1e-6);
        EXPECT_NEAR(c->pins[7].at.Distance(c->pins[0].at), apart, 1e-6);
    }
}

// Flat pins are measured from two picks. They are not suggested: the ribs of a housing look the same.
TEST_F(ElectricalFindPins, FlatPins) {
    Plug plug;
    for (int i = 0; i < 4; ++i) plug.builder.Add(plug.shape, BRepPrimAPI_MakeBox(gp_Pnt(i * 5.0, i == 2 ? 0.1 : 0, 0), 0.8, 2.8, 8).Shape());
    auto m = viaStep(plug.shape);
    for (const auto& g : findPins(stateOf(m))) EXPECT_LT(g.out.Z(), 0.99);
    ConnectionParams p;
    p.perRow = 4;
    p.at = {PointKind::Coordinates, {}, 0.4, 1.4, 8};
    p.corner = {PointKind::Coordinates, {}, 15.4, 1.4, 8};
    ASSERT_TRUE(measurePins(p, stateOf(m)));
    EXPECT_TRUE(p.onEnds);
    EXPECT_NEAR(connectionOf(p, stateOf(m))->pins[2].at.Y(), 1.5, 1e-6);
}

// Only points that were on pins say that one is gone: a point in the air is where somebody wanted it.
TEST_F(ElectricalFindPins, PointsBesideThePinsAreNoMistake) {
    Plug plug;
    plug.row(6, 0);
    auto m = viaStep(plug.shape);
    Feature f;
    f.type = FeatureType::Connection;
    f.name = "Connection1";
    f.connection.at = {PointKind::Coordinates, {}, 1, 1, 30};
    f.connection.beside = step;
    EXPECT_FALSE(onPinEnds(f.connection, stateOf(m)));
    m.features.push_back(f);
    rebuild(m);
    EXPECT_EQ(m.features.back().state, FeatureState::Ok) << m.features.back().message.toStdString();
    ConnectionParams one;
    one.at = {PointKind::Coordinates, {}, 2.54, 0, 4};
    EXPECT_TRUE(onPinEnds(one, stateOf(m)));
}

TEST_F(ElectricalFindPins, TwoHundred) {
    auto m = viaStep(bench::Header{100, 2}.shape());
    int picks = 0;
    auto g = choose(m, 200, picks);
    EXPECT_EQ(g.rows, 2);
    EXPECT_EQ(g.columns, 100);
}

TEST_F(ElectricalFindPins, HoleEdges) {
    TopoDS_Shape shape = BRepPrimAPI_MakeBox(14, 4, 2).Shape();
    for (int i : {2, 6, 10}) {
        auto bore = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(i, 2, -1), gp::DZ()), 0.75, 4).Shape();
        shape = BRepAlgoAPI_Cut(shape, bore).Shape();
    }
    auto m = viaStep(shape);
    int picks = 0;
    auto g = choose(m, 3, picks);
    EXPECT_TRUE(g.hole && g.round);
    EXPECT_NEAR(g.pitch, 4, 1e-6);
}

TEST(ElectricalPinSearch, FiveThousandFaces) {
    BuildState state;
    state.bodies.emplace_back().shape.shape = bench::largeHeader();
    int faces = 0;
    for (TopExp_Explorer it(state.bodies.front().shape.shape, TopAbs_FACE); it.More(); it.Next()) ++faces;
    ASSERT_EQ(faces, 5000);
    auto groups = findPins(state);
    ASSERT_FALSE(groups.empty());
    EXPECT_EQ(groups.front().ends.size(), 832u);
    EXPECT_EQ(groups.front().columns, 32);
    EXPECT_EQ(groups.front().rows, 26);
}

QByteArray bytes(const QString& path) {
    QFile f(path);
    EXPECT_TRUE(f.open(QIODevice::ReadOnly));
    return f.readAll();
}

TEST_F(ElectricalFindPins, ReplacedStepKeepsIdsAndWarnsAboutMissingPin) {
    Plug plug;
    plug.row(6, 0);
    auto m = viaStep(plug.shape);
    auto original = bytes(step);
    auto point = separate(m, step, 6);
    Document doc(DocumentType::Part, "Plug", m);
    doc.setFilePath(step);
    ASSERT_TRUE(doc.transact("Points", [&](PartModel& p) { p.features.push_back(point); return true; }));
    EXPECT_FALSE(doc.isModified());
    EXPECT_EQ(bytes(step), original);
    ASSERT_EQ(read(step).connections.size(), 1u);
    doc.undo();
    EXPECT_TRUE(read(step).connections.empty());
    doc.redo();
    EXPECT_FALSE(doc.isModified());
    ASSERT_EQ(read(step).connections.size(), 1u);
    doc.transact("Change part", [](PartModel& p) { p.features.front().name = "Edited"; return true; });
    doc.transact("Change pins", [](PartModel& p) { p.features.back().connection.firstNumber = 9; return true; });
    EXPECT_TRUE(doc.isModified());
    doc.undo();
    Plug other;
    other.row(6, 0, 2.54, 3);
    auto replaced = viaStep(other.shape);
    ASSERT_EQ(replaced.connections.size(), 1u);
    EXPECT_EQ(replaced.connections[0].id, point.id);
    EXPECT_EQ(replaced.connections[0].pins.size(), 6u);
    const auto* f = replaced.feature(point.id);
    ASSERT_TRUE(f);
    EXPECT_EQ(f->state, FeatureState::Warning);
    EXPECT_TRUE(f->message.contains("4")) << f->message.toStdString();
}

// Without a point left there is no file beside the supplier's any more.
TEST_F(ElectricalFindPins, TheFileGoesWithItsLastPoint) {
    Plug plug;
    plug.row(6, 0);
    auto m = viaStep(plug.shape);
    const auto point = separate(m, step, 6);
    Document doc(DocumentType::Part, "Plug", m);
    doc.setFilePath(step);
    ASSERT_TRUE(doc.transact("Points", [&](PartModel& p) { p.features.push_back(point); return true; }));
    EXPECT_TRUE(QFile::exists(step + ".blpoints"));
    doc.undo();
    EXPECT_FALSE(QFile::exists(step + ".blpoints"));
    doc.redo();
    EXPECT_TRUE(QFile::exists(step + ".blpoints"));
    // What is no file of ours is left alone.
    QFile other(step + ".blpoints");
    ASSERT_TRUE(other.open(QIODevice::WriteOnly | QIODevice::Truncate));
    other.write("{\"schema\": 99, \"points\": []}");
    other.close();
    PartModel none = m;
    QString error;
    EXPECT_TRUE(syncPoints(doc.model(), none, step, error, folder.filePath("personal"))) << error.toStdString();
    EXPECT_EQ(bytes(step + ".blpoints"), "{\"schema\": 99, \"points\": []}");
}

// Saving the part leaves its separate points out, and what counts features with them.
TEST_F(ElectricalFindPins, SavedWithoutThemAndBackAgain) {
    Plug plug;
    plug.row(6, 0);
    auto m = viaStep(plug.shape);
    const auto file = folder.filePath("part.blpart"), copy = folder.filePath("copy.blpart");
    ASSERT_TRUE(savePart(m, file));
    m = loadPart(file).model;
    rebuild(m);
    m.features.push_back(separate(m, file, 6));
    ++m.connectionCount;
    Feature plane;
    plane.type = FeatureType::Plane;
    plane.name = "Plane1";
    m.features.push_back(plane);
    m.rollback = int(m.features.size()) - 1; // just before the plane
    ASSERT_TRUE(savePart(m, file));
    EXPECT_TRUE(QFile::exists(file + ".blpoints"));
    for (int again = 0; again < 2; ++again) {
        auto loaded = loadPart(file);
        ASSERT_TRUE(loaded.ok);
        EXPECT_EQ(loaded.model.connectionCount, 1);
        ASSERT_GE(loaded.model.rollback, 0);
        EXPECT_EQ(loaded.model.features[size_t(loaded.model.rollback)].name, "Plane1");
        ASSERT_TRUE(savePart(loaded.model, file));
    }
    // Saved elsewhere they are in the file. Saved back over the first one, it is the newer ones that count.
    ASSERT_TRUE(savePart(m, copy));
    EXPECT_FALSE(QFile::exists(copy + ".blpoints"));
    EXPECT_EQ(loadPart(copy).model.connectionCount, 1);
    for (auto& f : m.features) {
        if (f.type == FeatureType::Connection) f.connection.firstNumber = 21;
    }
    ASSERT_TRUE(savePart(m, file));
    const auto last = loadPart(file).model;
    ASSERT_EQ(last.features.back().type, FeatureType::Connection);
    EXPECT_EQ(last.features.back().connection.firstNumber, 21);
}

TEST_F(ElectricalFindPins, SeparateNativeMovesWithFileId) {
    Plug plug;
    plug.row(6, 0);
    auto m = viaStep(plug.shape);
    auto file = folder.filePath("part.blpart");
    ASSERT_TRUE(savePart(m, file));
    auto original = bytes(file);
    auto after = m;
    auto point = separate(m, file, 6);
    after.features.push_back(point);
    QString error;
    ASSERT_TRUE(syncPoints(m, after, file, error)) << error.toStdString();
    EXPECT_EQ(bytes(file), original);
    auto moved = folder.filePath("renamed.blpart");
    ASSERT_TRUE(QFile::rename(file, moved));
    auto loaded = loadPart(moved);
    ASSERT_TRUE(loaded.ok);
    rebuild(loaded.model);
    ASSERT_EQ(loaded.model.connections.size(), 1u);
    EXPECT_EQ(loaded.model.connections[0].id, point.id);
    EXPECT_EQ(loaded.model.feature(point.id)->connection.seats, point.connection.seats);
    // A point in the part wins over a separate one of the same name.
    point.connection.beside.clear();
    point.connection.firstNumber = 40;
    m.features.push_back(point);
    ASSERT_TRUE(savePart(m, moved));
    auto native = loadPart(moved);
    rebuild(native.model);
    ASSERT_EQ(native.model.connections.size(), 1u);
    EXPECT_EQ(native.model.connections[0].pins[0].number, "40");
}

TEST_F(ElectricalFindPins, UnwritableBesideUsesPersonalFolderAndChecksum) {
    Plug plug;
    plug.row(6, 0);
    auto m = viaStep(plug.shape);
    auto after = m;
    after.features.push_back(separate(m, step, 6));
    // Also block the destination on systems where directory permissions are advisory.
    ASSERT_TRUE(QDir().mkpath(step + ".blpoints"));
    auto personal = folder.filePath("personal");
    QString error;
    auto permissions = QFile::permissions(folder.path());
    ASSERT_TRUE(QDir().mkpath(personal));
    QFile::setPermissions(folder.path(), QFileDevice::ReadOwner | QFileDevice::ExeOwner);
    bool ok = syncPoints(m, after, step, error, personal);
    QFile::setPermissions(folder.path(), permissions);
    ASSERT_TRUE(ok) << error.toStdString();
    EXPECT_EQ(QDir(personal).entryList({"*.blpoints"}, QDir::Files).size(), 1);
    QTemporaryDir copy;
    auto same = copy.filePath("pin.step");
    ASSERT_TRUE(QFile::copy(step, same));
    loadPoints(m, same, personal);
    ASSERT_TRUE(m.feature(after.features.back().id));
    auto unrelated = read(step);
    QFile extra(same);
    ASSERT_TRUE(extra.open(QIODevice::Append));
    extra.write("\n");
    extra.close();
    loadPoints(unrelated, same, personal);
    EXPECT_FALSE(unrelated.feature(after.features.back().id));
}

} // namespace
} // namespace bl::doc
