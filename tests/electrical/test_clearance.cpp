#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyFile.h"
#include "assembly/SubAssembly.h"
#include "bench/ClearanceFixture.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeSphere.hxx>

#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace bl::assembly {
namespace {

Component& place(AssemblyModel& m, const TopoDS_Shape& shape, double x = 0) {
    auto part = std::make_shared<doc::PartModel>();
    part->bodies.emplace_back().shape = shape;
    auto& c = m.components.emplace_back();
    c.part = part;
    c.placement.position = gp_XYZ(x, 0, 0);
    return c;
}

InterferenceResult compare(const AssemblyModel& model, double clearance) {
    return findInterferences(model, {}, {}, true, {.clearance = clearance});
}

void expectGap(const AssemblyModel& model, double value) {
    EXPECT_TRUE(compare(model, value - 1e-5).found.empty());
    const auto r = compare(model, value + 1e-5);
    ASSERT_EQ(r.failed, 0);
    ASSERT_EQ(r.found.size(), 1u);
    const auto& i = r.found[0];
    ASSERT_TRUE(i.gap);
    EXPECT_NEAR(i.gap->distance, value, 1e-6);
    EXPECT_NEAR(i.gap->first.Distance(i.gap->second), value, 1e-6);
    EXPECT_TRUE(i.shape.IsNull());
    EXPECT_EQ(i.volume, 0.);
}

TEST(ElectricalClearance, SpheresBoxesAndBore) {
    AssemblyModel spheres;
    place(spheres, BRepPrimAPI_MakeSphere(3).Shape());
    place(spheres, BRepPrimAPI_MakeSphere(2).Shape(), 5.25);
    expectGap(spheres, 0.25);
    AssemblyModel boxes;
    const auto box = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
    place(boxes, box);
    place(boxes, box, 10.5);
    expectGap(boxes, 0.5);
    EXPECT_TRUE(compare(boxes, 0.5).found.empty());
    boxes.components.back().placement.position.SetY(10.375);
    expectGap(boxes, 0.625);
    AssemblyModel bore;
    place(bore, BRepAlgoAPI_Cut(BRepPrimAPI_MakeCylinder(10, 20).Shape(),
                               BRepPrimAPI_MakeCylinder(5, 20).Shape()).Shape());
    place(bore, BRepPrimAPI_MakeCylinder(4, 20).Shape(), 0.25);
    expectGap(bore, 0.75);
}

TEST(ElectricalClearance, ContainedTouchingAndOverlapping) {
    AssemblyModel m;
    const auto ball = BRepPrimAPI_MakeSphere(2).Shape();
    place(m, BRepPrimAPI_MakeSphere(8).Shape());
    place(m, ball);
    const auto before = findInterferences(m);
    const auto checked = compare(m, 2);
    ASSERT_EQ(before.found.size(), 1u);
    ASSERT_EQ(checked.found.size(), 1u);
    EXPECT_NEAR(checked.found[0].volume, before.found[0].volume, 1e-6);
    EXPECT_FALSE(checked.found[0].gap);
    m.components[1].placement.position.SetX(10);
    EXPECT_TRUE(findInterferences(m).found.empty());
    const auto contact = compare(m, 1);
    ASSERT_EQ(contact.found.size(), 1u);
    ASSERT_TRUE(contact.found.front().gap);
    EXPECT_NEAR(contact.found[0].gap->distance, 0, 1e-7);
    m.components[1].placement.position.SetX(9.5);
    EXPECT_GT(compare(m, 1).found.at(0).volume, 0);
    EXPECT_THROW(compare(m, -1), std::invalid_argument);
}

TEST(ElectricalClearance, SmallestGapOrOneOverlapPerComponentPair) {
    AssemblyModel m;
    auto part = std::make_shared<doc::PartModel>();
    part->bodies.emplace_back().shape = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
    part->bodies.emplace_back().shape = BRepPrimAPI_MakeBox(gp_Pnt(11, 0, 0), 9, 10, 10).Shape();
    m.components.emplace_back().part = part;
    place(m, BRepPrimAPI_MakeBox(1, 1, 1).Shape(), 20.5);
    expectGap(m, 0.5);
    const auto near = compare(m, 12);
    ASSERT_EQ(near.found.size(), 1u);
    EXPECT_DOUBLE_EQ(near.found[0].gap.value().distance, 0.5);
    m.components[1].placement.position.SetX(19.75);
    const auto both = compare(m, 12);
    ASSERT_EQ(both.found.size(), 1u);
    EXPECT_FALSE(both.found[0].gap);
    EXPECT_NEAR(both.found[0].volume, 0.25, 1e-7);
}

TEST(ElectricalClearance, SelectedAgainstRestAndCopies) {
    auto row = bench::clearanceRow();
    EXPECT_TRUE(bench::gapsCorrect(compare(row, 0.5)));
    const QList<QUuid> ids{row.components[0].id, row.components[1].id};
    const auto only = findInterferences(row, ids, {}, true, {.clearance = 0.5});
    ASSERT_EQ(only.found.size(), 1u);
    EXPECT_EQ(only.found.front().first, ids[0]);
    const InterferenceOptions other{0.5, true};
    const auto across = findInterferences(row, ids, {}, true, other);
    ASSERT_EQ(across.found.size(), 1u);
    EXPECT_EQ(across.found.front().first, ids[1]);
    EXPECT_EQ(across.found.front().second, row.components[2].id);
    EXPECT_TRUE(findInterferences(row, {}, [](int, int) { return false; }, true, other).cancelled);
    row.components[2].hidden = true;
    EXPECT_TRUE(findInterferences(row, ids, {}, true, other).found.empty());
}

TEST(ElectricalClearance, SimilarGapsStraddleLimit) {
    auto row = bench::clearanceRow();
    row.components.resize(3);
    row.components[1].placement.position.SetX(10.249999);
    const auto result = compare(row, 0.25);
    ASSERT_EQ(result.found.size(), 1u);
    EXPECT_EQ(result.found[0].first, row.components.front().id);
    EXPECT_NEAR(result.found[0].gap.value().distance, 0.249999, 1e-8);
}

TEST(ElectricalClearance, NestedExceptionsArePerOccurrence) {
    auto sub = std::make_shared<AssemblyModel>(bench::clearanceRow());
    sub->components.resize(3);
    AssemblyModel m;
    auto& top = m.components.emplace_back();
    top.assembly = sub;
    top.part = std::make_shared<doc::PartModel>(asPart(*sub));
    const auto first = compare(m, 0.5);
    ASSERT_EQ(first.found.size(), 2u);
    EXPECT_NE(first.found[0].key(), first.found[1].key());
    m.ignoredFits[first.found[0].key()] = {QStringLiteral("Nominal fit"), false};
    sub->components[0].name = QStringLiteral("Renamed");
    const auto next = compare(m, 0.5);
    ASSERT_EQ(next.found.size(), 1u);
    ASSERT_EQ(next.ignored.size(), 1u);
    EXPECT_EQ(next.found[0].key(), first.found[1].key());
    EXPECT_EQ(next.ignored[0].inside.first, QStringLiteral("Renamed"));
}

TEST(ElectricalClearance, PartsMeantToBeCloseAreFoundWhenTheyOverlap) {
    auto m = bench::clearanceRow();
    m.components.resize(2);
    const auto pair = compare(m, 0.5).found.at(0).key();
    m.ignoredFits[pair] = {QStringLiteral("Shim"), false};
    EXPECT_TRUE(compare(m, 0.5).found.empty());
    m.components[1].placement.position.SetX(9);
    const auto hit = compare(m, 0.5);
    ASSERT_EQ(hit.found.size(), 1u);
    EXPECT_TRUE(hit.found[0].reason.isEmpty());
    EXPECT_TRUE(hit.ignored.empty());
    EXPECT_EQ(findInterferences(m).found.size(), 1u);
    m.ignoredFits[pair].overlap = true; // a press fit
    EXPECT_TRUE(compare(m, 0.5).found.empty());
    ASSERT_EQ(findInterferences(m).ignored.size(), 1u);
}

TEST(ElectricalClearance, IgnoreUndoAndOpen) {
    auto m = bench::clearanceRow();
    m.components.resize(2);
    const auto pair = compare(m, 0.5).found.at(0).key();
    const QString reason = QStringLiteral("Shim allowance");
    QTemporaryDir dir;
    PartCache cache;
    AssemblyDocument d(QStringLiteral("Test"), m, cache);
    ASSERT_TRUE(d.transact(QStringLiteral("Ignore"), [&](AssemblyModel& model) {
        model.ignoredFits[pair] = {reason, true};
        return true;
    }));
    const auto file = dir.filePath(QStringLiteral("row.blasm"));
    QString error;
    ASSERT_TRUE(saveAssembly(d.committed(), file, &error)) << error.toStdString();
    d.undo();
    EXPECT_TRUE(d.committed().ignoredFits.empty());
    d.redo();
    EXPECT_EQ(d.committed().ignoredFits.at(pair), (FitException{reason, true}));
    const auto back = loadAssembly(file);
    ASSERT_TRUE(back.ok) << back.error.toStdString();
    m.ignoredFits = back.model.ignoredFits;
    std::swap(m.components[0], m.components[1]);
    m.components[1].name = QStringLiteral("Replacement name");
    const auto ignored = compare(m, 0.5);
    EXPECT_TRUE(ignored.found.empty());
    ASSERT_EQ(ignored.ignored.size(), 1u);
    EXPECT_EQ(ignored.ignored[0].reason, reason);
    EXPECT_EQ(ignored.ignored[0].key(), pair);
    EXPECT_EQ(findInterferences(m, {}, {}, true, {0.5, false, false}).found.size(), 1u);
}

} // namespace
} // namespace bl::assembly
