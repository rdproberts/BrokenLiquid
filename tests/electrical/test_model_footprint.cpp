#include "BoardHand.h"
#include "bench/ModelFootprintFixture.h"
#include "board/BoardDocument.h"
#include "board/Library.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"

#include <BRepBuilderAPI_Transform.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCone.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakeWedge.hxx>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

namespace bl::board {
namespace {
using byhand::at;
using byhand::mm;

TEST(BoardModelFootprint, FortySquarePins) {
    const auto work = bench::headerLands(bench::Header{20, 2}.shape());
    EXPECT_TRUE(bench::headerFits(work));
}

doc::PartModel connector(double pitch = 2.54) {
    doc::PartModel m;
    auto box = [&](double x, double w, double d, double h, bool back) {
        auto& f = m.features.emplace_back();
        f.type = doc::FeatureType::Primitive;
        f.body = QUuid::createUuid();
        f.name = QStringLiteral("Box%1").arg(m.features.size());
        auto& p = f.primitive;
        p.width = w;
        p.depth = d;
        p.height = h;
        p.x = x;
        p.reverse = back;
        p.merge = false;
    };
    box(0, 14, 4, 2, true);
    for (int i = 0; i < 4; ++i)
        box(-4 + i * pitch, .64, .64, 4, false);
    bench::Header h{4, 1, pitch};
    h.first = gp_Pnt(-4, 0, 4);
    m.features.push_back(h.connection());
    doc::rebuild(m);
    return m;
}
QList<PickedEnd> row(const PinModel& model, int count = 4) {
    for (auto& group : model.banks) {
        if (group.ends.size() != count || model.ends[group.ends.first()].out.Z() < .99)
            continue;
        QList<PickedEnd> out;
        for (int i = 0; i < count; ++i)
            out.append({group.ends[i], group.numbers[i]});
        return out;
    }
    return {};
}

TEST(BoardModelFootprint, NativeConnectorFollowsItsOwnPinsWithinAHundredth) {
    QTemporaryDir dir;
    const auto path = dir.filePath("header.blpart");
    ASSERT_TRUE(doc::savePart(connector(), path));
    const auto model = readPinModel(path);
    const auto picks = row(model);
    ASSERT_EQ(picks.size(), 4);
    FootprintEdit edit("Header");
    edit.set(fitModel(edit.work(), model, picks, true));
    ASSERT_EQ(edit.drawing().pads.size(), 4);
    EXPECT_TRUE(edit.problems().empty()) << edit.problems().join(" / ").toStdString();
    for (int i = 0; i < 4; ++i) {
        const auto& pad = edit.pad(i);
        EXPECT_NEAR(planar::toMm(pad.at.x), i * 2.54, .01);
        EXPECT_NEAR(planar::toMm(pad.at.y), 0, .01);
        ASSERT_TRUE(pad.hole);
        EXPECT_NEAR(planar::toMm(pad.hole->width), std::hypot(.64, .64) + .2, .01);
    }
    auto initial = edit.work();
    const auto file = dir.filePath("editor.json");
    edit.save(file);
    FootprintEdit restored("Other");
    restored.open(file);
    EXPECT_EQ(restored.work(), initial);
    ASSERT_TRUE(doc::savePart(connector(2.8), path));
    const auto change = refreshModel(restored.work());
    ASSERT_FALSE(change.notes.empty());
    EXPECT_EQ(restored.work(), initial);
    restored.set(change.work);
    EXPECT_NEAR(planar::toMm(restored.pad(3).at.x), 8.4, .01);
    EXPECT_TRUE(restored.undo());
    EXPECT_EQ(restored.work(), initial);
    restored.change([](auto& f) { f.pads[2].at.x += mm; });
    EXPECT_FALSE(restored.problems().isEmpty());
    EXPECT_EQ(refreshModel(restored.work()).work.drawing.pads, restored.drawing().pads);
    ASSERT_TRUE(QFile::remove(path));
    EXPECT_THROW(refreshModel(restored.work()), std::runtime_error);
    EXPECT_TRUE(restored.undo());
    EXPECT_TRUE(restored.problems().empty());
}

TEST(BoardModelFootprint, TwoPairsSetRotationAndHeightAndRejectASlant) {
    auto model = pinModelOf(connector());
    auto picks = row(model);
    ASSERT_EQ(picks.size(), 4);
    auto work = FootprintEdit("Pair").work();
    work.drawing = byhand::drilled("Pair", {byhand::hole(4, 7, 1.2), byhand::hole(4, 9.54, 1.2),
                                            byhand::hole(4, 12.08, 1.2), byhand::hole(4, 14.62, 1.2)});
    picks.resize(2);
    const auto mounted = fitModel(work, model, picks, false);
    const auto t = poseOf(mounted.drawing.body);
    EXPECT_NEAR(gp_Pnt(-4, 0, 0).Transformed(t).Distance(gp_Pnt(4, 7, 0)), 0, .01);
    EXPECT_NEAR(gp_Pnt(-1.46, 0, 0).Transformed(t).Distance(gp_Pnt(4, 9.54, 0)), 0, .01);
    auto result = checkSeat(mounted.drawing);
    EXPECT_EQ(result.spaces.size(), 4);
    EXPECT_TRUE(result.problems.empty()) << result.problems.join(" / ").toStdString();
    FootprintEdit edit("Other");
    edit.set(mounted);
    edit.change([](auto& f) { f.body.offset[2] -= 1; });
    EXPECT_TRUE(edit.problems().join(" ").contains("under the board"));
    model.ends[picks[1].index].out = gp_Dir(1, 0, 1);
    try {
        fitModel(work, model, picks, false);
        FAIL();
    } catch (const std::runtime_error& e) {
        EXPECT_NE(std::string(e.what()).find("slant"), std::string::npos);
    }
}

TEST(BoardModelFootprint, AChangedPitchDoesNotMoveExistingPads) {
    QTemporaryDir folder;
    const auto path = folder.filePath("first.blpart");
    ASSERT_TRUE(doc::savePart(connector(), path));
    const auto model = readPinModel(path);
    auto picks = row(model);
    ASSERT_EQ(picks.size(), 4);
    auto made = fitModel(FootprintEdit("Socket").work(), model, picks, true);
    const auto fixed = fitModel(made, model, picks, false);
    EXPECT_TRUE(refreshModel(fixed).notes.empty());
    ASSERT_TRUE(doc::savePart(connector(3.1), path));
    const auto update = refreshModel(fixed);
    EXPECT_FALSE(update.notes.empty());
    EXPECT_EQ(update.work.drawing.pads, fixed.drawing.pads);
    EXPECT_FALSE(checkSeat(update.work.drawing).problems.empty());
}

TEST(BoardModelFootprint, TwoRoundPinsWithAPlatedHoleAllowance) {
    doc::PartModel part;
    part.bodies.emplace_back().shape = BRepPrimAPI_MakeBox(gp_Pnt(-2, -2, -3), 8, 4, 3).Shape();
    for (double x : {0., 4.})
        part.bodies.emplace_back().shape =
            BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, 0, 0), gp::DZ()), .5, 3).Shape();
    const auto model = pinModelOf(part);
    const auto ends = row(model, 2);
    ASSERT_EQ(ends.size(), 2);
    auto work = fitModel(FootprintEdit("Round").work(), model, ends, true);
    for (const auto& pad : work.drawing.pads) {
        ASSERT_TRUE(pad.hole);
        EXPECT_TRUE(pad.hole->plated);
        EXPECT_NEAR(planar::toMm(pad.hole->width), 1.2, .01);
    }
    auto report = checkSeat(work.drawing);
    EXPECT_TRUE(report.problems.empty());
    ASSERT_EQ(report.spaces.size(), 2);
    EXPECT_TRUE(report.spaces[0].contains("0.100"));
    work.drawing.body.offset[0] += .25;
    EXPECT_FALSE(checkSeat(work.drawing).problems.empty());
}

TEST(BoardModelFootprint, BentStepLeadsAndRoundPeg) {
    QTemporaryDir folder;
    const auto path = folder.filePath("bent.step");
    TopoDS_Compound shape;
    BRep_Builder builder;
    builder.MakeCompound(shape);
    auto add = [&](double x, double y, double z, double w, double d, double h) {
        builder.Add(shape, BRepPrimAPI_MakeBox(gp_Pnt(x, y, z), w, d, h).Shape());
    };
    add(-4, -2, 2, 8, 4, 3);
    for (double x : {-2., 2.}) {
        add(x - .25, 1.8, .2, .5, .2, 1.8);
        add(x - .25, 1.8, 0, .5, 1.6, .2);
    }
    builder.Add(shape, BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(0, 0, -1), gp::DZ()), .5, 3).Shape());
    ASSERT_TRUE(kernel::exportStep(shape, path.toStdWString()));
    const auto model = readPinModel(path);
    QList<PickedEnd> picked;
    int peg = -1;
    for (int i = 0; i < int(model.ends.size()); ++i) {
        const auto& e = model.ends[i];
        if (e.out.Z() > -.99)
            continue;
        if (e.round)
            peg = i;
        else if (std::abs(e.at.Z()) < .01)
            picked.append({i, QString::number(picked.size() + 1)});
    }
    ASSERT_EQ(picked.size(), 2);
    ASSERT_GE(peg, 0);
    picked.append(PickedEnd{peg, {}});
    FootprintEdit edit("Bent");
    edit.set(fitModel(edit.work(), model, picked, true));
    EXPECT_TRUE(edit.problems().empty()) << edit.problems().join(" / ").toStdString();
    EXPECT_FALSE(edit.pad(0).hole);
    EXPECT_NEAR(planar::toMm(edit.pad(0).size.x), 2.6, .01);
    EXPECT_NEAR(planar::toMm(edit.pad(0).size.y), .6, .01);
    ASSERT_TRUE(edit.pad(2).hole);
    EXPECT_FALSE(edit.pad(2).hole->plated);
    EXPECT_TRUE(copperOf(edit.pad(2)).empty());
    EXPECT_NEAR(planar::toMm(edit.pad(2).hole->width), 1.2, .01);
    EXPECT_EQ(checkSeat(edit.drawing()).spaces.size(), 3);
}

TEST(BoardModelFootprint, CablesSeeThePlacedAndTurnedOverConnection) {
    QTemporaryDir folder;
    const auto path = folder.filePath("header.blpart");
    ASSERT_TRUE(doc::savePart(connector(), path));
    const auto model = readPinModel(path);
    auto work = fitModel(FootprintEdit("Header").work(), model, row(model), true);
    byhand::Hand hand;
    applyModel(hand.d, work);
    const Place bottom{at(20, 20), 90, true}, top{at(40, 20), 0, false};
    hand.add("J1", work.drawing, bottom);
    hand.add("J2", work.drawing, top);
    settle(hand.d);
    ASSERT_TRUE(QFile::remove(path));
    auto first = solidOf(hand.d);
    ASSERT_EQ(first->connections.size(), 2u);
    for (int i = 0; i < 2; ++i) {
        const auto& pins = first->connections[i].pins;
        ASSERT_EQ(pins.size(), 4u);
        for (int j = 0; j < 4; ++j) {
            const auto& pad = work.drawing.pads[j];
            const Point centre = (i == 0 ? bottom : top).apply(pad.at);
            EXPECT_EQ(pins[j].number, pad.number);
            EXPECT_NEAR(pins[j].at.X(), planar::toMm(centre.x), .01);
            EXPECT_NEAR(pins[j].at.Y(), planar::toMm(centre.y), .01);
        }
    }
    EXPECT_GT(first->connections[0].axes.Direction().Z(), .99);
    EXPECT_LT(first->connections[1].axes.Direction().Z(), -.99);
    EXPECT_NE(first->connections[0].id, first->connections[1].id);
    EXPECT_EQ(solidOf(hand.d)->connections[0].id, first->connections[0].id);
}

// A housing on pins that point down, like connectors are drawn by their makers.
struct Solids {
    doc::PartModel part;
    void add(const TopoDS_Shape& shape) { part.bodies.emplace_back().shape = shape; }
    void box(double x, double y, double z, double w, double d, double h) {
        add(BRepPrimAPI_MakeBox(gp_Pnt(x - w / 2, y - d / 2, z), w, d, h).Shape());
    }
    void round(double x, double y, double z, double diameter, double h) {
        add(BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, y, z), gp::DZ()), diameter / 2, h).Shape());
    }
    // 0.64 mm square, and 0.3 mm at its end.
    void pointed(double x, double y, double length) {
        box(x, y, -length + 0.5, 0.64, 0.64, length - 0.5);
        BRepPrimAPI_MakeWedge tip(gp_Ax2(gp_Pnt(x - 0.32, y - 0.32, -length + 0.5), gp::DY(), gp::DX()), 0.64, 0.5, 0.64, 0.17, 0.17, 0.47, 0.47);
        add(tip.Shape());
    }
    PinModel model() const {
        auto out = pinModelOf(part);
        out.file = "Body.step";
        out.bytes = "a model";
        return out;
    }
};
// The ends that face down and have this size, from left to right.
QList<PickedEnd> endsDown(const PinModel& model, double size, int first = 1) {
    QList<PickedEnd> out;
    for (int i = 0; i < int(model.ends.size()); ++i)
        if (model.ends[size_t(i)].out.Z() < -.99 && std::abs(model.ends[size_t(i)].size - size) < .01)
            out.append(PickedEnd{i, {}});
    std::ranges::sort(out, {}, [&](const PickedEnd& e) { return model.ends[size_t(e.index)].at.X(); });
    for (auto& end : out)
        end.number = QString::number(first++);
    return out;
}
double holeIn(const FootprintWork& work, int pad) { return planar::toMm(work.drawing.pads[pad].hole->width); }
double lift(const FootprintWork& work) { return work.drawing.body.offset[2]; }

TEST(BoardModelFootprint, HolesFitThePinsAndNotTheirPoints) {
    Solids s;
    s.box(2.54, 0, 0, 10, 5, 4);
    for (int i = 0; i < 3; ++i)
        s.pointed(i * 2.54, 0, 3);
    const auto model = s.model();
    const auto picks = endsDown(model, .3);
    ASSERT_EQ(picks.size(), 3);
    const auto work = fitModel(FootprintEdit("Pointed").work(), model, picks, true);
    for (int i = 0; i < 3; ++i)
        EXPECT_NEAR(holeIn(work, i), std::hypot(.64, .64) + .2, .01);
    EXPECT_TRUE(checkSeat(work.drawing).problems.empty());
    EXPECT_NEAR(lift(work), 0, .001);
}

TEST(BoardModelFootprint, TheHousingAndTheSidesOfPinsAreNoContacts) {
    Solids s;
    s.box(2.54, 0, 0, 10, 5, 4);
    for (int i = 0; i < 3; ++i)
        s.box(i * 2.54, 0, -3, .64, .64, 3);
    const auto model = s.model();
    EXPECT_EQ(model.banks.size(), 1); // the row, and no flat side of it
    for (const auto& end : model.ends)
        if (end.out.Z() < -.99)
            EXPECT_NEAR(end.size, .64, .001);
}

TEST(BoardModelFootprint, StandsOnItsFeetOrOnItsRim) {
    Solids feet;
    feet.box(2, 0, 0, 10, 6, 4);
    for (double x : {0., 4.})
        feet.round(x, 0, -3, .8, 3);
    for (double x : {-2., 6.})
        feet.box(x, 2, -.4, .6, .6, .4);
    auto model = feet.model();
    auto work = fitModel(FootprintEdit("Feet").work(), model, endsDown(model, .8), true);
    EXPECT_NEAR(work.drawing.seat->height, 4.4, .01);
    EXPECT_TRUE(checkSeat(work.drawing).problems.empty()) << checkSeat(work.drawing).problems.join(" / ").toStdString();

    Solids hollow; // 1.5 mm high walls round the pins
    hollow.box(2, 0, 0, 10, 6, 4);
    for (double y : {-2.75, 2.75})
        hollow.box(2, y, -1.5, 10, .5, 1.5);
    for (double x : {0., 4.})
        hollow.round(x, 0, -4, .8, 4);
    model = hollow.model();
    work = fitModel(FootprintEdit("Rim").work(), model, endsDown(model, .8), true);
    EXPECT_NEAR(work.drawing.seat->height, 5.5, .01);
    EXPECT_TRUE(checkSeat(work.drawing).problems.empty());
}

TEST(BoardModelFootprint, WhatIsNotPickedIsFoundUnderTheBoard) {
    Solids s;
    s.box(2, 0, 0, 10, 8, 4);
    for (double x : {0., 4.})
        s.round(x, 0, -3, .8, 3);
    s.round(2, 3, -1.8, 1.5, 1.8);
    const auto model = s.model();
    auto picks = endsDown(model, .8);
    ASSERT_EQ(picks.size(), 2);
    auto work = fitModel(FootprintEdit("Peg").work(), model, picks, true);
    EXPECT_TRUE(checkSeat(work.drawing).problems.join(" ").contains("1.80 mm under the board at (2.00, 3.00)"))
        << checkSeat(work.drawing).problems.join(" / ").toStdString();
    EXPECT_EQ(footprintFrom(toJson(work.drawing)), work.drawing);
    auto drilled = work.drawing; // a hole made by hand is as good
    drilled.pads.append(byhand::hole(2, 3, 2));
    drilled.pads.last().number.clear();
    drilled.pads.last().hole->plated = false;
    EXPECT_FALSE(checkSeat(drilled).problems.join(" ").contains("under the board"));
    picks << endsDown(model, 1.5, 3);
    picks.last().number.clear();
    work = fitModel(FootprintEdit("Peg").work(), model, picks, true);
    EXPECT_TRUE(checkSeat(work.drawing).problems.empty());
}

TEST(BoardModelFootprint, AMirroredModelStandsTheSameWayUp) {
    Solids s;
    s.box(2, 0, 0, 10, 6, 4);
    for (double x : {0., 4.})
        s.round(x, 0, -3, .8, 3);
    gp_Trsf mirror;
    mirror.SetMirror(gp_Ax2(gp_Pnt(0, 0, 0), gp::DX()));
    Solids other;
    for (const auto& body : s.part.bodies)
        other.add(BRepBuilderAPI_Transform(body.shape, mirror, true).Shape());
    const auto model = other.model();
    const auto picks = endsDown(model, .8);
    ASSERT_EQ(picks.size(), 2);
    EXPECT_NEAR(lift(fitModel(FootprintEdit("Mirrored").work(), model, picks, true)), 0, .001);
}

TEST(BoardModelFootprint, PrintsSayWhatItIsAndKeepClearOfPads) {
    Solids s;
    s.box(3.81, 0, 0, 12, 1.8, 4); // narrower than its pads, so that the outline is broken there
    for (int i = 0; i < 4; ++i)
        s.round(i * 2.54, 0, -3, 1.2, 3);
    const auto model = s.model();
    auto work = fitModel(FootprintEdit("Narrow").work(), model, endsDown(model, 1.2), true);
    FootprintEdit edit("Narrow");
    edit.set(work);
    EXPECT_TRUE(edit.problems().empty()) << edit.problems().join(" / ").toStdString();
    int lines = 0;
    QStringList words;
    for (const auto& print : work.drawing.prints) {
        if (const auto* text = std::get_if<PrintText>(&print.shape))
            words << text->text;
        if (const auto* line = std::get_if<PrintLine>(&print.shape); line && print.layer.kind == LayerKind::Silkscreen) {
            ++lines;
            for (const auto& pad : work.drawing.pads)
                for (double t : {0., .25, .5, .75, 1.}) {
                    const Point at{std::llround(line->from.x + t * (line->to.x - line->from.x)),
                                   std::llround(line->from.y + t * (line->to.y - line->from.y))};
                    EXPECT_GE(copperOf(pad).distance(planar::Area::circle(at, line->width / 2)), 199'000);
                }
        }
    }
    EXPECT_GT(lines, 5);
    EXPECT_EQ(words, (QStringList{"{reference}", "{reference}", "{value}"}));
    ASSERT_TRUE(work.drawing.pinOne); // where the body does not hide it
    EXPECT_TRUE(work.drawing.pinOne->x < planar::fromMm(-2.19 + .15) || std::abs(work.drawing.pinOne->y) > planar::fromMm(.9));
}

TEST(BoardModelFootprint, FlatPartsArePlacedByTheirMiddle) {
    Solids s;
    s.box(10, 5, .5, 8, 4, 3);
    for (double x : {7., 9., 11., 13.})
        s.box(x, 2, 0, .4, 1.5, .2);
    const auto model = s.model();
    const auto work = fitModel(FootprintEdit("Flat").work(), model, endsDown(model, .4), true);
    ASSERT_EQ(work.drawing.pads.size(), 4);
    EXPECT_NEAR(planar::toMm(work.drawing.pads[0].at.x), -3, .001);
    EXPECT_NEAR(planar::toMm(work.drawing.pads[3].at.x), 3, .001);
    EXPECT_NEAR(planar::toMm(work.drawing.pads[3].at.y), 0, .001);
}

TEST(BoardModelFootprint, CopiesOfAModelDoNotPileUp) {
    auto model = pinModelOf(connector());
    model.file = "Header.blpart";
    model.bytes = "first";
    const auto picks = row(model);
    auto work = fitModel(FootprintEdit("Header").work(), model, picks, true);
    WholePart whole{.part = {.name = "Header", .symbol = "connector-04"}};
    addModel(whole, work);
    Design design;
    applyModel(design, work);
    work.model = "second";
    addModel(whole, work);
    applyModel(design, work);
    EXPECT_EQ(whole.models.keys(), QStringList{"Header.blpart"});
    EXPECT_EQ(whole.models.first(), "second");
    EXPECT_EQ(design.models.keys(), QStringList{"Header.blpart"});

    // Back in a library its components get the model as well.
    QTemporaryDir folder;
    savePart(folder.path(), whole);
    work.model = "third";
    saveModel(folder.path(), work);
    const auto library = Library::read(folder.path());
    const auto again = library->whole(*library->find("Header"));
    EXPECT_EQ(again.part.footprints.size(), 1);
    EXPECT_EQ(again.part.footprints[0].footprint, "Header");
    EXPECT_EQ(again.models.value(again.part.footprints[0].model), "third");
}
} // namespace
} // namespace bl::board
