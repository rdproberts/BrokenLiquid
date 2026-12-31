// The layout follows the circuit: what is different, and what an update makes of it. Worked out by hand on a row of three parts,
// and on boards somebody has drawn, against a layout made from nothing.

#include "bench/ExampleBoard.h"
#include "bench/UpdateFixture.h"
#include "board/BoardDocument.h"
#include "board/Continuity.h"
#include "board/DesignFile.h"
#include "board/LayoutUpdate.h"
#include "board/PlaceBeside.h"

#include <QSet>
#include <QTemporaryDir>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <map>
#include <set>

namespace bl::board {
namespace {

using bench::idOf;
using bench::on;
using planar::kPerMm;
using Kind = LayoutDifference::Kind;
using Ready = LayoutDifference::Ready;

constexpr Layer kTop{LayerKind::Copper}, kBottom{LayerKind::Copper, true};

Point mm(double x, double y) { return {planar::fromMm(x), planar::fromMm(y)}; }

// R1, R2 and R3 in a row, 10 mm apart, joined pin 2 to pin 1. IN leads to R1.1 and OUT from R3.2. Pads are 0.8 mm from the middle.
//
//   IN --- R1 -- MID -- R2 -- N? -- R3 --- OUT
struct Row {
    QUuid parts[3], tracks[5]; // IN, MID in two pieces, the net without a name, OUT
    Design d;

    Row() {
        QRandomGenerator random(4);
        d.keep(bench::symbolOf(QStringLiteral("two"), 1));
        d.keep(bench::twoPads());
        Page page{.id = idOf(random), .name = QStringLiteral("One")};
        for (int i = 0; i < 3; ++i) {
            parts[i] = idOf(random);
            d.circuit.components.append({.id = parts[i], .reference = QStringLiteral("R%1").arg(i + 1), .value = QStringLiteral("10k"),
                                         .symbol = QStringLiteral("two"), .footprint = QStringLiteral("0603")});
            page.symbols.append({idOf(random), parts[i], 1, {on(10 + 10 * i, 10)}});
        }
        for (const auto& [a, b] : {std::pair(5, 9), std::pair(11, 19), std::pair(21, 29), std::pair(31, 35)}) {
            page.lines.append({idOf(random), on(a, 10), on(b, 10)});
        }
        page.labels.append({idOf(random), on(5, 10), QStringLiteral("IN")});
        page.labels.append({idOf(random), on(15, 10), QStringLiteral("MID")});
        page.labels.append({idOf(random), on(35, 10), QStringLiteral("OUT")});
        d.circuit.pages.append(page);
        for (int i = 0; i < 3; ++i) {
            d.layout.placements.put({.id = idOf(random), .component = parts[i], .place = {mm(10 * i, 0)}});
        }
        settle(d);
        const auto track = [&](int which, Point a, Point b, const QUuid& net) {
            tracks[which] = idOf(random);
            d.layout.tracks.put({.id = tracks[which], .net = net, .from = a, .to = b});
        };
        track(0, mm(-5, 0), mm(-0.8, 0), net("R1", "1"));
        track(1, mm(0.8, 0), mm(5, 0), net("R1", "2"));
        track(2, mm(5, 0), mm(9.2, 0), net("R1", "2"));
        track(3, mm(10.8, 0), mm(19.2, 0), net("R2", "2"));
        track(4, mm(20.8, 0), mm(25, 0), net("R3", "2"));
    }
    QUuid net(const char* reference, const char* pin) const { // in the circuit
        const auto c = std::ranges::find(d.circuit.components, QString::fromLatin1(reference), &Component::reference);
        return Parts(d).net({{}, c->id, QString::fromLatin1(pin)});
    }
    const Placement& placed(int part) const { return *std::ranges::find(d.layout.placements, parts[part], &Placement::component); }
    QUuid onPad(int part, int index) const { return Parts(d).pads(placed(part))[static_cast<std::size_t>(index)].net; }
    QUuid trackNet(int which) const { return d.layout.tracks.find(tracks[which])->net; }
    Page& page() { return d.circuit.pages[0]; }
    void removePart(int part) {
        d.circuit.components.removeIf([&](const Component& c) { return c.id == parts[part]; });
        page().symbols.removeIf([&](const auto& s) { return s.part == parts[part]; });
        settle(d);
    }
    void cut(int line) { // of the four, from the left
        page().lines.removeAt(line);
        settle(d);
    }
    LayoutUpdate::Result update(const LayoutUpdate::Wish& wish = {}) {
        LayoutUpdate::Result result = LayoutUpdate(d).apply(wish);
        d = result.design;
        return result;
    }
};

std::vector<Kind> kindsOf(const LayoutComparison& comparison) {
    std::vector<Kind> kinds;
    for (const LayoutDifference& one : comparison.list) {
        kinds.push_back(one.kind);
    }
    return kinds;
}
QStringList textsOf(const LayoutComparison& comparison) {
    QStringList texts;
    for (const LayoutDifference& one : comparison.list) {
        texts << one.text;
    }
    return texts;
}
QStringList printed(const Design& d, const Placement& p) {
    QStringList texts;
    for (const Print& print : Parts(d).prints(p)) {
        if (const auto* text = std::get_if<PrintText>(&print.shape)) texts << text->text;
    }
    return texts;
}

// --- each kind of change alone --------------------------------------------------------------------------

TEST(BoardUpdate, InStepWhenItIsMade) {
    Row row;
    EXPECT_TRUE(compareWithCircuit(row.d).agrees());
    EXPECT_TRUE(row.update().done.isEmpty());
    const nlohmann::json j = nlohmann::json::parse(plainTextOf(row.d).toStdString())["layout"];
    EXPECT_FALSE(j.contains("nets") || j.contains("unclear") || j.contains("footprints"));
    for (const auto& placement : j["placements"]) {
        EXPECT_FALSE(placement.contains("taken")); // a board in step is the file it always was
    }
}

TEST(BoardUpdate, NumberingAgainChangesNoPlace) {
    Row row;
    row.d.footprints = {};
    Footprint named = bench::twoPads();
    named.prints.append({Layer{LayerKind::Silkscreen}, PrintText{{0, 1'000'000}, QStringLiteral("{reference}/{value}"), 800'000, 120'000}});
    row.d.keep(named);
    takeAll(row.d);
    const Design before = row.d;
    row.d.circuit.components[0].reference = QStringLiteral("R3");
    row.d.circuit.components[2].reference = QStringLiteral("R1");
    settle(row.d);
    const LayoutComparison comparison = compareWithCircuit(row.d);
    EXPECT_EQ(textsOf(comparison), (QStringList{"R3 is called R1 now", "R1 is called R3 now"}));
    EXPECT_EQ(printed(row.d, row.placed(0)), QStringList{"R1/10k"}); // until somebody agrees
    EXPECT_EQ(row.d.layout, before.layout);
    row.update();
    EXPECT_EQ(printed(row.d, row.placed(0)), QStringList{"R3/10k"});
    EXPECT_EQ(printed(row.d, row.placed(2)), QStringList{"R1/10k"});
    for (int i = 0; i < 3; ++i) {
        EXPECT_EQ(row.placed(i).place, (Place{mm(10 * i, 0)})) << i;
        EXPECT_EQ(row.placed(i).id, std::ranges::find(before.layout.placements, row.parts[i], &Placement::component)->id);
    }
    EXPECT_EQ(row.d.layout.tracks, before.layout.tracks);
    EXPECT_TRUE(compareWithCircuit(row.d).agrees());
}

TEST(BoardUpdate, AnotherValue) {
    Row row;
    row.d.circuit.components[1].value = QStringLiteral("4k7");
    settle(row.d);
    const LayoutComparison comparison = compareWithCircuit(row.d);
    ASSERT_EQ(kindsOf(comparison), std::vector{Kind::Value});
    EXPECT_EQ(comparison.list[0].text, "R2: 4k7 instead of 10k");
    EXPECT_EQ(comparison.list[0].before, "10k");
    EXPECT_EQ(comparison.list[0].now, "4k7");
    EXPECT_EQ(comparison.list[0].placement, row.placed(1).id);
    EXPECT_EQ(row.placed(1).taken->value, "10k");
    EXPECT_EQ(row.update().done.size(), 1);
    EXPECT_EQ(row.placed(1).taken->value, "4k7");
}

TEST(BoardUpdate, ANewPartIsPutBesideTheBoard) {
    Row row;
    const Layout before = row.d.layout;
    const QUuid fresh = QUuid::createUuid();
    row.d.circuit.components.append({.id = fresh, .reference = "R4", .value = "1M", .symbol = "two", .footprint = "0603"});
    row.d.circuit.components.append({.id = QUuid::createUuid(), .reference = "X1", .symbol = "two"});
    row.page().symbols.append({QUuid::createUuid(), fresh, 1, {on(36, 10)}}); // its pin 1 is on OUT
    settle(row.d);
    const LayoutComparison comparison = compareWithCircuit(row.d);
    ASSERT_EQ(textsOf(comparison), (QStringList{"R4 is not on the board yet: 1M, 0603", "X1 is not on the board yet"}));
    EXPECT_EQ(comparison.list[1].ready, Ready::No); // it has no footprint
    EXPECT_FALSE(comparison.list[1].note.isEmpty());
    const auto result = row.update();
    ASSERT_EQ(result.placed.size(), 1u);
    const Placement& placed = *row.d.layout.placements.find(result.placed[0]);
    EXPECT_EQ(placed.component, fresh);
    EXPECT_FALSE(placed.place.bottom);
    EXPECT_EQ(placed.place.angle, 0.0);
    EXPECT_EQ(Parts(row.d).pads(placed)[0].net, row.net("R3", "2"));
    EXPECT_GT(Parts(row.d).room(placed).low.x, mm(25, 0).x); // right of all that is there, as this board has no edge
    EXPECT_EQ(row.d.layout.tracks, before.tracks);
    EXPECT_EQ(kindsOf(compareWithCircuit(row.d)), std::vector{Kind::NewPart}); // X1 still waits
}

TEST(BoardUpdate, APartThatIsGoneLeavesWithItsTracksKeptOrTaken) {
    for (const bool take : {false, true}) {
        Row row;
        row.removePart(1);
        const LayoutComparison comparison = compareWithCircuit(row.d);
        ASSERT_EQ(textsOf(comparison), QStringList{"R2 is gone"}) << take; // R1.2 and R3.1 are on their nets still
        EXPECT_EQ(row.d.layout.placements.size(), 3);                      // until somebody agrees
        const auto result = row.update({.takeTracks = take});
        EXPECT_EQ(row.d.layout.placements.size(), 2);
        EXPECT_EQ(result.taken, take ? 3 : 0);
        for (int i = 0; i < 5; ++i) {
            EXPECT_EQ(row.d.layout.tracks.contains(row.tracks[i]), !take || i == 0 || i == 4) << i;
        }
        EXPECT_TRUE(compareWithCircuit(row.d).agrees());
    }
}

// From the part that is gone back to the next branch: what begins half-way along a track needs it still.
TEST(BoardUpdate, TracksAreTakenBackToTheNextBranch) {
    Row row;
    const QUuid mid = row.trackNet(1), last = row.trackNet(3);
    const QUuid branch = QUuid::createUuid(), via = QUuid::createUuid(), below = QUuid::createUuid(), half = QUuid::createUuid(), locked = QUuid::createUuid();
    row.d.layout.tracks.put({.id = branch, .net = mid, .from = mm(5, 0), .to = mm(5, 4)});           // from the corner of the two pieces of MID
    row.d.layout.vias.put({.id = via, .net = mid, .at = mm(5, 4)});                                  // where it goes to the other side
    row.d.layout.tracks.put({.id = below, .net = mid, .layer = kBottom, .from = mm(5, 4), .to = mm(0, 4)});
    row.d.layout.tracks.put({.id = half, .net = last, .from = mm(15, 0), .to = mm(15, 4)});          // half-way along the next one
    row.d.layout.tracks.put({.id = locked, .net = mid, .from = mm(9.2, 0), .to = mm(9.2, 3), .locked = true});
    row.removePart(1);
    row.update({.takeTracks = true});
    const auto has = [&](const QUuid& id) { return row.d.layout.tracks.contains(id); };
    EXPECT_TRUE(has(locked));
    EXPECT_TRUE(has(row.tracks[2])); // the locked one hangs on it
    EXPECT_TRUE(has(row.tracks[3]) && has(half));
    EXPECT_TRUE(has(branch) && has(below) && row.d.layout.vias.contains(via) && has(row.tracks[1]));

    Row other; // the same without the two that hold it
    other.d.layout.tracks.put({.id = branch, .net = other.trackNet(1), .from = mm(5, 0), .to = mm(5, 4)});
    other.d.layout.vias.put({.id = via, .net = other.trackNet(1), .at = mm(5, 4)});
    other.removePart(1);
    other.update({.takeTracks = true});
    EXPECT_FALSE(other.d.layout.tracks.contains(other.tracks[2]) || other.d.layout.tracks.contains(other.tracks[3]));
    EXPECT_TRUE(other.d.layout.tracks.contains(other.tracks[1]) && other.d.layout.tracks.contains(branch) && other.d.layout.vias.contains(via));
}

TEST(BoardUpdate, LockedPartsStay) {
    Row row;
    row.d.layout.placements.edit(row.placed(1).id, [](Placement& p) { p.locked = true; });
    row.d.circuit.components[0].value = QStringLiteral("1k");
    row.removePart(1);
    const LayoutComparison comparison = compareWithCircuit(row.d);
    ASSERT_EQ(kindsOf(comparison), (std::vector{Kind::GonePart, Kind::Value}));
    EXPECT_TRUE(comparison.list[0].locked);
    row.update();
    ASSERT_EQ(row.d.layout.placements.size(), 3);
    EXPECT_EQ(row.placed(1).place, (Place{mm(10, 0)}));
    EXPECT_EQ(Parts(row.d).pads(row.placed(1)).size(), 2u); // it is all there, though the circuit knows it no more
    ASSERT_EQ(kindsOf(compareWithCircuit(row.d)), std::vector{Kind::GonePart});
    row.update({.only = QSet<QString>{comparison.list[0].key}});
    EXPECT_EQ(row.d.layout.placements.size(), 2);
    EXPECT_TRUE(compareWithCircuit(row.d).agrees());
}

// The other footprint has its pads elsewhere, and in another order. The part is mirrored and turned: worked out by hand, a pad at
// (x, y) of a part at (10, 0) on the bottom, turned by 90 degrees, is at (10 - y, -x).
TEST(BoardUpdate, AnotherFootprintKeepsPlaceAndTracks) {
    Row row;
    row.d.layout.placements.edit(row.placed(1).id, [](Placement& p) { p.place = {mm(10, 0), 90.0, true}; });
    // Its pads are at (10, 0.8) and (10, -0.8) then. Two tracks on the bottom end there.
    const QUuid one = QUuid::createUuid(), other = QUuid::createUuid();
    row.d.layout.tracks.put({.id = one, .net = row.onPad(1, 0), .layer = kBottom, .from = mm(6, 0.8), .to = mm(10, 0.8)});
    row.d.layout.tracks.put({.id = other, .net = row.onPad(1, 1), .layer = kBottom, .width = 300'000, .from = mm(10, -0.8), .to = mm(14, -0.8), .locked = true});
    Footprint f;
    f.name = QStringLiteral("odd");
    f.pads = {{.number = "9", .at = mm(0, 5), .size = mm(1, 1)}, {.number = "2", .at = mm(3, 1), .size = mm(1, 1)}, {.number = "1", .at = mm(-2, -1), .size = mm(1, 1)}};
    row.d.keep(f);
    row.d.circuit.components[1].footprint = f.name;
    settle(row.d);
    const LayoutComparison comparison = compareWithCircuit(row.d);
    ASSERT_EQ(textsOf(comparison), QStringList{"R2 has another footprint: odd instead of 0603"});
    const Design before = row.d;
    const auto result = row.update();
    EXPECT_TRUE(result.notReached.empty() && result.unclear.empty());
    EXPECT_EQ(row.placed(1).place, (Place{mm(10, 0), 90.0, true}));
    const auto pads = Parts(row.d).pads(row.placed(1));
    ASSERT_EQ(pads.size(), 3u);
    EXPECT_TRUE(pads[0].net.isNull());                 // the circuit has no pin 9
    EXPECT_EQ(pads[1].pad.at, mm(9, -3));              // 2
    EXPECT_EQ(pads[2].pad.at, mm(11, 2));              // 1
    EXPECT_EQ(pads[1].net, row.net("R2", "2"));
    EXPECT_EQ(pads[2].net, row.net("R2", "1"));
    // What was drawn is as it was; a piece goes on from each end to the pad with that number.
    for (const Track& t : before.layout.tracks) {
        ASSERT_TRUE(row.d.layout.tracks.contains(t.id));
        EXPECT_EQ(*row.d.layout.tracks.find(t.id), t);
    }
    std::map<Length, Track> added;
    for (const Track& t : row.d.layout.tracks) {
        if (!before.layout.tracks.contains(t.id)) added.emplace(t.to.x, t);
    }
    ASSERT_EQ(added.size(), 2u);
    const Track &left = added.begin()->second, &right = added.rbegin()->second;
    EXPECT_EQ(std::tuple(left.from, left.to, left.net, left.layer, left.width), std::tuple(mm(10, -0.8), mm(9, -3), row.net("R2", "2"), kBottom, Length(300'000)));
    EXPECT_EQ(std::tuple(right.from, right.to, right.net, right.layer, right.width), std::tuple(mm(10, 0.8), mm(11, 2), row.net("R2", "1"), kBottom, Length(200'000)));
    EXPECT_TRUE(compareWithCircuit(row.d).agrees());

    // Back again: the tracks that were drawn end on their pads, so nothing is added.
    const qsizetype count = row.d.layout.tracks.size();
    row.d.circuit.components[1].footprint = QStringLiteral("0603");
    settle(row.d);
    row.update();
    EXPECT_EQ(row.d.layout.tracks.size(), count);
}

// Where something is in the way nothing is drawn over it: the track is named, and the connection is open.
TEST(BoardUpdate, NoTrackIsDrawnThroughOtherCopper) {
    Row row;
    Footprint f = bench::twoPads();
    f.name = QStringLiteral("turned round");
    std::swap(f.pads[0].at, f.pads[1].at);
    row.d.keep(f);
    row.d.circuit.components[1].footprint = f.name;
    settle(row.d);
    const qsizetype count = row.d.layout.tracks.size();
    const auto result = row.update();
    EXPECT_EQ(row.d.layout.tracks.size(), count);
    EXPECT_EQ(result.notReached.size(), 2u);
    Continuity open;
    open.follow(row.d);
    EXPECT_EQ(open.open().size(), 2u);
}

// The library has a new drawing of a footprint that half the board uses, with its pads further out. Every track that was on a pad is
// on it again, and none of them is near other copper.
TEST(BoardUpdate, AnotherDrawingForManyParts) {
    Design d = bench::exampleBoard();
    settle(d);
    Continuity before;
    before.follow(d);
    Footprint f = *d.footprints.value("0603");
    f.pads[0].at.x -= 700'000, f.pads[1].at.x += 700'000;
    d.keep(f);
    settle(d);
    const auto result = LayoutUpdate(d).apply({});
    EXPECT_GT(result.done.size(), 15);
    EXPECT_GT(result.design.layout.tracks.size(), d.layout.tracks.size());
    Continuity after;
    after.follow(result.design);
    EXPECT_LE(after.open().size(), before.open().size() + result.notReached.size());
    Check check;
    check.follow(result.design);
    for (const Track& t : result.design.layout.tracks) {
        if (!d.layout.tracks.contains(t.id)) EXPECT_TRUE(check.of(t).empty());
    }
}

TEST(BoardUpdate, FootprintWithTheSameNameAndOtherPads) {
    Row row;
    Footprint f = bench::twoPads();
    f.pads.removeLast();
    row.d.keep(f);
    settle(row.d);
    EXPECT_EQ(Parts(row.d).pads(row.placed(0)).size(), 2u); // the board has the one it was laid out with
    const LayoutComparison comparison = compareWithCircuit(row.d);
    ASSERT_EQ(kindsOf(comparison), std::vector(3, Kind::Footprint));
    row.update({.only = QSet<QString>{comparison.list[1].key}, .takeTracks = true});
    EXPECT_EQ(Parts(row.d).pads(row.placed(0)).size(), 2u);
    EXPECT_EQ(Parts(row.d).pads(row.placed(1)).size(), 1u);
    EXPECT_FALSE(row.d.layout.tracks.contains(row.tracks[3])); // to the pad that is gone
    EXPECT_TRUE(row.d.layout.tracks.contains(row.tracks[2]));
    EXPECT_EQ(compareWithCircuit(row.d).list.size(), 2u);
}

// --- nets -----------------------------------------------------------------------------------------------

TEST(BoardUpdate, TwoNetsBecomeOne) {
    Row row;
    const QUuid mid = row.trackNet(1), last = row.trackNet(3);
    row.page().lines.append({QUuid::createUuid(), on(15, 10), on(15, 14)});
    row.page().lines.append({QUuid::createUuid(), on(15, 14), on(25, 14)});
    row.page().lines.append({QUuid::createUuid(), on(25, 14), on(25, 10)});
    row.page().junctions.append({QUuid::createUuid(), on(15, 10)});
    row.page().junctions.append({QUuid::createUuid(), on(25, 10)});
    settle(row.d);
    const QUuid now = row.net("R2", "1");
    ASSERT_EQ(now, row.net("R2", "2"));
    ASSERT_EQ(now, mid); // it has the name
    EXPECT_EQ(row.trackNet(3), last);
    EXPECT_EQ(netName(row.d, last).left(1), "N"); // the board knows it still
    const LayoutComparison comparison = compareWithCircuit(row.d);
    ASSERT_EQ(kindsOf(comparison), std::vector{Kind::Pins});
    EXPECT_EQ(comparison.list[0].text, QString("R2.2 and R3.1 go from %1 to MID").arg(netName(row.d, last)));
    EXPECT_EQ(comparison.list[0].things.size(), 2u);
    EXPECT_TRUE(row.update().unclear.empty());
    EXPECT_EQ(row.trackNet(3), mid);
    EXPECT_EQ(row.onPad(1, 1), mid);
    EXPECT_TRUE(row.d.layout.nets.isEmpty());
    EXPECT_TRUE(compareWithCircuit(row.d).agrees());
}

TEST(BoardUpdate, ANetIsPartedWhereItsCopperIsToo) {
    Row row;
    row.d.layout.tracks.remove(row.tracks[2]); // R2.1 has no copper; a stub of its own then
    const QUuid stub = QUuid::createUuid(), mid = row.trackNet(1);
    row.d.layout.tracks.put({.id = stub, .net = mid, .from = mm(9.2, 0), .to = mm(9.2, 5)});
    row.page().lines[1] = {QUuid::createUuid(), on(11, 10), on(14, 10)};
    row.page().lines.append({QUuid::createUuid(), on(16, 10), on(19, 10)});
    row.page().labels[1].at = on(14, 10);
    settle(row.d);
    ASSERT_NE(row.net("R1", "2"), row.net("R2", "1"));
    ASSERT_EQ(row.net("R1", "2"), mid);
    ASSERT_EQ(kindsOf(compareWithCircuit(row.d)), std::vector{Kind::Pins});
    EXPECT_TRUE(row.update().unclear.empty());
    EXPECT_EQ(row.trackNet(1), mid);
    EXPECT_EQ(row.d.layout.tracks.find(stub)->net, row.net("R2", "1"));
    EXPECT_TRUE(compareWithCircuit(row.d).agrees());
}

TEST(BoardUpdate, CopperBetweenTwoNetsStaysAndIsListed) {
    Row row;
    const QUuid mid = row.trackNet(1);
    row.page().lines[1] = {QUuid::createUuid(), on(11, 10), on(14, 10)};
    row.page().lines.append({QUuid::createUuid(), on(16, 10), on(19, 10)});
    row.page().labels[1].at = on(14, 10);
    row.page().labels.append({QUuid::createUuid(), on(16, 10), "FAR"});
    settle(row.d);
    const auto result = row.update();
    EXPECT_EQ(result.unclear.size(), 2u);
    EXPECT_EQ(row.trackNet(1), mid);
    EXPECT_EQ(row.trackNet(2), mid);
    LayoutComparison comparison = compareWithCircuit(row.d);
    ASSERT_EQ(textsOf(comparison), QStringList{"2 tracks of MID join FAR and MID"});
    EXPECT_EQ(comparison.list[0].ready, Ready::No);
    EXPECT_TRUE(comparison.list[0].note.contains("R1.2 and R2.1"));
    EXPECT_TRUE(row.update().done.isEmpty());

    // A file keeps the question.
    const auto back = designFrom(plainTextOf(row.d));
    ASSERT_TRUE(back);
    EXPECT_EQ(textsOf(compareWithCircuit(*back)), textsOf(comparison));

    // The piece at R1 is taken away: the other one only leads to R2 now.
    row.d.layout.tracks.remove(row.tracks[1]);
    comparison = compareWithCircuit(row.d);
    ASSERT_EQ(textsOf(comparison), QStringList{"1 track of MID goes to FAR"});
    EXPECT_EQ(comparison.list[0].ready, Ready::Yes);
    row.update();
    EXPECT_EQ(row.trackNet(2), row.net("R2", "1"));
    EXPECT_TRUE(compareWithCircuit(row.d).agrees());
    EXPECT_TRUE(row.d.layout.unclear.isEmpty());
}

// Joined and parted again a net is another one, with another id. On the board nothing has happened.
TEST(BoardUpdate, JoinedAndPartedAgainIsNoDifference) {
    Row row;
    const QUuid last = row.trackNet(3);
    const Page before = row.page();
    row.page().lines.append({QUuid::createUuid(), on(19, 10), on(21, 10)}); // right through R2
    settle(row.d);
    EXPECT_FALSE(compareWithCircuit(row.d).agrees());
    row.page() = before;
    settle(row.d);
    EXPECT_NE(row.net("R2", "2"), last); // the circuit has made it a new one
    EXPECT_EQ(textsOf(compareWithCircuit(row.d)), QStringList());
    EXPECT_EQ(row.trackNet(3), row.net("R2", "2"));
    EXPECT_EQ(row.onPad(2, 0), row.net("R2", "2"));
}

TEST(BoardUpdate, ANetWithAnotherName) {
    Row row;
    row.d.circuit.classes.list.append({QStringLiteral("clock"), {QStringLiteral("CLK*")}});
    row.page().labels[1].text = QStringLiteral("CLK");
    settle(row.d);
    EXPECT_EQ(netName(row.d, row.trackNet(1)), "MID");
    const LayoutComparison comparison = compareWithCircuit(row.d);
    ASSERT_EQ(textsOf(comparison), QStringList{"The net MID is called CLK now"});
    EXPECT_EQ(comparison.list[0].kind, Kind::NetName);
    row.update();
    EXPECT_EQ(netName(row.d, row.trackNet(1)), "CLK");
    EXPECT_TRUE(row.d.layout.nets.isEmpty());
}

TEST(BoardUpdate, CopperOfANetThatIsGoneIsListed) {
    for (const bool take : {false, true}) {
        Row row;
        row.cut(2); // between R2 and R3: both pins are on no net
        const LayoutComparison comparison = compareWithCircuit(row.d);
        ASSERT_EQ(kindsOf(comparison), std::vector{Kind::Pins});
        EXPECT_TRUE(comparison.list[0].to.isNull());
        const QString name = netName(row.d, row.trackNet(3));
        EXPECT_EQ(comparison.list[0].text, QString("R2.2 and R3.1 leave %1 and are on no net").arg(name));
        const auto result = row.update({.takeTracks = take});
        EXPECT_EQ(row.d.layout.tracks.contains(row.tracks[3]), !take);
        const LayoutComparison left = compareWithCircuit(row.d);
        if (take) {
            EXPECT_TRUE(left.agrees());
            continue;
        }
        ASSERT_EQ(textsOf(left), QStringList{QString("1 track of %1 leads to R2.2 and R3.1").arg(name)});
        EXPECT_EQ(left.list[0].ready, Ready::WithTracks);
        EXPECT_TRUE(row.update().done.isEmpty());

        // The wire is drawn again: the track fits what it leads to once more.
        Row again = row;
        again.page().lines.append({QUuid::createUuid(), on(21, 10), on(29, 10)});
        settle(again.d);
        again.update();
        EXPECT_EQ(again.trackNet(3), again.net("R3", "1"));
        EXPECT_TRUE(compareWithCircuit(again.d).agrees());

        row.update({.takeTracks = true});
        EXPECT_FALSE(row.d.layout.tracks.contains(row.tracks[3]));
        EXPECT_TRUE(compareWithCircuit(row.d).agrees());
    }
}

// An area belongs to the pads in it. While some of them are on its net it keeps that, and stays away from the others by itself.
TEST(BoardUpdate, AreasFollowTheirPads) {
    Row row;
    const QUuid mid = row.trackNet(1), last = row.trackNet(3);
    const auto area = [&](const QUuid& net, double from, double to) {
        const QUuid id = QUuid::createUuid();
        row.d.layout.areas.put({.id = id, .net = net, .layer = kTop, .outline = {mm(from, -3), mm(to, -3), mm(to, 3), mm(from, 3)}});
        return id;
    };
    const QUuid both = area(mid, 0.2, 9.8), right = area(mid, 6, 9.8), joined = area(last, 10.2, 19.8);
    const QUuid via = QUuid::createUuid(); // in the right one only, without a track
    row.d.layout.vias.put({.id = via, .net = mid, .at = mm(8, 2)});
    row.d.layout.areas.remove(both);
    row.d.layout.areas.put({.id = both, .net = mid, .layer = kTop, .outline = {mm(0.2, -3), mm(9.8, -3), mm(9.8, 1), mm(0.2, 1)}});
    row.d.layout.tracks.remove(row.tracks[1]);
    row.d.layout.tracks.remove(row.tracks[2]);
    row.page().lines[1] = {QUuid::createUuid(), on(11, 10), on(14, 10)};
    row.page().lines.append({QUuid::createUuid(), on(16, 10), on(19, 10)});
    row.page().labels[1].at = on(14, 10);
    row.page().lines.append({QUuid::createUuid(), on(19, 10), on(21, 10)}); // R2 is bridged: its net takes R3.1 along
    settle(row.d);
    const QUuid far = row.net("R2", "1");
    ASSERT_NE(far, mid);
    ASSERT_EQ(row.net("R3", "1"), far);
    row.update();
    EXPECT_EQ(row.d.layout.areas.find(both)->net, mid);
    EXPECT_EQ(row.d.layout.areas.find(right)->net, far);
    EXPECT_EQ(row.d.layout.areas.find(joined)->net, far);
    EXPECT_EQ(row.d.layout.vias.find(via)->net, far); // it lies in that area, and in nothing else
    EXPECT_TRUE(compareWithCircuit(row.d).agrees());
}

// --- all together --------------------------------------------------------------------------------------

struct Said { // of a part on a board
    QString reference, value, footprint;
    QList<Pad> pads;
    QStringList nets; // by id and name

    bool operator==(const Said&) const = default;
};
std::map<std::pair<QString, QUuid>, Said> saidBy(const Design& d) {
    std::map<std::pair<QString, QUuid>, Said> all;
    const Parts parts(d);
    for (const Placement& p : d.layout.placements) {
        const TakenPart part = takenOf(d, p);
        Said said{part.reference, part.value, part.footprint, parts.footprint(p)->pads, {}};
        for (const PlacedPad& pad : parts.pads(p)) {
            said.nets << pad.net.toString() + netName(d, pad.net);
        }
        QString path;
        for (const QUuid& id : p.path) path += id.toString();
        all[{path, p.component}] = said;
    }
    return all;
}
Design madeFromNothing(Design d) { // with none of what the layout knows
    d.layout = Layout{.stack = d.layout.stack};
    placeBeside(d, usesOf(d.circuit));
    takeNew(d);
    return d;
}

// Slow and simple: which pads a piece touches, by the distance to each of them.
class PadsOf {
public:
    explicit PadsOf(const Design& d) : m_design(d) {
        const Parts parts(d);
        for (const Placement& p : d.layout.placements) {
            for (const PlacedPad& pad : parts.pads(p)) {
                const planar::Shape copper = copperOf(pad.pad);
                m_pads.push_back({{Piece::Kind::Pad, p.id, pad.index}, pad, copper, planar::bounds(copper)});
            }
        }
    }
    struct One {
        Piece piece;
        PlacedPad pad;
        planar::Shape copper;
        planar::Bounds box;
    };
    std::vector<const One*> touching(const QUuid& id) const {
        const Track* track = m_design.layout.tracks.find(id);
        const planar::Shape mine = track ? copperOf(*track) : copperOf(*m_design.layout.vias.find(id));
        const planar::Bounds box = planar::bounds(mine);
        std::vector<const One*> all;
        for (const One& one : m_pads) {
            const bool sameLayer = !track || one.pad.pad.hole || one.pad.pad.bottom == track->layer.bottom;
            const bool isNear = one.box.low.x <= box.high.x && box.low.x <= one.box.high.x && one.box.low.y <= box.high.y && box.low.y <= one.box.high.y;
            if (sameLayer && isNear && planar::distance(mine, one.copper).nm <= 0.0) all.push_back(&one);
        }
        return all;
    }

private:
    const Design& m_design;
    std::vector<One> m_pads;
};

// Nets have new ids each time, and what is sorted by them is in another order. By place it is always the same.
auto placeOf(const Track& t) { return std::tuple(t.from.x, t.from.y, t.to.x, t.to.y, t.layer.bottom); }

// Straight tracks for what is open, where there is room.
void drawOpen(Design& d, QRandomGenerator& random) {
    Continuity open;
    open.follow(d);
    std::vector<OpenLine> lines = open.open();
    const auto key = [](const OpenLine& line) { return std::minmax({std::pair(line.from.x, line.from.y), std::pair(line.to.x, line.to.y)}); };
    std::ranges::sort(lines, {}, key);
    Check check;
    check.follow(d);
    for (const OpenLine& line : lines) {
        for (const Layer& layer : {kTop, kBottom}) {
            const auto [from, to] = key(line);
            const Track t{.id = idOf(random), .net = line.net, .layer = layer, .width = 250'000, .from = {from.first, from.second}, .to = {to.first, to.second}};
            if (t.from != t.to && std::hypot(double(t.to.x - t.from.x), double(t.to.y - t.from.y)) < 4e7 && check.of(t).empty()) {
                d.layout.tracks.put(t);
                check.follow(d);
                break;
            }
        }
    }
}

TEST(BoardUpdate, AfterFiveHundredEditsAsIfMadeFromNothing) {
    for (const quint32 start : {1u, 2u}) {
        bench::CircuitEdits edits(start);
        QRandomGenerator random(start);
        Design d = bench::exampleBoard();
        settle(d);
        ASSERT_TRUE(compareWithCircuit(d).agrees());
        std::map<Kind, int> found;
        int made = 0, done = 0, cannot = 0, pieces = 0, unclear = 0, rounds = 0, notReached = 0, joints = 0;
        while (made < 500) {
            const Design drawn = d;
            for (int i = edits.below(12); i >= 0; --i) {
                made += edits.make(d, edits.any());
            }
            const LayoutUpdate update(d);
            for (const LayoutDifference& one : update.comparison().list) {
                ++found[one.kind];
                cannot += one.ready == Ready::No && one.kind != Kind::Copper;
            }
            const bool take = edits.below(3) == 0;
            const auto result = update.apply({.takeTracks = take});
            // Until then the board was as it had been.
            ASSERT_EQ(d.layout.tracks.size(), drawn.layout.tracks.size());
            ASSERT_EQ(d.layout.placements.size(), drawn.layout.placements.size());

            // The same parts and the same nets, and what stays is where it was.
            ASSERT_EQ(saidBy(result.design), saidBy(madeFromNothing(d))) << start << " after " << made;
            for (const Placement& p : result.design.layout.placements) {
                if (const Placement* was = d.layout.placements.find(p.id)) {
                    ASSERT_EQ(p.place, was->place);
                }
            }
            for (const LayoutDifference& one : compareWithCircuit(result.design).list) {
                ASSERT_EQ(one.kind, Kind::Copper) << one.text.toStdString();
                ASSERT_NE(one.ready, Ready::Yes) << one.text.toStdString();
            }
            // Copper is on the net of the pads it touches, or it is listed.
            QSet<QUuid> alive;
            for (const Net& net : std::as_const(result.design.circuit).nets) alive.insert(net.id);
            const QSet<QUuid> listed(result.design.layout.unclear.begin(), result.design.layout.unclear.end());
            const PadsOf pads(result.design);
            // What was joined to a pad is still, as far as that is the pad it was. (A larger pad may touch what is next to it, and that is
            // for the rules.)
            const auto wasJoined = [&](const QUuid& id, const Piece& pad) {
                const Track* t = d.layout.tracks.find(id);
                const Via* v = d.layout.vias.find(id);
                const Placement *was = d.layout.placements.find(pad.id), *is = result.design.layout.placements.find(pad.id);
                return (t || v) && was && is && *was->taken->shape == *is->taken->shape &&
                       was->taken->pads[pad.index].net == (t ? t->net : v->net) && !was->taken->pads[pad.index].net.isNull();
            };
            const auto look = [&](const auto& copper) {
                for (const auto& one : copper) {
                    ++pieces;
                    if (listed.contains(one.id)) {
                        ++unclear;
                        continue;
                    }
                    ASSERT_TRUE(alive.contains(one.net)) << made;
                    for (const PadsOf::One* pad : pads.touching(one.id)) {
                        if (!wasJoined(one.id, pad->piece)) continue;
                        ++joints;
                        ASSERT_EQ(pad->pad.net, one.net) << start << " after " << made;
                    }
                }
            };
            if (rounds % 2 == 0) { // it takes a while
                look(result.design.layout.tracks);
                look(result.design.layout.vias);
            }
            done += static_cast<int>(result.done.size());
            notReached += static_cast<int>(result.notReached.size());
            ++rounds;
            d = result.design;
            std::vector<Track> asked; // a person takes half of them away, and draws others
            for (const Track& t : std::as_const(d.layout).tracks) {
                if (listed.contains(t.id)) asked.push_back(t);
            }
            std::ranges::sort(asked, {}, placeOf);
            for (std::size_t i = 0; i < asked.size(); i += 2) d.layout.tracks.remove(asked[i].id);
            drawOpen(d, random);
            settle(d);
        }
        for (const Kind kind : {Kind::NewPart, Kind::GonePart, Kind::Footprint, Kind::Value, Kind::Reference, Kind::Pins, Kind::NetName, Kind::Copper}) {
            EXPECT_GT(found[kind], 3) << static_cast<int>(kind);
        }
        EXPECT_EQ(cannot, 0);
        EXPECT_GT(joints, 500);
        EXPECT_LT(unclear, pieces / 5); // most of it is clear
        std::printf("[ counted  ] start %u: %d updates, %d changes done, %d refused, %d of %d pieces of copper unclear, %d tracks no longer at their pad\n", start,
                    rounds, done, cannot, unclear, pieces, notReached);
    }
}

// In whatever order the lines are agreed to, one at a time: in the end it is the board it would have been at once.
TEST(BoardUpdate, LineByLineIsTheSameAsAllAtOnce) {
    Design d = bench::exampleBoard();
    settle(d);
    bench::workOn(d);
    const LayoutUpdate update(d);
    std::set<Kind> kinds;
    for (const LayoutDifference& one : update.comparison().list) kinds.insert(one.kind);
    EXPECT_GE(kinds.size(), 7u);
    const Design atOnce = update.apply({}).design;
    QRandomGenerator random(3);
    for (int round = 0; round < 6; ++round) {
        Design step = d;
        int lines = 0;
        while (true) {
            const LayoutUpdate next(step);
            QStringList keys;
            for (const LayoutDifference& one : next.comparison().list) {
                if (one.ready == Ready::Yes) keys << one.key;
            }
            if (keys.isEmpty()) break;
            const QString key = keys.at(random.bounded(static_cast<int>(keys.size())));
            const auto result = next.apply({.only = QSet<QString>{key}});
            ASSERT_EQ(result.done, QSet<QString>{key});
            ASSERT_EQ(compareWithCircuit(result.design).find(key), nullptr) << key.toStdString();
            step = result.design;
            ASSERT_LT(++lines, 200);
        }
        EXPECT_EQ(saidBy(step), saidBy(atOnce)) << round;
        for (const Track& t : atOnce.layout.tracks) {
            if (d.layout.tracks.contains(t.id)) ASSERT_EQ(step.layout.tracks.find(t.id)->net, t.net) << round;
        }
    }
}

TEST(BoardUpdate, UndoSaveAndOpen) {
    BoardDocument doc("Board", bench::exampleBoard());
    const Design start = doc.design();
    int heard = 0;
    QObject::connect(&doc, &BoardDocument::layoutChanged, [&] { ++heard; });
    doc.transact("Work", [](Design& d) {
        bench::workOn(d);
        return true;
    });
    EXPECT_EQ(heard, 0); // the board has not changed in silence
    const QStringList texts = textsOf(doc.comparison());
    EXPECT_GT(texts.size(), 10);
    const Design worked = doc.design();

    QTemporaryDir dir;
    for (const bool text : {false, true}) {
        const QString path = dir.filePath("x.blpcb");
        QString error;
        ASSERT_TRUE(saveDesign(doc.design(), path, &error, {}, text)) << error.toStdString();
        LoadedDesign back = loadDesign(path);
        ASSERT_TRUE(back.ok) << back.error.toStdString();
        EXPECT_TRUE(back.design.layout == worked.layout) << text;
        const BoardDocument again("Again", back.design);
        EXPECT_EQ(textsOf(again.comparison()), texts);
        EXPECT_TRUE(again.design().layout == worked.layout);
    }

    const LayoutUpdate update(doc.design());
    doc.transact("Update from Schematic", [&](Design& d) {
        d.layout = update.apply({}).design.layout;
        return true;
    });
    EXPECT_EQ(heard, 1);
    const Layout updated = doc.design().layout;
    const auto left = textsOf(doc.comparison());
    EXPECT_LT(left.size(), 4);
    doc.undo();
    EXPECT_TRUE(doc.design().layout == worked.layout);
    EXPECT_EQ(textsOf(doc.comparison()), texts);
    doc.undo();
    EXPECT_TRUE(doc.design().layout == start.layout);
    EXPECT_TRUE(doc.comparison().agrees());
    doc.redo();
    doc.redo();
    EXPECT_TRUE(doc.design().layout == updated);
    EXPECT_EQ(textsOf(doc.comparison()), left);
}

TEST(BoardUpdate, MistakesInFilesAreToldInWords) {
    Row row;
    row.d.circuit.components[1].footprint = {};
    row.page().labels[1].text = QStringLiteral("CLK");
    settle(row.d);
    const nlohmann::json good = nlohmann::json::parse(plainTextOf(row.d).toStdString())["layout"];
    ASSERT_TRUE(good.contains("footprints") && good.contains("nets"));
    const auto taken = std::ranges::find_if(good["placements"], [](const auto& p) { return p.contains("taken"); }) - good["placements"].begin();
    const auto refused = [&](auto&& change) {
        nlohmann::json j = good;
        change(j);
        try {
            layoutFrom(j);
        } catch (const std::exception& e) {
            return std::string(e.what());
        }
        return std::string();
    };
    EXPECT_EQ(refused([](auto&) {}), "");
    EXPECT_NE(refused([&](auto& j) { j["placements"][taken]["taken"]["shape"] = 5; }), "");
    EXPECT_NE(refused([&](auto& j) { j["placements"][taken]["taken"]["pads"].erase(0); }), "");
    EXPECT_NE(refused([](auto& j) { j["nets"][0]["id"] = "?"; }), "");
    EXPECT_NE(refused([](auto& j) { j["unclear"] = {1}; }), "");
}

TEST(BoardUpdate, TheBoardOfTheBenchmark) {
    const bench::UpdateBoard board(5'000);
    EXPECT_GT(compareWithCircuit(board.design).list.size(), 20u);
    EXPECT_NE(bench::UpdateBoard::wrong(board.design), QString());
    EXPECT_EQ(bench::UpdateBoard::wrong(LayoutUpdate(board.design).apply({}).design), QString());
}

// --- beside the board ----------------------------------------------------------------------------------

// Those that have been placed lie a millimetre from everything, or further: a person can take hold of each.
void expectRoom(const Design& d, const std::vector<QUuid>& placed, const char* what) {
    const Parts parts(d);
    const QSet<QUuid> fresh(placed.begin(), placed.end());
    std::vector<std::pair<QUuid, planar::Bounds>> rooms;
    for (const Placement& p : d.layout.placements) rooms.emplace_back(p.id, parts.room(p));
    int near = 0;
    for (std::size_t i = 0; i < rooms.size(); ++i) {
        for (std::size_t k = 0; k < i; ++k) {
            const auto& [one, a] = rooms[i];
            const auto& [other, b] = rooms[k];
            const Length x = std::max(a.low.x - b.high.x, b.low.x - a.high.x), y = std::max(a.low.y - b.high.y, b.low.y - a.high.y);
            near += (fresh.contains(one) || fresh.contains(other)) && std::max(x, y) < kPerMm;
        }
    }
    EXPECT_EQ(near, 0) << what;
}

TEST(BoardUpdate, NewPartsHaveRoomBesideTheBoard) {
    for (const int count : {1, 30, 300}) {
        Design d = bench::withoutLast(28 + count, 28);
        settle(d);
        ASSERT_TRUE(d.form.shape && !d.form.shape->board.empty());
        const planar::Bounds board = d.form.shape->board.bounds();
        std::vector<QUuid> placed = LayoutUpdate(d).apply({}).placed;
        d = LayoutUpdate(d).apply({}).design;
        ASSERT_GE(static_cast<int>(placed.size()), count);
        bench::addParts(d, 30); // and more, while those are waiting still
        const auto more = LayoutUpdate(d).apply({});
        ASSERT_EQ(more.placed.size(), 30u);
        for (const Placement& p : d.layout.placements) {
            EXPECT_EQ(more.design.layout.placements.find(p.id)->place, p.place);
        }
        d = more.design;
        placed.insert(placed.end(), more.placed.begin(), more.placed.end());
        EXPECT_TRUE(compareWithCircuit(d).agrees());
        const Parts parts(d);
        planar::Bounds all;
        for (const QUuid& id : placed) {
            const planar::Bounds room = parts.room(*d.layout.placements.find(id));
            EXPECT_TRUE(room.low.x > board.high.x || room.high.x < board.low.x || room.low.y > board.high.y || room.high.y < board.low.y);
            all.add(room.low), all.add(room.high);
        }
        EXPECT_LT(std::max(all.high.x, -all.low.x), kBoardLimit);
        expectRoom(d, placed, qPrintable(QString::number(count)));
        // Not strung out: with 300 parts it is no longer than a few times what they take.
        EXPECT_LT((all.high.x - all.low.x) / 1'000'000, count == 300 ? 400 : 250) << count;
        EXPECT_LT((all.high.y - all.low.y) / 1'000'000, count == 300 ? 400 : 250) << count;
    }
}

// A block that is used twice has its parts on the board twice, each with the nets of its own use, and a group of its own.
TEST(BoardUpdate, PartsInBlocksComeAndGoWithEachUse) {
    QRandomGenerator ids(6);
    Design d;
    d.keep(bench::symbolOf(QStringLiteral("two"), 1));
    d.keep(bench::twoPads());
    Circuit& c = d.circuit;
    const Block block{idOf(ids), "Half"};
    c.blocks = {block};
    const QUuid first = idOf(ids), second = idOf(ids);
    c.components = {{.id = first, .reference = "R1", .symbol = "two", .footprint = "0603"}, {.id = second, .reference = "R2", .symbol = "two", .footprint = "0603"}};
    const auto use = [&](const char* name) { return electrical::BlockUse{.id = idOf(ids), .block = block.id, .name = name}; };
    c.pages = {{.id = idOf(ids), .name = "One", .uses = {use("Left"), use("Right")}},
               {.id = idOf(ids), .name = "Half", .block = block.id, .symbols = {{idOf(ids), first, 1, {on(10, 10)}}, {idOf(ids), second, 1, {on(20, 10)}}}}};
    c.pages[1].lines.append({idOf(ids), on(11, 10), on(19, 10)}); // R1.2 to R2.1, in each use
    settle(d);
    const auto called = [&](const Design& of) {
        QStringList names;
        for (const Placement& p : of.layout.placements) names << referenceOf(of, p);
        names.sort();
        return names;
    };
    EXPECT_EQ(textsOf(compareWithCircuit(d)), (QStringList{"Left/R1 is not on the board yet: 0603", "Left/R2 is not on the board yet: 0603",
                                                           "Right/R1 is not on the board yet: 0603", "Right/R2 is not on the board yet: 0603"}));
    d = LayoutUpdate(d).apply({}).design;
    ASSERT_EQ(called(d), (QStringList{"Left/R1", "Left/R2", "Right/R1", "Right/R2"}));
    const auto at = [&](const char* name) -> const Placement& {
        return *std::ranges::find_if(d.layout.placements, [&](const Placement& p) { return referenceOf(d, p) == QLatin1String(name); });
    };
    const Parts parts(d);
    const auto net = [&](const char* name, std::size_t pad) { return parts.pads(at(name))[pad].net; };
    EXPECT_FALSE(net("Left/R1", 1).isNull());
    EXPECT_EQ(net("Left/R1", 1), net("Left/R2", 0));
    EXPECT_EQ(net("Right/R1", 1), net("Right/R2", 0));
    EXPECT_NE(net("Left/R1", 1), net("Right/R1", 1));
    const auto apart = [&](const char* a, const char* b) {
        const Point way = at(a).place.at - at(b).place.at;
        return std::hypot(double(way.x), double(way.y));
    };
    EXPECT_LT(apart("Left/R1", "Left/R2"), apart("Left/R1", "Right/R1"));

    // One use is taken away, and in the other a part gets a value: this is one line, as a block has one value for all its uses.
    const Place left = at("Left/R1").place;
    c.pages[0].uses.removeLast();
    c.components[0].value = "1k";
    settle(d);
    EXPECT_EQ(textsOf(compareWithCircuit(d)), (QStringList{"Right/R1 is gone", "Right/R2 is gone", "Left/R1 has the value 1k"}));
    d = LayoutUpdate(d).apply({}).design;
    EXPECT_EQ(called(d), (QStringList{"Left/R1", "Left/R2"}));
    EXPECT_EQ(at("Left/R1").place, left);
    EXPECT_TRUE(compareWithCircuit(d).agrees());
}

TEST(BoardUpdate, NewPartsLieAsTheyAreDrawn) {
    Design d;
    d.keep(bench::symbolOf(QStringLiteral("two"), 1));
    d.keep(bench::twoPads());
    d.circuit.pages.append({.id = QUuid::createUuid(), .name = "One"});
    QHash<QString, QUuid> of;
    const auto part = [&](const char* name, int column, int row) {
        const QUuid id = QUuid::createUuid();
        of.insert(QString::fromLatin1(name), id);
        d.circuit.components.append({.id = id, .reference = QString::fromLatin1(name), .symbol = "two", .footprint = "0603"});
        d.circuit.pages[0].symbols.append({QUuid::createUuid(), id, 1, {on(column, row)}});
    };
    part("A", 10, 40), part("B", 40, 40), part("C", 10, 10), part("D", 40, 10);
    settle(d);
    const auto result = LayoutUpdate(d).apply({});
    d = result.design;
    const auto at = [&](const char* name) { return std::ranges::find(d.layout.placements, of.value(QString::fromLatin1(name)), &Placement::component)->place.at; };
    EXPECT_LT(at("A").x, at("B").x);
    EXPECT_LT(at("C").x, at("D").x);
    EXPECT_GT(at("A").y, at("C").y);
    EXPECT_GT(at("B").y, at("D").y);
    EXPECT_GE(std::min({at("A").x, at("C").x, at("C").y, at("D").y}), 0); // from the origin on, on a board with nothing on it
    expectRoom(d, result.placed, "four");
}

} // namespace
} // namespace bl::board
