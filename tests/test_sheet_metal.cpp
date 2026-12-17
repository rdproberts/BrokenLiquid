#include "bench/BenchModels.h"
#include "doc/Document.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "doc/SheetRules.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"

#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <numbers>

using namespace bl;

namespace {

using Kind = doc::SheetKind;
constexpr double pi = std::numbers::pi;

sketch::Sketch& sketchIn(doc::PartModel& m) {
    auto& sk = m.sketches.emplace_back();
    sk.name = QStringLiteral("Sketch%1").arg(m.sketches.size());
    auto& f = m.features.emplace_back();
    f.id = sk.id;
    f.type = doc::FeatureType::Sketch;
    return sk.sketch;
}

doc::SheetParams& feature(doc::PartModel& m, Kind kind, bool profile = false) {
    auto& f = m.features.emplace_back();
    f.type = doc::FeatureType::SheetMetal;
    const auto index = static_cast<size_t>(kind);
    f.name = QString::fromLatin1(doc::sheetNames[index]) + QString::number(++m.sheetCounts[index]);
    f.sheet.kind = kind;
    if (profile) {
        f.sheet.sketch = m.sketches.back().id;
    }
    return f.sheet;
}

double volume(doc::PartModel& m) {
    doc::rebuild(m);
    for (const auto& f : m.features) {
        EXPECT_EQ(f.state, doc::FeatureState::Ok) << f.name.toStdString() << " " << f.message.toStdString();
    }
    EXPECT_EQ(m.bodies.size(), 1u);
    if (m.bodies.empty()) {
        return 0;
    }
    const auto& body = m.bodies.front();
    const auto stats = kernel::computeStats(body.shape);
    EXPECT_TRUE(stats.valid);
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        EXPECT_FALSE(body.named.namesOf(it.Current()).empty());
    }
    return stats.volume;
}

doc::PartModel base() {
    doc::PartModel m;
    sketch::addRectangle(sketchIn(m), {0, 0}, {60, 40});
    feature(m, Kind::Base, true);
    EXPECT_NEAR(volume(m), 2400, 1e-6);
    return m;
}

kernel::EdgeRef at(const doc::PartModel& m, double x, double y, double z = 1) {
    const auto& b = m.bodies.at(0);
    for (TopExp_Explorer it(b.shape, TopAbs_EDGE); it.More(); it.Next()) {
        const auto edge = TopoDS::Edge(it.Current());
        if (kernel::edgeSignatureOf(edge).middle.Distance(gp_Pnt(x, y, z)) < 1e-5) {
            return kernel::edgeReferenceTo(b.named, edge);
        }
    }
    ADD_FAILURE() << "Missing edge at " << x << ", " << y << ", " << z;
    return {};
}

TEST(SheetMetal, FlatBracketAndChannel) {
    for (double k : {0.3, 0.5}) {
        auto m = base();
        m.features.back().sheet.rules.kFactor = k;
        auto& wall = feature(m, Kind::Edge);
        wall.edges = {at(m, 60, 20)};
        wall.length = 15;
        volume(m);
        const auto rules = m.features[1].sheet.rules;
        const double leg = 15 + pi / 2 * (1 + k);
        const auto bracket = kernel::develop(m.bodies.front().named, rules, {}, {});
        ASSERT_EQ(bracket.lines.size(), 1u);
        auto s = kernel::computeStats(bracket.blank.shape);
        EXPECT_NEAR(s.volume, 40 * (60 + leg), 1e-5);
        EXPECT_NEAR(s.bbox[3] - s.bbox[0], 60 + leg, 1e-5);
        wall.edges.push_back(at(m, 0, 20));
        volume(m);
        const auto channel = kernel::develop(m.bodies.front().named, rules, {}, {});
        EXPECT_EQ(channel.lines.size(), 2u);
        EXPECT_NEAR(kernel::computeStats(channel.blank.shape).volume, 40 * (60 + 2 * leg), 1e-5);
    }
}

TEST(SheetMetal, FlatPatternUndoAndFoldedBody) {
    auto m = base();
    auto& wall = feature(m, Kind::Edge);
    wall.edges = {at(m, 60, 20)};
    wall.length = 15;
    const auto folded = volume(m);
    feature(m, Kind::Flat).grain = 33;
    EXPECT_NEAR(volume(m), folded, 1e-6);
    ASSERT_TRUE(m.flat);
    EXPECT_EQ(m.flat->lines.size(), 1u);
    QTemporaryDir dir;
    const auto file = dir.filePath(QStringLiteral("blank.blpart"));
    ASSERT_TRUE(doc::savePart(m, file));
    auto opened = doc::loadPart(file);
    ASSERT_TRUE(opened.ok);
    doc::Document d(doc::DocumentType::Part, file, std::move(opened.model));
    ASSERT_TRUE(d.model().flat);
    EXPECT_EQ(d.model().flat->grain, 33);
    ASSERT_TRUE(d.transact(QStringLiteral("Open bends"), [](doc::PartModel& next) {
        feature(next, Kind::Unfold);
        return true;
    }));
    EXPECT_TRUE(d.model().bends.empty());
    d.undo();
    EXPECT_EQ(d.model().bends.size(), 1u);
    EXPECT_NEAR(kernel::computeStats(d.model().bodies.front().shape).volume, folded, 1e-5);
}

TEST(SheetMetal, FlatEnclosure) {
    auto m = bench::sheetEnclosure();
    volume(m);
    ASSERT_TRUE(bench::allBuilt(m));
    ASSERT_EQ(m.bodies.size(), 1u);
    const auto flat = kernel::develop(m.bodies.front().named, {}, {}, {});
    EXPECT_EQ(flat.lines.size(), 8u);
    const auto s = kernel::computeStats(flat.blank.shape);
    EXPECT_TRUE(s.valid);
    EXPECT_EQ(s.solids, 1);
    EXPECT_NEAR(s.bbox[5] - s.bbox[2], 1, 1e-5);
}

TEST(SheetMetal, BaseAndOpenProfile) {
    EXPECT_GE(doc::sheetPresets().size(), 6u);
    auto flat = base();
    flat.features.back().sheet.centred = true;
    EXPECT_NEAR(volume(flat), 2400, 1e-6);
    EXPECT_NEAR(kernel::computeStats(flat.bodies.front().shape).bbox[2], -0.5, 1e-5);
    doc::PartModel m;
    auto& sk = sketchIn(m);
    sk.addLine(0, 0, 30, 0);
    sk.addLine(30, 0, 30, 20);
    auto& p = feature(m, Kind::Base, true);
    p.centred = true;
    EXPECT_NEAR(volume(m), (50 - 3 + 1.5 * pi / 2) * 20, 1e-5);
    ASSERT_EQ(m.bends.size(), 1u);
    EXPECT_NEAR(m.bends.front().radius, 1, 1e-6);
    doc::PartModel arc;
    sketchIn(arc).addArc(10, 0, 15, 0, 5, 0);
    feature(arc, Kind::Base, true).centred = true;
    EXPECT_NEAR(volume(arc), 5 * pi * 20, 1e-5);
    EXPECT_EQ(arc.bends.size(), 1u);
}

TEST(SheetMetal, EdgeLengthsAndSetbacks) {
    using Position = kernel::FlangePosition;
    for (double angle : {90., 45.}) {
        for (auto position : {Position::Inside, Position::Outside, Position::BendOutside}) {
            auto m = base();
            auto& p = feature(m, Kind::Edge);
            p.edges.push_back(at(m, 60, 20));
            p.position = position;
            p.angle = angle;
            const double a = angle * pi / 180;
            const double setback = (position == Position::Inside ? 2 : position == Position::Outside ? 1 : 0)
                                   * std::tan(a / 2);
            EXPECT_NEAR(volume(m), 2400 + 40 * (15 + 1.5 * a - setback), 1e-5);
            ASSERT_EQ(m.bends.size(), 1u);
            EXPECT_NEAR(m.bends.front().angle, a, 1e-6);
            EXPECT_NEAR(m.bends.front().allowance(), 1.42 * a, 1e-6);
        }
    }
}

TEST(SheetMetal, HemsAndJog) {
    for (auto type : {kernel::HemType::Open, kernel::HemType::Closed, kernel::HemType::Rolled,
                      kernel::HemType::Teardrop}) {
        auto m = base();
        auto& p = feature(m, Kind::Hem);
        p.edges.push_back(at(m, 60, 20));
        p.hem = type;
        p.angle = 270;
        const auto v = volume(m);
        ASSERT_EQ(m.bends.size(), 1u);
        const double arc = (m.bends.front().radius + 0.5) * m.bends.front().angle;
        EXPECT_NEAR(v, 2400 + 40 * (arc + (type == kernel::HemType::Rolled ? 0 : 15)), 1e-4);
    }
    for (auto kind : {Kind::Bend, Kind::Jog}) {
        auto m = base();
        sketchIn(m).addLine(30, 0, 30, 40);
        feature(m, kind, true);
        const int turns = kind == Kind::Bend ? 1 : 2;
        EXPECT_NEAR(volume(m), 2400 + turns * 40 * (0.5 - 0.42) * pi / 2, 1e-5);
        EXPECT_EQ(m.bends.size(), turns);
    }
}

TEST(SheetMetal, MitredProfileAndPartialEdges) {
    auto m = base();
    auto& sk = sketchIn(m);
    sk.addLine(0, 0, 0, 15);
    sk.addLine(0, 15, -6, 15);
    auto& p = feature(m, Kind::Mitre, true);
    p.edges = {at(m, 0, 20), at(m, 30, 0), at(m, 60, 20)};
    EXPECT_GT(volume(m), 4000);
    EXPECT_EQ(m.bends.size(), 6u);
    for (auto relief : {kernel::SheetRelief::Rectangle, kernel::SheetRelief::Round, kernel::SheetRelief::Tear}) {
        auto partial = base();
        partial.features.back().sheet.rules.relief = relief;
        auto& edge = feature(partial, Kind::Edge);
        edge.edges = {at(partial, 60, 20)};
        edge.start = edge.end = 5;
        EXPECT_GT(volume(partial), 2800);
        EXPECT_EQ(partial.bends.size(), 1u);
    }
}

TEST(SheetMetal, CornerGaps) {
    using Corner = kernel::CornerType;
    for (const auto type : {Corner::Open, Corner::ButtFirst, Corner::ButtSecond, Corner::Overlap}) {
        auto m = base();
        auto& walls = feature(m, Kind::Edge);
        walls.edges = {at(m, 60, 20), at(m, 30, 40)};
        volume(m);
        auto& p = feature(m, Kind::Corner);
        p.edges = {at(m, 62, 39.75, 9.5), at(m, 59.75, 42, 9.5)};
        p.corner = type;
        p.gap = 0.3;
        const auto v = volume(m);
        EXPECT_EQ(m.bends.size(), 2u);
        const double y = type == Corner::Overlap ? 43 : type == Corner::ButtFirst ? 42 : 41 - p.gap;
        const double x = type == Corner::ButtSecond ? 62 : 61 - p.gap;
        EXPECT_FALSE(at(m, 61.5, y, 17).isNull());
        EXPECT_FALSE(at(m, x, 41.5, 17).isNull());
        p.gap = 0.6;
        const auto reduced = volume(m);
        EXPECT_NEAR(v - reduced, (type == Corner::Open ? 2 : 1) * 0.3 * 15, 1e-4);
    }
}

TEST(SheetMetal, BendNeverFillsAHoleInTheAllowance) {
    doc::PartModel m;
    auto& sk = sketchIn(m);
    sketch::addRectangle(sk, {0, 0}, {60, 40});
    sk.addCircle(30, 12, 2); // away from the line midpoint, inside the bend strip
    feature(m, Kind::Base, true);
    sketchIn(m).addLine(30, 0, 30, 40);
    feature(m, Kind::Bend, true);
    doc::rebuild(m);
    EXPECT_EQ(m.features.back().state, doc::FeatureState::Error);
    EXPECT_TRUE(m.features.back().message.contains(QStringLiteral("unbroken strip")));
    ASSERT_EQ(m.bodies.size(), 1u);
    EXPECT_NEAR(kernel::computeStats(m.bodies.front().shape).volume, 2400 - 4 * pi, 1e-5);
    EXPECT_TRUE(m.bends.empty());
}

TEST(SheetMetal, EnclosureAndRules) {
    auto m = bench::sheetEnclosure();
    EXPECT_GT(volume(m), 8000);
    ASSERT_TRUE(bench::allBuilt(m));
    ASSERT_EQ(m.bodies.size(), 1u);
    ASSERT_EQ(m.bends.size(), 8u);
    m.features.pop_back();
    volume(m);
    ASSERT_EQ(m.bends.size(), 4u);
    const auto ref = m.bends.front().inner;
    ASSERT_FALSE(ref.name.empty());
    QString error;
    ASSERT_TRUE(doc::setModelValue(m, QStringLiteral("BaseFlange1.Thickness"), QStringLiteral("1.5mm"), &error));
    m.features[1].sheet.rules.radius = 2;
    m.features[1].sheet.rules.kFactor = 0.36;
    volume(m);
    ASSERT_EQ(m.bends.size(), 4u);
    EXPECT_EQ(kernel::resolve({&m.bodies.front().named}, ref).status, kernel::RefStatus::Exact);
    for (const auto& bend : m.bends) {
        EXPECT_NEAR(bend.radius, 2, 1e-6);
        EXPECT_DOUBLE_EQ(bend.thickness, 1.5);
        EXPECT_DOUBLE_EQ(bend.kFactor, 0.36);
        EXPECT_FALSE(bend.outer.name.empty());
    }
}

TEST(SheetMetal, SaveOpenAndUndo) {
    auto m = base();
    auto& p = feature(m, Kind::Edge);
    p.edges = {at(m, 60, 20)};
    p.radius = 3;
    p.reverse = true;
    volume(m);
    QTemporaryDir folder;
    const auto file = folder.filePath(QStringLiteral("sheet.blpart"));
    ASSERT_TRUE(doc::savePart(m, file));
    auto loaded = doc::loadPart(file);
    ASSERT_TRUE(loaded.ok);
    EXPECT_EQ(loaded.model.features.back().sheet, p);
    doc::Document d(doc::DocumentType::Part, file, loaded.model);
    ASSERT_TRUE(d.transact(QStringLiteral("Change rule"), [](auto& model) {
        model.features[1].sheet.rules.thickness = 2;
        return true;
    }));
    ASSERT_EQ(d.model().bends.size(), 1u);
    EXPECT_EQ(d.model().bends.front().thickness, 2);
    d.undo();
    ASSERT_EQ(d.model().bends.size(), 1u);
    EXPECT_EQ(d.model().bends.front().thickness, 1);
    EXPECT_NEAR(d.model().bends.front().radius, 3, 1e-7);
}

} // namespace
