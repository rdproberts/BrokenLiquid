#include "bench/CheckBoard.h"
#include "board/BoardDocument.h"

#include <gtest/gtest.h>

#include <future>
#include <map>
#include <numeric>
#include <random>
#include <set>

namespace bl::board {
namespace {

using planar::Area;
using planar::Distance;
using bench::idOf;

constexpr Length um = 1000, mm = planar::kPerMm;
const Layer kTop{}, kBottom{LayerKind::Copper, true}, kSilk{LayerKind::Silkscreen}, kMask{LayerKind::Mask};

std::string nameOf(const Piece& p) {
    return "PTVAprdke"[static_cast<int>(p.kind)] + p.id.toString().mid(1, 8).toStdString() + "/" + std::to_string(p.index);
}
std::string nameOf(const Breach& b) {
    return nameOf(b.what) + (b.other ? " by " + nameOf(*b.other) : "") + " " + (b.rule ? keyOf(*b.rule) : "enters");
}
std::string namesOf(const std::vector<Breach>& all) {
    std::set<std::string> names;
    for (const Breach& b : all) names.insert(nameOf(b));
    return std::accumulate(names.begin(), names.end(), std::string(), [](std::string a, const std::string& b) { return a + b + "\n"; });
}

// --- one rule at a time ---------------------------------------------------------------------------------

struct Bench {
    Design d;
    Check check;
    QUuid a = QUuid::createUuid(), b = QUuid::createUuid();

    Bench() {
        d.circuit.nets = {Net{.id = a, .name = "A", .given = true}, Net{.id = b, .name = "B", .given = true}};
        d.rules.set({}, {{Rule::Clearance, 200 * um}, {Rule::TrackMin, 100 * um}});
    }
    QUuid part(const Pad& pad, Point at, const QUuid& net, const std::function<void(Footprint&)>& more = {}) {
        Footprint f;
        f.name = QStringLiteral("F%1").arg(d.footprints.size());
        f.pads = {pad};
        f.pads[0].number = "1";
        f.courtyard = {{-10 * um, -10 * um}, {10 * um, -10 * um}, {10 * um, 10 * um}, {-10 * um, 10 * um}};
        if (more) more(f);
        const Component c{.id = QUuid::createUuid(), .reference = f.name, .footprint = f.name};
        d.keep(f);
        d.circuit.components.append(c);
        if (!net.isNull()) d.circuit.nets[net == a ? 0 : 1].pins.append({{}, c.id, "1"});
        const QUuid id = QUuid::createUuid();
        d.layout.placements.put({.id = id, .component = c.id, .place = {at}});
        return id;
    }
    QUuid move(const QUuid& id, Point to) {
        d.layout.placements.edit(id, [&](Placement& p) { p.place.at = to; });
        return id;
    }
    std::vector<Breach> at(const QUuid& id) {
        check.follow(d);
        return check.at(id);
    }
    // The one thing that is wrong, and that rule.
    void expect(const QUuid& id, Rule rule, Length limit, double found, int line) {
        const auto all = at(id);
        ASSERT_EQ(all.size(), 1u) << line << "\n" << namesOf(all);
        ASSERT_TRUE(all[0].rule) << line;
        EXPECT_STREQ(keyOf(*all[0].rule), keyOf(rule)) << line;
        EXPECT_EQ(all[0].limit, limit) << line;
        EXPECT_NEAR(all[0].found.nm, found, 1e-6) << line;
    }
    void expectNothing(const QUuid& id, int line) { EXPECT_EQ(namesOf(at(id)), "") << line; }
};
Pad disc(Length size) { return {.shape = PadShape::Circle, .size = {size, size}}; }
Pad drilled(Length size, Length hole, bool plated = true) {
    Pad pad = disc(size);
    pad.hole = Hole{hole, hole, plated};
    return pad;
}

TEST(BoardCheck, CopperKeepsItsDistanceToTheNanometre) {
    Bench t;
    const QUuid one = QUuid::createUuid(), other = QUuid::createUuid();
    t.d.layout.tracks.put({.id = one, .net = t.a, .width = 200 * um, .from = {0, 0}, .to = {5 * mm, 0}});
    const auto put = [&](Point from, Point to, QUuid net, Layer layer = kTop) {
        t.d.layout.tracks.put({.id = other, .net = net, .layer = layer, .width = 200 * um, .from = from, .to = to});
    };
    put({0, 400 * um}, {5 * mm, 400 * um}, t.b);
    t.expectNothing(one, __LINE__);
    t.expectNothing(other, __LINE__);
    put({0, 400 * um - 1}, {5 * mm, 400 * um}, t.b);
    t.expect(one, Rule::Clearance, 200 * um, 200 * um - 1, __LINE__);
    t.expect(other, Rule::Clearance, 200 * um, 200 * um - 1, __LINE__);
    EXPECT_EQ(t.at(one)[0].other, (Piece{Piece::Kind::Track, other}));
    EXPECT_EQ(t.at(one)[0].layer, kTop);
    put({0, 400 * um - 1}, {5 * mm, 400 * um}, t.a); // of the same net
    t.expectNothing(one, __LINE__);
    put({0, 0}, {5 * mm, 5 * mm}, t.b, kBottom);
    t.expectNothing(one, __LINE__);
    put({0, 0}, {5 * mm, 5 * mm}, t.b);
    t.expect(one, Rule::Clearance, 200 * um, 0, __LINE__);
    put({0, 0}, {5 * mm, 5 * mm}, {}); // joined to nothing, so in everybody's way
    t.expect(one, Rule::Clearance, 200 * um, 0, __LINE__);

    // A class and a layer of its own.
    t.d.circuit.classes.assigned[t.b] = "supply";
    t.d.rules.set({"supply", {}, kTop}, {{Rule::Clearance, 1 * mm}});
    put({0, 1200 * um}, {5 * mm, 1200 * um}, t.b);
    t.expectNothing(one, __LINE__);
    put({0, 1200 * um - 1}, {5 * mm, 1200 * um}, t.b);
    t.expect(one, Rule::Clearance, 1 * mm, 1 * mm - 1, __LINE__);
    EXPECT_EQ(t.at(one)[0].from, (Scope{"supply", {}, kTop}));
    t.d.rules.set({"supply", {}, kTop}, {{Rule::Clearance, 0}}); // still no short circuit
    put({0, 200 * um + 1}, {5 * mm, 200 * um + 1}, t.b);
    t.d.rules.set({"supply", "signal"}, {{Rule::Clearance, 0}});
    t.expectNothing(one, __LINE__);
    put({0, 200 * um}, {5 * mm, 200 * um}, t.b);
    t.expect(one, Rule::Clearance, 1, 0, __LINE__);
}

TEST(BoardCheck, DistancesOfPadsAndHoles) {
    Bench t;
    t.d.rules.set({}, {{Rule::PadClearance, 250 * um}, {Rule::PadTrack, 300 * um}, {Rule::HoleClearance, 400 * um}, {Rule::HoleSpacing, 900 * um},
                       {Rule::ViaSpacing, 800 * um}, {Rule::MaskBridge, 0}, {Rule::UnplatedMin, 100 * um}, {Rule::Ring, 0}, {Rule::ViaRing, 0}});
    const QUuid one = t.part(disc(1 * mm), {0, 0}, t.a), other = t.part(disc(1 * mm), {1250 * um, 0}, t.b);
    t.expectNothing(one, __LINE__);
    t.move(other, {1250 * um - 1, 0});
    t.expect(one, Rule::PadClearance, 250 * um, 250 * um - 1, __LINE__);
    t.d.rules.set({}, {{Rule::Clearance, 260 * um}}); // the general rule holds for pads too
    t.expect(one, Rule::Clearance, 260 * um, 250 * um - 1, __LINE__);
    t.d.rules.set({}, {{Rule::Clearance, 200 * um}});
    t.move(other, {9 * mm, 0});

    const QUuid track = QUuid::createUuid();
    t.d.layout.tracks.put({.id = track, .net = t.b, .width = 200 * um, .from = {-1 * mm, 900 * um}, .to = {1 * mm, 900 * um}});
    t.expectNothing(track, __LINE__);
    t.d.layout.tracks.edit(track, [](Track& k) { k.from.y = k.to.y = 900 * um - 1; });
    t.expect(track, Rule::PadTrack, 300 * um, 300 * um - 1, __LINE__);
    t.d.layout.tracks.remove(track);

    // Nothing but a hole, 1 mm wide: from the copper of a pad, and from the hole in another.
    const QUuid hole = t.part(drilled(1 * mm, 1 * mm, false), {0, 1400 * um}, {});
    t.expectNothing(hole, __LINE__);
    t.move(hole, {0, 1400 * um - 1});
    t.expect(hole, Rule::HoleClearance, 400 * um, 400 * um - 1, __LINE__);
    const QUuid joined = t.part(drilled(600 * um, 300 * um), {9 * mm, 3 * mm}, t.a), near = t.part(drilled(600 * um, 300 * um), {9 * mm, 4200 * um}, t.a);
    t.expectNothing(joined, __LINE__);
    t.move(near, {9 * mm, 4200 * um - 1});
    t.expect(joined, Rule::HoleSpacing, 900 * um, 900 * um - 1, __LINE__); // of one net or not

    const Via via{.id = QUuid::createUuid(), .net = t.a, .at = {-5 * mm, 0}};
    Via second = via;
    second.id = QUuid::createUuid();
    second.at.y = 1100 * um;
    t.d.layout.vias.put(via);
    t.d.layout.vias.put(second);
    t.expectNothing(via.id, __LINE__);
    second.at.y -= 1;
    t.d.layout.vias.put(second);
    t.expect(via.id, Rule::ViaSpacing, 800 * um, 800 * um - 1, __LINE__);
}

TEST(BoardCheck, SizesOfTracksViasAndHoles) {
    Bench t;
    t.d.rules.set({}, {{Rule::TrackMin, 150 * um}, {Rule::TrackMax, 800 * um}, {Rule::ViaHoleMin, 200 * um}, {Rule::ViaDiameterMin, 450 * um},
                       {Rule::ViaRing, 120 * um}, {Rule::HoleMin, 150 * um}, {Rule::HoleMax, 5 * mm}, {Rule::UnplatedMin, 500 * um}, {Rule::Ring, 180 * um}});
    const QUuid track = QUuid::createUuid(), via = QUuid::createUuid();
    for (const auto& [width, wrong] : {std::pair(150 * um, 0), {150 * um - 1, 1}, {800 * um, 0}, {800 * um + 1, 2}}) {
        t.d.layout.tracks.put({.id = track, .net = t.a, .width = width, .to = {1 * mm, 0}});
        if (wrong) {
            t.expect(track, wrong == 1 ? Rule::TrackMin : Rule::TrackMax, wrong == 1 ? 150 * um : 800 * um, static_cast<double>(width), __LINE__);
        } else {
            t.expectNothing(track, __LINE__);
        }
    }
    t.d.layout.tracks.remove(track);
    const auto put = [&](Length size, Length hole) { t.d.layout.vias.put({.id = via, .net = t.a, .size = size, .hole = hole}); };
    put(450 * um, 200 * um);
    t.expectNothing(via, __LINE__);
    put(450 * um, 200 * um - 1);
    t.expect(via, Rule::ViaHoleMin, 200 * um, 200 * um - 1, __LINE__);
    put(450 * um - 1, 200 * um);
    t.expect(via, Rule::ViaDiameterMin, 450 * um, 450 * um - 1, __LINE__);
    put(450 * um, 210 * um);
    t.expectNothing(via, __LINE__);
    put(450 * um, 210 * um + 1);
    t.expect(via, Rule::ViaRing, 120 * um, 120 * um - 0.5, __LINE__);
    t.d.layout.vias.remove(via);

    const auto wrong = [&](const Pad& pad, Rule rule, Length limit, double found, int line) { t.expect(t.part(pad, {t.d.footprints.size() * 9 * mm, 0}, t.a), rule, limit, found, line); };
    const auto right = [&](const Pad& pad, int line) { t.expectNothing(t.part(pad, {t.d.footprints.size() * 9 * mm, 0}, t.a), line); };
    right(drilled(1 * mm, 150 * um), __LINE__);
    wrong(drilled(1 * mm, 150 * um - 1), Rule::HoleMin, 150 * um, 150 * um - 1, __LINE__);
    right(drilled(6 * mm, 5 * mm), __LINE__);
    wrong(drilled(6 * mm, 5 * mm + 2), Rule::HoleMax, 5 * mm, 5 * mm + 2, __LINE__);
    right(drilled(500 * um, 500 * um, false), __LINE__);
    wrong(drilled(500 * um, 500 * um - 1, false), Rule::UnplatedMin, 500 * um, 500 * um - 1, __LINE__);
    right(drilled(660 * um, 300 * um), __LINE__);
    wrong(drilled(660 * um - 2, 300 * um), Rule::Ring, 180 * um, 180 * um - 1, __LINE__);
    // Long pads and slots, turned; and a pad that is any shape.
    Pad pad{.shape = PadShape::Obround, .size = {960 * um, 2160 * um}, .angle = 30, .hole = Hole{600 * um, 1800 * um}};
    right(pad, __LINE__);
    pad.hole->height += 2;
    wrong(pad, Rule::Ring, 180 * um, 180 * um - 1, __LINE__);
    pad = {.shape = PadShape::Polygon, .outline = {{-480 * um, -480 * um}, {480 * um, -480 * um}, {480 * um, 2 * mm}, {-480 * um, 2 * mm}}, .hole = Hole{600 * um, 600 * um}};
    right(pad, __LINE__);
    pad.outline[1].x = pad.outline[2].x = 480 * um - 1;
    wrong(pad, Rule::Ring, 180 * um, 180 * um - 1, __LINE__);
}

TEST(BoardCheck, MaskPrintAndEdge) {
    Bench t;
    t.d.rules.set({}, {{Rule::MaskBridge, 100 * um}, {Rule::SilkWidth, 150 * um}, {Rule::SilkToPad, 160 * um}, {Rule::Edge, 300 * um}, {Rule::PadClearance, 10 * um}, {Rule::Clearance, 10 * um}});
    // Openings are 0.05 mm larger all round unless the pad says something else.
    const QUuid one = t.part(disc(1 * mm), {0, 0}, t.a), other = t.part(disc(1 * mm), {1200 * um, 0}, t.b);
    t.expectNothing(one, __LINE__);
    t.move(other, {1200 * um - 1, 0});
    t.expect(one, Rule::MaskBridge, 100 * um, 100 * um - 1, __LINE__);
    t.move(other, {9 * mm, 0});
    const QUuid same = t.part(disc(1 * mm), {-1100 * um, 0}, t.a); // the openings of one net run together
    t.expectNothing(one, __LINE__);
    t.move(same, {-1101 * um, 0});
    t.expect(one, Rule::MaskBridge, 100 * um, 1 * um, __LINE__);
    t.move(same, {-9 * mm, 0});
    const QUuid drawing = QUuid::createUuid();
    const auto draw = [&](Layer layer, Length width, Length y) {
        t.d.layout.drawings.put({drawing, {layer, PrintLine{{-1 * mm, y}, {1 * mm, y}, width}}});
    };
    draw(kSilk, 150 * um, 735 * um);
    t.expectNothing(drawing, __LINE__);
    draw(kSilk, 150 * um - 2, 735 * um);
    t.expect(drawing, Rule::SilkWidth, 150 * um, 150 * um - 2, __LINE__);
    draw(kSilk, 150 * um, 735 * um - 1);
    t.expect(drawing, Rule::SilkToPad, 160 * um, 160 * um - 1, __LINE__);
    draw({LayerKind::Silkscreen, true}, 150 * um, 0);
    t.expectNothing(drawing, __LINE__);
    draw(kMask, 200 * um, 750 * um);
    t.expectNothing(drawing, __LINE__);
    draw(kMask, 200 * um, 750 * um - 1);
    t.expect(drawing, Rule::MaskBridge, 100 * um, 100 * um - 1, __LINE__);
    draw(kTop, 200 * um, 610 * um);
    t.expectNothing(drawing, __LINE__);
    draw(kTop, 200 * um, 610 * um - 1);
    t.expect(drawing, Rule::Clearance, 10 * um, 10 * um - 1, __LINE__);
    t.d.layout.drawings.remove(drawing);

    t.check.setBoard(Area::rectangle({-20 * mm, -800 * um}, {20 * mm, 20 * mm}).subtract(Area::rectangle({2 * mm, 2 * mm}, {4 * mm, 4 * mm})));
    t.expectNothing(one, __LINE__);
    t.move(one, {0, -1});
    t.expect(one, Rule::Edge, 300 * um, 300 * um - 1, __LINE__);
    t.move(one, {3 * mm, 3 * mm}); // in a cut-out, and touching no edge of it
    t.expect(one, Rule::Edge, 300 * um, 0, __LINE__);
    t.d.rules.set({}, {{Rule::Edge, 0}});
    t.move(one, {0, -300 * um});
    t.expectNothing(one, __LINE__);
    t.move(one, {0, -300 * um - 1});
    EXPECT_EQ(t.at(one).size(), 1u);
    t.check.setBoard({});
    EXPECT_EQ(t.at(one).size(), 1u); // no board at all, so all is outside
}

TEST(BoardCheck, KeepOutsAndTheRoomOfParts) {
    Bench t;
    KeepOut area{.id = QUuid::createUuid(), .outline = {{0, 0}, {5 * mm, 0}, {5 * mm, 5 * mm}, {0, 5 * mm}}};
    t.d.layout.keepOuts.put(area);
    Track track{.id = QUuid::createUuid(), .net = t.a, .width = 200 * um, .from = {-100 * um, 0}, .to = {-100 * um, 3 * mm}};
    t.d.layout.tracks.put(track);
    t.expectNothing(track.id, __LINE__); // along its border
    track.to.x += 1;
    t.d.layout.tracks.put(track);
    auto all = t.at(track.id);
    ASSERT_EQ(all.size(), 1u);
    EXPECT_FALSE(all[0].rule);
    EXPECT_EQ(all[0].other, (Piece{Piece::Kind::KeepOut, area.id}));
    area.tracks = false;
    t.d.layout.keepOuts.put(area);
    t.expectNothing(track.id, __LINE__);
    const Via via{.id = QUuid::createUuid(), .net = t.b, .at = {2 * mm, 2 * mm}};
    t.d.layout.vias.put(via);
    EXPECT_EQ(t.at(via.id).size(), 1u);
    area.layers = {kBottom};
    t.d.layout.keepOuts.put(area);
    EXPECT_EQ(t.at(via.id).size(), 1u);
    area.vias = false;
    t.d.layout.keepOuts.put(area);
    t.expectNothing(via.id, __LINE__);
    t.d.layout.vias.remove(via.id);

    const auto body = [](double height) {
        return [height](Footprint& f) {
            f.body.height = height;
            f.courtyard = {{-1 * mm, -1 * mm}, {1 * mm, -1 * mm}, {1 * mm, 1 * mm}, {-1 * mm, 1 * mm}};
        };
    };
    const QUuid low = t.part(disc(1 * mm), {3 * mm, 3 * mm}, {}, body(2.0)), unknown = t.part(disc(1 * mm), {9 * mm, 3 * mm}, {}, body(0.0));
    t.expectNothing(low, __LINE__); // the area is for the other side
    t.d.layout.placements.edit(low, [](Placement& p) { p.place.bottom = true; });
    EXPECT_EQ(namesOf(t.at(low)), nameOf(Breach{{Piece::Kind::Room, low}, Piece{Piece::Kind::KeepOut, area.id}, {}, {}, {}, 0, {}}) + "\n");
    area.height = 2 * mm;
    t.d.layout.keepOuts.put(area);
    t.expectNothing(low, __LINE__);
    area.height = 2 * mm - 1;
    t.d.layout.keepOuts.put(area);
    EXPECT_EQ(t.at(low).size(), 1u);
    t.move(unknown, {5 * mm, 3 * mm}); // beside the first, on the other side of the board
    t.expectNothing(unknown, __LINE__);
    t.d.layout.placements.edit(unknown, [](Placement& p) { p.place.bottom = true; });
    all = t.at(unknown);
    EXPECT_EQ(all.size(), 1u) << namesOf(all); // reaches into the area, of unknown height; the parts only touch
    t.d.layout.keepOuts.remove(area.id);
    t.expectNothing(unknown, __LINE__);
    t.move(unknown, {5 * mm - 1, 3 * mm});
    all = t.at(unknown);
    ASSERT_EQ(all.size(), 1u);
    EXPECT_EQ(all[0].other, (Piece{Piece::Kind::Room, low}));
}

TEST(BoardCheck, ThePitchOfAPartIsItsMakers) {
    Bench t;
    t.d.rules.set({}, {{Rule::PadClearance, 150 * um}, {Rule::MaskBridge, 0}});
    const QUuid chip = t.part(disc(300 * um), {}, t.a, [&](Footprint& f) {
        f.pads << f.pads[0];
        f.pads[1].number = "2";
        f.pads[1].at = {450 * um, 0};
    });
    t.expectNothing(chip, __LINE__); // nearer than 0.2 mm, but not than pads may be
    t.d.rules.set({}, {{Rule::PadClearance, 150 * um + 1}});
    t.expect(chip, Rule::PadClearance, 150 * um + 1, 150 * um, __LINE__);
    t.d.rules.set({}, {{Rule::PadClearance, 150 * um}});
    t.d.circuit.classes.assigned[t.a] = "supply";
    t.d.rules.set({"supply"}, {{Rule::Clearance, 2 * mm}}); // a voltage asks for its distance there too
    t.expect(chip, Rule::Clearance, 2 * mm, 150 * um, __LINE__);
    t.check.follow(t.d);
    EXPECT_TRUE(t.check.of(*t.d.layout.placements.find(chip)).empty()); // the same wherever it is moved to
}

TEST(BoardCheck, FilledAreas) {
    Bench t;
    const CopperArea area{.id = QUuid::createUuid(), .net = t.a, .outline = {{0, 0}, {10 * mm, 0}, {10 * mm, 10 * mm}, {0, 10 * mm}}};
    CopperArea beside{.id = QUuid::createUuid(), .net = t.b, .outline = {{11 * mm, 0}, {20 * mm, 0}, {20 * mm, 10 * mm}}};
    t.d.layout.areas.put(area);
    t.d.layout.areas.put(beside);
    const Via inside{.id = QUuid::createUuid(), .net = t.b, .at = {5 * mm, 5 * mm}}, own{.id = QUuid::createUuid(), .net = t.a, .at = {2 * mm, 5 * mm}};
    t.d.layout.vias.put(inside);
    t.d.layout.vias.put(own);
    t.d.layout.tracks.put({.id = QUuid::createUuid(), .net = t.b, .layer = kBottom, .to = {9 * mm, 9 * mm}});
    const Area whole = Area::rectangle({0, 0}, {10 * mm, 10 * mm});
    t.check.setCopper(area.id, whole);
    auto all = t.at(area.id);
    ASSERT_EQ(all.size(), 2u) << namesOf(all); // the via and its hole
    EXPECT_EQ(all[0].found.nm, 0.0);
    EXPECT_EQ(all[0].other, (Piece{Piece::Kind::Via, inside.id}));
    t.expectNothing(inside.id, __LINE__); // the area gives way, not the via
    const auto holed = [&](Length gap) { return whole.subtract(Area::rectangle(inside.at - Point{300 * um + gap, 300 * um + gap}, inside.at + Point{300 * um + gap, 300 * um + gap})); };
    t.check.setCopper(area.id, holed(200 * um));
    t.expectNothing(area.id, __LINE__);
    t.check.setCopper(area.id, holed(200 * um - 1));
    t.expect(area.id, Rule::Clearance, 200 * um, 200 * um - 1, __LINE__);

    t.check.setCopper(area.id, holed(300 * um));
    t.check.setCopper(beside.id, Area::rectangle({10'200 * um, 0}, {12 * mm, 9 * mm}));
    t.expectNothing(area.id, __LINE__);
    t.check.setCopper(beside.id, Area::rectangle({10'200 * um - 1, 0}, {12 * mm, 9 * mm}));
    t.expect(area.id, Rule::Clearance, 200 * um, 200 * um - 1, __LINE__);
    t.expect(beside.id, Rule::Clearance, 200 * um, 200 * um - 1, __LINE__);
    t.check.setCopper(beside.id, Area::rectangle({6 * mm, 6 * mm}, {7 * mm, 7 * mm})); // one in the other
    t.expect(beside.id, Rule::Clearance, 200 * um, 0, __LINE__);
    beside.net = t.a;
    t.d.layout.areas.put(beside);
    t.expectNothing(beside.id, __LINE__);

    KeepOut out{.id = QUuid::createUuid(), .outline = {{7 * mm, 7 * mm}, {8 * mm, 7 * mm}, {8 * mm, 8 * mm}}};
    t.d.layout.keepOuts.put(out);
    all = t.at(area.id);
    ASSERT_EQ(all.size(), 1u) << namesOf(all);
    EXPECT_EQ(all[0].other, (Piece{Piece::Kind::KeepOut, out.id}));
    t.check.setCopper(area.id, holed(300 * um).subtract(Area::rectangle({7 * mm, 7 * mm}, {8 * mm, 8 * mm})));
    t.expectNothing(area.id, __LINE__); // up to its border
    t.check.setBoard(Area::rectangle({-300 * um, -300 * um}, {11 * mm, 10'300 * um}));
    t.expectNothing(area.id, __LINE__);
    t.check.setBoard(Area::rectangle({-300 * um, -300 * um + 1}, {11 * mm, 10'300 * um}));
    t.expect(area.id, Rule::Edge, 300 * um, 300 * um - 1, __LINE__);
}

// --- against a slow check of everything with everything -------------------------------------------------

struct Slow {
    struct Solid {
        Piece piece;
        char what; // copper, hole, opening, silk, room, keep-out
        planar::Shape shape;
        std::set<int> layers, sides; // of copper; 0 top, 1 bottom
        QUuid net;
        bool plated = true;
        Length opening = 0;
        const KeepOut* out = nullptr;
    };
    const Design& d;
    Parts parts{d};
    RuleLookup rules{d.rules, d.circuit};
    QList<Layer> copper = copperLayers(d.layout.stack);
    std::set<int> every;
    std::vector<Solid> solids;
    mutable std::map<std::tuple<Rule, int, QUuid, QUuid>, Length> looked;

    explicit Slow(const Design& design) : d(design) {
        for (int i = 0; i < copper.size(); ++i) every.insert(i);
        const auto all = [&](const auto& things) {
            for (const auto& thing : things) add(solids, thing);
        };
        all(d.layout.placements);
        all(d.layout.tracks);
        all(d.layout.vias);
        all(d.layout.drawings);
        for (const KeepOut& k : d.layout.keepOuts) {
            Solid s{{Piece::Kind::KeepOut, k.id}, 'k', Area(Ring(k.outline.begin(), k.outline.end())), {}, {}, {}, true, 0, &k};
            for (int i = 0; i < copper.size(); ++i) {
                if (k.layers.isEmpty() || k.layers.contains(copper[i])) s.layers.insert(i);
            }
            for (int side : {0, 1}) {
                if (k.layers.isEmpty() || k.layers.contains(Layer{LayerKind::Copper, side == 1})) s.sides.insert(side);
            }
            solids.push_back(s);
        }
    }
    using Ring = planar::Ring;
    std::set<int> on(Layer layer) const {
        const int i = copperIndex(d.layout.stack, layer);
        return i < 0 ? std::set<int>() : std::set{i};
    }
    void add(std::vector<Solid>& to, const Track& t) const {
        const auto way = along(t);
        for (std::size_t i = 1; i < way.size() && !on(t.layer).empty(); ++i) {
            to.push_back({{Piece::Kind::Track, t.id}, 'c', planar::Line{way[i - 1], way[i], t.width / 2}, on(t.layer), {}, t.net});
        }
    }
    void add(std::vector<Solid>& to, const Via& v) const {
        to.push_back({{Piece::Kind::Via, v.id}, 'c', planar::Circle{v.at, v.size / 2}, every, {}, v.net});
        to.push_back({{Piece::Kind::Via, v.id}, 'h', planar::Circle{v.at, v.hole / 2}, every, {}, v.net});
    }
    void add(std::vector<Solid>& to, const Drawing& drawn) const {
        const auto& line = std::get<PrintLine>(drawn.print.shape);
        const bool silk = drawn.print.layer.kind == LayerKind::Silkscreen;
        to.push_back({{Piece::Kind::Drawing, drawn.id}, silk ? 's' : 'c', planar::Line{line.from, line.to, line.width / 2},
                      silk ? std::set<int>() : on(drawn.print.layer), silk ? std::set{drawn.print.layer.bottom ? 1 : 0} : std::set<int>(), {}});
    }
    void add(std::vector<Solid>& to, const Placement& p) const {
        for (const PlacedPad& on : parts.pads(p)) {
            const Pad& pad = on.pad;
            const int side = pad.bottom ? 1 : 0;
            std::set<int> layers = pad.hole ? every : this->on({LayerKind::Copper, pad.bottom});
            const std::set<int> sides = pad.hole ? std::set{0, 1} : std::set{side};
            const Piece piece{Piece::Kind::Pad, p.id, on.index};
            if (!layers.empty() && !copperOf(pad).empty()) {
                const planar::Shape shape = pad.shape == PadShape::Circle ? planar::Shape(planar::Circle{pad.at, pad.size.x / 2}) : planar::Shape(copperOf(pad));
                to.push_back({piece, 'c', shape, layers, sides, on.net, true, pad.mask.value_or(50 * um)});
            }
            if (pad.hole) to.push_back({piece, 'h', planar::Circle{pad.at, pad.hole->width / 2}, every, {}, on.net, pad.hole->plated});
        }
        int index = 0;
        for (const Print& print : parts.prints(p)) {
            const auto& line = std::get<PrintLine>(print.shape);
            to.push_back({{Piece::Kind::Print, p.id, index++}, 's', planar::Line{line.from, line.to, line.width / 2}, {}, {print.layer.bottom ? 1 : 0}, {}});
        }
        const auto room = parts.courtyard(p);
        const Ring ring(room.begin(), room.end());
        to.push_back({{Piece::Kind::Room, p.id}, 'r', Area::clean(std::span(&ring, 1)), {}, {p.place.bottom ? 1 : 0}, {}});
    }

    static std::set<int> common(const std::set<int>& a, const std::set<int>& b) {
        std::set<int> both;
        std::ranges::set_intersection(a, b, std::inserter(both, both.end()));
        return both;
    }
    template <class T> std::string breaches(const T& thing) const {
        std::vector<Solid> mine;
        add(mine, thing);
        std::set<std::string> found;
        const auto say = [&](const Solid& a, const Solid& b, const char* rule) { found.insert(nameOf(a.piece) + " by " + nameOf(b.piece) + " " + rule); };
        for (const Solid& a : mine) {
            for (const Solid& b : solids) {
                if (a.piece.id == b.piece.id) continue;
                const auto layers = common(a.layers, b.layers), sides = common(a.sides, b.sides);
                const bool apart = a.net.isNull() || a.net != b.net;
                const planar::Bounds here = planar::bounds(a.shape), there = planar::bounds(b.shape);
                constexpr Length far = 1500 * um; // more than any rule here asks for
                if (here.low.x - there.high.x > far || there.low.x - here.high.x > far || here.low.y - there.high.y > far || there.low.y - here.high.y > far) continue;
                const double gap = planar::distance(a.shape, b.shape).nm;
                if (gap > static_cast<double>(far)) continue;
                const auto most = [&](Rule rule) {
                    Length value = 0;
                    for (int l : layers) {
                        const auto [known, fresh] = looked.try_emplace({rule, l, a.net, b.net}, 0);
                        if (const auto limit = fresh ? rules.find(rule, copper[l], a.net, b.net) : std::nullopt) known->second = limit->value;
                        value = std::max(value, known->second);
                    }
                    return value;
                };
                const std::string pair = {a.what, b.what};
                const auto one = [&](char x, char y) { return pair == std::string{x, y} || pair == std::string{y, x}; };
                const auto kinds = [&](Piece::Kind x, Piece::Kind y) { return (a.piece.kind == x && b.piece.kind == y) || (a.piece.kind == y && b.piece.kind == x); };
                if (pair == "cc") {
                    if (!layers.empty() && apart) {
                        Length limit = most(Rule::Clearance);
                        const Rule own = kinds(Piece::Kind::Pad, Piece::Kind::Pad) ? Rule::PadClearance : kinds(Piece::Kind::Pad, Piece::Kind::Track) ? Rule::PadTrack : Rule::Clearance;
                        const bool special = most(own) > limit;
                        limit = std::max({limit, most(own), Length(1)}); // they never touch
                        if (gap < static_cast<double>(limit)) say(a, b, keyOf(special ? own : Rule::Clearance));
                    }
                    if (!sides.empty()) {
                        const double left = gap - static_cast<double>(a.opening + b.opening);
                        const auto bridge = d.rules.find(Rule::MaskBridge)->value;
                        if (bridge > 0 && left < static_cast<double>(bridge) && (apart || left > 0)) say(a, b, "mask_bridge");
                    }
                } else if (one('c', 'h')) {
                    const Solid& hole = a.what == 'h' ? a : b;
                    if ((apart || !hole.plated) && gap < static_cast<double>(most(Rule::HoleClearance))) say(a, b, "hole_clearance");
                } else if (pair == "hh") {
                    const Rule rule = kinds(Piece::Kind::Via, Piece::Kind::Via) ? Rule::ViaSpacing : Rule::HoleSpacing;
                    if (gap < static_cast<double>(most(rule))) say(a, b, keyOf(rule));
                } else if (one('c', 's')) {
                    if (!sides.empty() && gap < static_cast<double>(d.rules.find(Rule::SilkToPad)->value)) say(a, b, "silk_to_pad");
                } else if (pair == "rr") {
                    if (!sides.empty() && !std::get<Area>(a.shape).intersect(std::get<Area>(b.shape)).empty()) say(a, b, "enters");
                } else if (pair == "rk") {
                    if (!sides.empty() && b.out->parts && !std::get<Area>(a.shape).intersect(std::get<Area>(b.shape)).empty()) say(a, b, "enters");
                } else if (pair == "ck" && !layers.empty() && a.piece.kind != Piece::Kind::Pad) {
                    planar::Shape thin = a.shape; // by the nanometre that touching is
                    std::visit([](auto& s) {
                        if constexpr (requires { s.halfWidth; }) --s.halfWidth;
                        else if constexpr (requires { s.radius; }) --s.radius;
                    }, thin);
                    if ((a.piece.kind == Piece::Kind::Via ? b.out->vias : b.out->tracks) && planar::distance(thin, b.shape).nm < 1.0) say(a, b, "enters");
                }
            }
        }
        return std::accumulate(found.begin(), found.end(), std::string(), [](std::string x, const std::string& y) { return x + y + "\n"; });
    }
};

struct Random {
    std::mt19937 rng;
    QRandomGenerator ids;
    explicit Random(unsigned seed) : rng(seed), ids(seed) {}
    int below(int n) { return static_cast<int>(rng() % static_cast<unsigned>(n)); }
    Point place(int size = 240) { return {below(size + 1) * 50 * um, below(size + 1) * 50 * um}; } // 12 mm square
};

struct Crowd { // much on little room, so that much is in the way
    Random& random;
    Design d;

    QUuid net() { return random.below(8) == 0 ? QUuid() : d.circuit.nets[random.below(static_cast<int>(d.circuit.nets.size()))].id; }
    Layer layer() { return copperLayers(d.layout.stack)[random.below(static_cast<int>(d.layout.stack.copper.size()))]; }
    Track track() {
        const Point from = random.place();
        Track t{.id = idOf(random.ids), .net = net(), .layer = layer(), .width = 50 * um * (2 + random.below(8)), .from = from,
                .to = from + Point{(random.below(81) - 40) * 50 * um, (random.below(81) - 40) * 50 * um}};
        if (random.below(10) == 0) {
            t.over = from + Point{random.below(20) * 50 * um, random.below(20) * 50 * um};
            if (!isOnBoard(t)) t.over.reset();
        }
        return t;
    }
    Via via() { return {.id = idOf(random.ids), .net = net(), .at = random.place(), .size = 50 * um * (8 + random.below(8)), .hole = 100 * um * (2 + random.below(2))}; }
    Place place() { return {random.place(), 15.0 * random.below(24), random.below(3) == 0}; }
    Drawing drawing() {
        const Point from = random.place();
        return {idOf(random.ids), {random.below(2) ? Layer{LayerKind::Silkscreen, random.below(2) == 1} : layer(), PrintLine{from, from + Point{random.below(40) * 50 * um, 0}, 200 * um}}};
    }

    explicit Crowd(Random& r) : random(r) {
        Footprint f = bench::twoPads(), holes;
        f.pads[1].shape = PadShape::Rounded;
        f.pads[1].corner = 200 * um;
        f.pads[0].mask = 100 * um;
        f.courtyard = {{-1400 * um, -700 * um}, {1400 * um, -700 * um}, {1400 * um, 700 * um}, {-1400 * um, 700 * um}};
        f.prints = {{kSilk, PrintLine{{-300 * um, 600 * um}, {300 * um, 600 * um}, 150 * um}}};
        holes.name = "HOLES";
        holes.pads = {{.number = "1", .shape = PadShape::Circle, .at = {-1 * mm, 0}, .size = {1 * mm, 1 * mm}, .hole = Hole{500 * um, 500 * um}},
                      {.number = "2", .shape = PadShape::Rectangle, .at = {1 * mm, 0}, .size = {1 * mm, 1 * mm}, .hole = Hole{500 * um, 500 * um}},
                      {.number = "", .shape = PadShape::Circle, .at = {0, 1 * mm}, .size = {600 * um, 600 * um}, .hole = Hole{600 * um, 600 * um, false}}};
        holes.courtyard = {{-1600 * um, -600 * um}, {1600 * um, -600 * um}, {0, 1500 * um}};
        d.keep(f);
        d.keep(holes);
        d.layout.stack = stackOf(1 + random.below(4));
        const QStringList classes{"signal", "supply", "fast"};
        const auto of = [&](int n) { return n < 3 ? classes[n] : QString(); };
        for (int i = 3 + random.below(4); i-- > 0;) {
            d.circuit.nets.append({.id = idOf(random.ids), .name = QStringLiteral("NET%1").arg(i), .given = true});
            d.circuit.classes.assigned[d.circuit.nets.back().id] = classes[random.below(3)];
        }
        for (Rule rule : {Rule::Clearance, Rule::PadClearance, Rule::PadTrack, Rule::HoleClearance, Rule::HoleSpacing, Rule::ViaSpacing}) {
            d.rules.set({}, {{rule, 50 * um * (1 + random.below(8))}});
            if (random.below(2)) d.rules.set({of(random.below(3)), of(random.below(5)), random.below(2) ? std::optional(layer()) : std::nullopt}, {{rule, 50 * um * random.below(20)}});
        }
        d.rules.set({}, {{Rule::MaskBridge, 50 * um * random.below(4)}, {Rule::SilkToPad, 50 * um * random.below(5)}});
        for (int i = 2 + random.below(4); i-- > 0;) {
            const Component c{.id = idOf(random.ids), .reference = QStringLiteral("X%1").arg(i), .footprint = random.below(2) ? "0603" : "HOLES"};
            d.circuit.components.append(c);
            for (const char* pin : {"1", "2"}) d.circuit.nets[random.below(static_cast<int>(d.circuit.nets.size()))].pins.append({{}, c.id, pin});
            d.layout.placements.put({.id = idOf(random.ids), .component = c.id, .place = place()});
        }
        for (int i = 5 + random.below(10); i-- > 0;) d.layout.tracks.put(track());
        for (int i = random.below(6); i-- > 0;) d.layout.vias.put(via());
        for (int i = random.below(4); i-- > 0;) d.layout.drawings.put(drawing());
        for (int i = random.below(3); i-- > 0;) {
            const Point at = random.place();
            KeepOut k{.id = idOf(random.ids), .outline = {at, at + Point{2 * mm, 0}, at + Point{1 * mm, 2 * mm}}, .tracks = random.below(2) == 1, .vias = random.below(2) == 1, .parts = random.below(2) == 1};
            if (random.below(2)) k.layers = {layer()};
            d.layout.keepOuts.put(k);
        }
    }
};

std::string withoutSizes(std::vector<Breach> all) {
    std::erase_if(all, [](const Breach& b) { return !b.other; });
    return namesOf(all);
}

TEST(BoardCheck, AsASlowCheckOfEverythingWithEverything) {
    struct Sum {
        int questions = 0, wrong = 0;
        std::string different;
    };
    const auto ask = [](int board) {
        Random random(149 + static_cast<unsigned>(board));
        Crowd crowd(random);
        const Slow slow(crowd.d);
        Check check;
        check.follow(crowd.d);
        Sum sum;
        const auto one = [&](const auto& thing) {
            const std::string expected = slow.breaches(thing), found = withoutSizes(check.of(thing));
            if (found != expected && sum.different.empty()) {
                sum.different = "board " + std::to_string(board) + " question " + std::to_string(sum.questions) + "\nslow:\n" + expected + "found:\n" + found;
            }
            ++sum.questions;
            sum.wrong += !expected.empty();
        };
        for (int i = 0; i < 70; ++i) one(crowd.track());
        for (int i = 0; i < 24; ++i) one(crowd.via());
        for (int i = 0; i < 2; ++i) one(crowd.drawing());
        for (const Placement* p : crowd.d.layout.placements.sorted()) {
            for (int i = 0; i < 2; ++i) {
                Placement moved = *p;
                moved.place = crowd.place();
                one(moved);
            }
        }
        return sum;
    };
    std::vector<std::future<Sum>> parts;
    for (int thread = 0; thread < 4; ++thread) {
        parts.push_back(std::async(std::launch::async, [&, thread] {
            Sum all;
            for (int board = thread; board < 1000 && all.different.empty(); board += 4) {
                Sum sum = ask(board);
                all.questions += sum.questions, all.wrong += sum.wrong;
                all.different = std::move(sum.different);
            }
            return all;
        }));
    }
    int questions = 0, wrong = 0;
    for (auto& part : parts) {
        const Sum sum = part.get();
        EXPECT_EQ(sum.different, "");
        questions += sum.questions, wrong += sum.wrong;
    }
    EXPECT_GE(questions, 100'000);
    EXPECT_GT(wrong, questions / 5);
    EXPECT_LT(wrong, questions * 9 / 10);
}

TEST(BoardCheck, ATrackStopsWhereItHasTo) {
    Random random(150);
    int stopped = 0, free = 0, blocked = 0;
    for (int board = 0; board < 400; ++board) {
        Crowd crowd(random);
        Check check;
        check.follow(crowd.d);
        if (board % 2) check.setBoard(Area::rectangle({-1 * mm, -1 * mm}, {13 * mm, 12 * mm}));
        for (int i = 0; i < 25; ++i) {
            Track t = crowd.track();
            t.over.reset();
            const Check::Stop stop = check.reach(t);
            const auto isFree = [&](Point to) {
                Track shorter = t;
                shorter.to = to;
                return withoutSizes(check.of(shorter)).empty();
            };
            ASSERT_EQ(stop.by.has_value(), !isFree(t.to)) << board << " " << i;
            if (!stop.by) {
                EXPECT_EQ(stop.at, t.to);
                ++free;
            } else if (stop.at == t.from && !isFree(t.from)) {
                ++blocked;
            } else {
                ++stopped;
                EXPECT_TRUE(isFree(stop.at)) << board << " " << i;
                const Point way = t.to - t.from;
                const double length = std::hypot(double(way.x), double(way.y));
                const auto further = [&](double by) { return stop.at + Point{std::llround(double(way.x) / length * by), std::llround(double(way.y) / length * by)}; };
                // Where it only just grazes something, a nanometre to the side is worth many along the way.
                EXPECT_TRUE(!isFree(further(3.0)) || std::abs(stop.by->found.nm - static_cast<double>(stop.by->limit)) < 1.5)
                    << board << " " << i << " " << nameOf(*stop.by) << " " << stop.by->limit << " " << stop.by->found.nm;
                const Point done = stop.at - t.from; // on the line, to a nanometre
                EXPECT_LE(std::abs(double(done.x) * double(way.y) - double(done.y) * double(way.x)) / length, 1.0);
            }
        }
    }
    EXPECT_GT(stopped, 1500);
    EXPECT_GT(free, 1000);
    EXPECT_GT(blocked, 500);

    Bench t; // worked out by hand
    t.d.layout.tracks.put({.id = QUuid::createUuid(), .net = t.b, .width = 200 * um, .from = {5 * mm, -1 * mm}, .to = {5 * mm, 1 * mm}});
    t.check.follow(t.d);
    const Track track{.id = QUuid::createUuid(), .net = t.a, .width = 300 * um, .to = {9 * mm, 0}};
    const auto stop = t.check.reach(track);
    EXPECT_EQ(stop.at, (Point{5 * mm - 100 * um - 200 * um - 150 * um, 0}));
    ASSERT_TRUE(stop.by);
    EXPECT_EQ(stop.by->rule, Rule::Clearance);
    EXPECT_EQ(stop.by->found.nm, 200.0 * um);
    EXPECT_EQ(t.check.reach(track, {t.d.layout.tracks.begin()->id}).at, track.to);
}

TEST(BoardCheck, EditsAsWorkedOutFromNothing) {
    Random random(151);
    Crowd crowd(random);
    Design& d = crowd.d;
    Check check;
    check.follow(d);
    const auto all = [](const Check& c, const Design& of) {
        std::string text;
        const auto ask = [&](const auto& things) {
            for (const auto* thing : things.sorted()) {
                for (const Breach& b : c.at(thing->id)) text += nameOf(b) + " " + std::to_string(b.limit) + " " + std::to_string(b.found.nm) + "\n";
            }
        };
        ask(of.layout.placements);
        ask(of.layout.tracks);
        ask(of.layout.vias);
        ask(of.layout.drawings);
        ask(of.layout.areas);
        return text;
    };
    const auto someOf = [&](const auto& things) { return things.isEmpty() ? QUuid() : things.sorted()[static_cast<std::size_t>(random.below(static_cast<int>(things.size())))]->id; };
    for (int edit = 0; edit < 10'000; ++edit) {
        switch (random.below(9)) {
        case 0: d.layout.tracks.put(crowd.track()); break;
        case 1: d.layout.vias.put(crowd.via()); break;
        case 2: d.layout.tracks.remove(someOf(d.layout.tracks)); break;
        case 3: d.layout.vias.remove(someOf(d.layout.vias)); break;
        case 4: d.layout.placements.edit(someOf(d.layout.placements), [&](Placement& p) { p.place = crowd.place(); }); break;
        case 5: d.layout.tracks.edit(someOf(d.layout.tracks), [&](Track& t) { t.net = crowd.net(); }); break;
        case 6: d.layout.drawings.edit(someOf(d.layout.drawings), [&](Drawing& now) { now = crowd.drawing(); }); break;
        case 7: d.circuit.classes.assigned[d.circuit.nets[0].id] = random.below(2) ? "fast" : "supply"; break;
        case 8:
            if (random.below(20) == 0) {
                d.layout.stack = stackOf(1 + random.below(4));
            } else if (random.below(4) == 0) {
                d.rules.set({"fast"}, {{Rule::Clearance, 50 * um * (1 + random.below(20))}});
            } else {
                d.layout.keepOuts.edit(someOf(d.layout.keepOuts), [&](KeepOut& k) { k.tracks = !k.tracks; });
            }
            break;
        }
        check.follow(d);
        if (edit % 100 == 99) {
            Check fresh;
            fresh.follow(d);
            ASSERT_EQ(all(check, d), all(fresh, d)) << edit;
        }
    }
}

TEST(BoardCheck, TheBoardOfTheBenchmark) {
    const bench::CheckBoard board;
    EXPECT_GE(board.design.layout.placements.size(), 500);
    EXPECT_GE(board.design.layout.tracks.size(), 20'000);
    BoardDocument document("Test", board.design);
    const auto result = board.draw(document.check());
    EXPECT_TRUE(board.right(result)) << result.stops << " " << result.wrong;
    // What the document asks follows its changes.
    board::Track track = *board.design.layout.tracks.begin();
    track.id = QUuid::createUuid();
    track.net = {}; // on another one, so it is in the way
    EXPECT_TRUE(document.check().at(track.id).empty());
    document.transact("Track", [&](Design& d) { d.layout.tracks.put(track); return true; });
    const std::string there = namesOf(document.check().at(track.id));
    EXPECT_FALSE(there.empty());
    EXPECT_EQ(there, namesOf(document.check().of(track)));
    document.undo();
    EXPECT_TRUE(document.check().at(track.id).empty());
}

} // namespace
} // namespace bl::board
