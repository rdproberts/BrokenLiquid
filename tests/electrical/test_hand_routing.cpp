#include "bench/HandRouting.h"
#include "board/BoardDocument.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <array>
#include <memory>
#include <numbers>
#include <random>

namespace bl::board {
namespace {

constexpr auto mm = planar::kPerMm;
Point pt(int x, int y) {
    return {x * mm, y * mm};
}

struct Trial {
    Design d;
    QUuid a = QUuid::createUuid(), b = QUuid::createUuid();
    Trial() {
        d.circuit.nets = {Net{.id = a, .name = "A", .given = true}, Net{.id = b, .name = "B", .given = true}};
        d.rules.set({}, {{Rule::Clearance, 200'000}, {Rule::TrackMin, 100'000}});
    }
    Track line(Point from, Point to) const {
        return {.id = QUuid::createUuid(), .net = a, .from = from, .to = to};
    }
    QUuid put(Point from, Point to) {
        auto t = line(from, to);
        d.layout.tracks.put(t);
        return t.id;
    }
    std::unique_ptr<BoardDocument> board() const { return std::make_unique<BoardDocument>(QStringLiteral("Trial"), d); }
    QUuid via(Point p) {
        Via v{QUuid::createUuid(), a, p};
        d.layout.vias.put(v);
        return v.id;
    }
};

TEST(BoardHandRoute, BothWaysRoundDirectAndArc) {
    Trial trial;
    Check rules;
    rules.follow(trial.d);
    const auto t = trial.line({}, pt(10, 4));
    const auto straight = stroke(rules, t, PathStyle::Direct, false);
    ASSERT_EQ(straight.tracks.size(), 1u);
    EXPECT_EQ(straight.end, t.to);
    for (bool diagonal : {true, false}) {
        const auto step = stroke(rules, t, PathStyle::Octilinear, diagonal);
        ASSERT_EQ(step.tracks.size(), 2u);
        EXPECT_EQ(step.tracks[0].to, diagonal ? pt(4, 4) : pt(6, 0));
        EXPECT_EQ(step.tracks[0].to, step.tracks[1].from);
        const auto round = stroke(rules, t, PathStyle::Rounded, diagonal);
        ASSERT_EQ(round.tracks.size(), 3u);
        const auto& curve = round.tracks[1];
        ASSERT_TRUE(curve.over);
        EXPECT_EQ(curve.from, diagonal ? (Point{2000000, 2000000}) : (Point{3171573, 0}));
        EXPECT_EQ(curve.to, diagonal ? (Point{6828427, 4000000}) : pt(8, 2));
        ASSERT_TRUE(bendOf(curve));
        EXPECT_NEAR(std::abs(bendOf(curve)->sweep), std::numbers::pi / 4, 0.00001);
    }
}

TEST(BoardHandRoute, StopOrMarkAndSave) {
    Trial trial;
    auto wall = trial.line(pt(5, -3), pt(5, 3));
    wall.net = trial.b;
    trial.d.layout.tracks.put(wall);
    Check rules;
    rules.follow(trial.d);
    const auto t = trial.line({}, pt(10, 0));
    const auto stopped = stroke(rules, t, PathStyle::Octilinear, false);
    EXPECT_EQ(stopped.end, (Point{4600000, 0}));
    EXPECT_TRUE(stopped.by.has_value());
    const auto forced = stroke(rules, t, PathStyle::Direct, false, false);
    ASSERT_EQ(forced.tracks.size(), 1u);
    const auto& bad = forced.tracks.front();
    EXPECT_TRUE(bad.overrideRule);
    trial.d.layout.tracks.put(bad);
    const auto again = layoutFrom(toJson(trial.d.layout));
    ASSERT_TRUE(again.tracks.find(bad.id));
    EXPECT_TRUE(again.tracks.find(bad.id)->overrideRule);
}

// One board, and one edit after the other: strokes, drags of pieces, corners and vias, deletions.
TEST(BoardHandRoute, FiveThousandEditsInARowKeepTheRulesAndTheConnections) {
    Trial trial;
    std::mt19937 rng(73019);
    const auto between = [&](int low, int high) { return std::uniform_int_distribution<int>(low, high)(rng); };
    const auto place = [&] { return Point{between(-20'000'000, 20'000'000), between(-20'000'000, 20'000'000)}; };
    for (int i = 0; i < 12; ++i) { // of both nets, too far from each other to be in the way at the start
        const Via v{QUuid::createUuid(), i % 2 ? trial.a : trial.b, pt(-18 + 12 * (i % 4), -14 + 12 * (i / 4))};
        trial.d.layout.vias.put(v);
    }
    BoardDocument board(QStringLiteral("Trial"), trial.d);
    std::vector<Layout> states{board.design().layout};
    const auto pick = [&](const auto& items) { return *std::next(items.begin(), between(0, int(items.size()) - 1)); };
    std::array<int, 4> made{}, no{};
    for (int i = 0; i < 5000; ++i) {
        SCOPED_TRACE(i);
        const Layout& layout = board.design().layout;
        const int what = layout.tracks.size() < 10 ? 0 : layout.tracks.size() > 120 ? 3 : between(0, 9) < 5 ? 0 : between(1, 2);
        RouteEdit edit;
        QUuid net;
        if (layout.vias.size() < 12) { // whole tracks go with theirs
            edit.vias.push_back(Via{QUuid::createUuid(), i % 2 ? trial.a : trial.b, place()});
            checkEdit(board, edit);
        } else if (what == 0) {
            const Via from = pick(layout.vias), to = pick(layout.vias);
            net = from.net;
            Track t{.net = net, .layer = {LayerKind::Copper, between(0, 1) == 1}, .from = from.at, .to = between(0, 2) ? to.at : place()};
            const auto way = stroke(board.check(), t, PathStyle(i % 3), i % 2 != 0);
            for (const Track& piece : way.tracks) ASSERT_TRUE(board.check().of(piece).empty());
            edit.tracks = way.tracks;
            if (i % 7 == 0) replaceRun(board.design(), edit);
            checkEdit(board, edit);
        } else if (what == 3) {
            edit = deleteRun(board.design(), pick(layout.tracks).id, i % 2 != 0);
        } else if (what == 2 && i % 5 == 0) {
            const Via v = pick(layout.vias);
            net = v.net;
            edit = dragCopper(board, v.id, v.at, v.at + Point{between(-3'000'000, 3'000'000), between(-3'000'000, 3'000'000)}, 0);
        } else {
            const Track t = pick(layout.tracks);
            net = t.net;
            const Point held = what == 1 ? Point{(t.from.x + t.to.x) / 2, (t.from.y + t.to.y) / 2} : t.to;
            edit = dragCopper(board, t.id, held, held + Point{between(-3'000'000, 3'000'000), between(-3'000'000, 3'000'000)}, 50'000);
        }
        if (edit.empty() || !edit.problem.isEmpty()) {
            ++no[std::size_t(what)];
            continue;
        }
        ++made[std::size_t(what)];
        const Continuity& continuity = board.continuity();
        std::vector<Piece> joined; // the vias that hang together before
        if (what != 3) {
            for (const Via& v : layout.vias) {
                if (v.net != net) continue;
                const auto all = continuity.joined({Piece::Kind::Via, v.id});
                if (all.size() > joined.size()) joined = all;
            }
            std::erase_if(joined, [&](const Piece& piece) { return piece.kind != Piece::Kind::Via || edit.remove.contains(piece.id); });
        }
        ASSERT_TRUE(board.transact(QStringLiteral("Edit"), [&](Design& next) {
            edit.apply(next);
            return true;
        }));
        states.push_back(board.design().layout);
        for (const Track& t : board.design().layout.tracks) ASSERT_NE(t.from, t.to);
        if (!joined.empty()) {
            const auto now = board.continuity().joined(joined.front());
            ASSERT_TRUE(std::ranges::includes(now, joined)) << "a connection is lost";
        }
        if (i % 50 == 0) { // by somebody who has not seen the edits
            Check fresh;
            fresh.follow(board.design());
            for (const Track& t : board.design().layout.tracks) ASSERT_TRUE(fresh.at(t.id).empty());
            for (const Via& v : board.design().layout.vias) ASSERT_TRUE(fresh.at(v.id).empty());
            Continuity other;
            other.follow(board.design());
            for (const Via& v : board.design().layout.vias) {
                for (const Piece& piece : other.joined({Piece::Kind::Via, v.id})) {
                    const Track* t = board.design().layout.tracks.find(piece.id);
                    ASSERT_TRUE(!t || t->net == v.net) << "two nets are joined";
                }
            }
        }
    }
    for (const int count : made) EXPECT_GT(count, 50);
    for (const int count : {no[0], no[1], no[2]}) EXPECT_GT(count, 50);
    for (int i = 0; i < 400; ++i) {
        states.pop_back();
        board.undo();
        ASSERT_TRUE(board.design().layout == states.back()) << states.size() << " steps from the start";
    }
}

TEST(BoardHandRoute, CornerViaLockedJunctionAndReplacement) {
    Trial trial;
    const auto a = trial.put({}, pt(4, 0));
    const auto b = trial.put(pt(4, 0), pt(4, 4));
    auto corner = dragCopper(*trial.board(), a, pt(4, 0), pt(3, 1), 100);
    ASSERT_TRUE(corner.problem.isEmpty());
    EXPECT_EQ(corner.tracks.size(), 2u);
    RouteEdit detour;
    detour.tracks = {trial.line({}, pt(1, 4)), trial.line(pt(1, 4), pt(4, 4))};
    replaceRun(trial.d, detour);
    EXPECT_EQ(detour.remove, (QSet<QUuid>{a, b}));
    checkEdit(*trial.board(), detour);
    EXPECT_TRUE(detour.problem.isEmpty());
    const auto c = trial.put(pt(4, 0), pt(8, 0));
    EXPECT_EQ(deleteRun(trial.d, a, false).remove, (QSet<QUuid>{a}));
    EXPECT_EQ(deleteRun(trial.d, a, true).remove, (QSet<QUuid>{a, b, c}));
    const auto v = trial.via(pt(4, 0));
    auto via = dragCopper(*trial.board(), v, pt(4, 0), pt(6, 1), 0);
    ASSERT_TRUE(via.problem.isEmpty());
    EXPECT_EQ(via.tracks.size(), 3u);
    trial.d.layout.tracks.edit(c, [](Track& piece) { piece.locked = true; });
    EXPECT_FALSE(dragCopper(*trial.board(), v, pt(4, 0), pt(6, 1), 0).problem.isEmpty());
}

TEST(BoardHandRoute, EndingOnAMidpointCreatesAnEditableJunction) {
    Trial trial;
    trial.put({}, pt(10, 0));
    RouteEdit branch;
    branch.tracks.push_back(trial.line(pt(5, 4), pt(5, 0)));
    const auto id = branch.tracks.front().id;
    checkEdit(*trial.board(), branch);
    ASSERT_TRUE(branch.problem.isEmpty());
    branch.apply(trial.d);
    ASSERT_EQ(trial.d.layout.tracks.size(), 3);
    EXPECT_EQ(deleteRun(trial.d, id, false).remove.size(), 1);
    EXPECT_EQ(deleteRun(trial.d, id, true).remove.size(), 3);
    EXPECT_EQ(dragCopper(*trial.board(), id, pt(5, 0), pt(6, 1), 0).tracks.size(), 3u);
}

// A click on the way leaves a straight line in two pieces. It is dragged as one.
TEST(BoardHandRoute, AStraightLineInPiecesSlidesAsOne) {
    Trial trial;
    trial.put(pt(0, -3), {});
    const auto left = trial.put({}, pt(4, 0)), right = trial.put(pt(4, 0), pt(10, 0)), end = trial.put(pt(10, 0), pt(12, -2));
    const auto edit = dragCopper(*trial.board(), right, pt(7, 0), pt(7, 1), 1000);
    ASSERT_TRUE(edit.problem.isEmpty()) << edit.problem.toStdString();
    EXPECT_EQ(edit.remove, QSet<QUuid>{left});
    edit.apply(trial.d);
    EXPECT_EQ(trial.d.layout.tracks.find(right)->from, pt(0, 1));
    EXPECT_EQ(trial.d.layout.tracks.find(right)->to, pt(9, 1));
    EXPECT_EQ(trial.d.layout.tracks.find(end)->from, pt(9, 1));
}

// It stops where nothing is left of a neighbour, or of itself.
TEST(BoardHandRoute, ASlideEndsWhereAPieceWouldTurnRound) {
    Trial trial;
    const auto first = trial.put(pt(0, -3), {}), piece = trial.put({}, pt(10, 0)), last = trial.put(pt(10, 0), pt(10, -5));
    auto edit = dragCopper(*trial.board(), piece, pt(5, 0), pt(5, -4), 1000);
    ASSERT_TRUE(edit.problem.isEmpty()) << edit.problem.toStdString();
    EXPECT_TRUE(edit.remove.contains(first));
    edit.apply(trial.d);
    EXPECT_EQ(trial.d.layout.tracks.find(piece)->from, pt(0, -3));
    EXPECT_EQ(trial.d.layout.tracks.find(piece)->to, pt(10, -3));
    EXPECT_EQ(trial.d.layout.tracks.find(last)->from, pt(10, -3));

    Trial roof; // both sides lean in
    const auto up = roof.put({}, pt(4, 4)), top = roof.put(pt(4, 4), pt(6, 4)), down = roof.put(pt(6, 4), pt(10, 0));
    edit = dragCopper(*roof.board(), top, pt(5, 4), pt(5, 9), 1000);
    ASSERT_TRUE(edit.problem.isEmpty()) << edit.problem.toStdString();
    EXPECT_TRUE(edit.remove.contains(top));
    edit.apply(roof.d);
    EXPECT_EQ(roof.d.layout.tracks.find(up)->to, pt(5, 5));
    EXPECT_EQ(roof.d.layout.tracks.find(down)->from, pt(5, 5));
}

// What a piece ends on stays where it is. A new piece at 45 degrees leads from there to where it has been slid.
TEST(BoardHandRoute, APieceLeavesAViaAndABranchWhereTheyAre) {
    Trial trial;
    const auto v = trial.via({});
    const auto piece = trial.put({}, pt(10, 0));
    trial.put(pt(10, 0), pt(14, 3));
    trial.put(pt(10, 0), pt(14, -3));
    for (const int side : {1, -1}) {
        const auto edit = dragCopper(*trial.board(), piece, pt(5, 0), pt(5, 2 * side), 1000);
        ASSERT_TRUE(edit.problem.isEmpty()) << edit.problem.toStdString();
        ASSERT_EQ(edit.tracks.size(), 3u);
        auto next = trial.d;
        edit.apply(next);
        EXPECT_EQ(next.layout.tracks.find(piece)->from, pt(2, 2 * side));
        EXPECT_EQ(next.layout.tracks.find(piece)->to, pt(8, 2 * side));
        EXPECT_EQ(next.layout.vias.find(v)->at, Point{});
        // And back, until the three are one line again.
        const BoardDocument moved(QStringLiteral("Trial"), next);
        const auto back = dragCopper(moved, piece, pt(5, 2 * side), pt(5, -1 * side), 1000);
        ASSERT_TRUE(back.problem.isEmpty()) << back.problem.toStdString();
        EXPECT_EQ(back.remove.size(), 2);
        back.apply(next);
        EXPECT_EQ(next.layout.tracks.find(piece)->from, Point{});
        EXPECT_EQ(next.layout.tracks.find(piece)->to, pt(10, 0));
    }
    const auto peak = dragCopper(*trial.board(), piece, pt(5, 0), pt(5, 9), 1000); // no further than half its length
    ASSERT_TRUE(peak.problem.isEmpty()) << peak.problem.toStdString();
    EXPECT_EQ(peak.remove, QSet<QUuid>{piece});
    ASSERT_EQ(peak.tracks.size(), 2u);
    EXPECT_EQ(peak.tracks.front().to, pt(5, 5));
}

TEST(BoardHandRoute, RoundCornersStayRound) {
    Trial trial;
    Check rules;
    rules.follow(trial.d);
    auto way = trial.line({}, pt(10, 4));
    const auto round = stroke(rules, way, PathStyle::Rounded, false); // along, and then up at 45 degrees
    ASSERT_EQ(round.tracks.size(), 3u);
    for (const auto& t : round.tracks) trial.d.layout.tracks.put(t);
    const auto flat = round.tracks[0].id, bend = round.tracks[1].id, steep = round.tracks[2].id;
    const auto isRound = [&](const Design& d) {
        const Track &a = *d.layout.tracks.find(flat), &arc = *d.layout.tracks.find(bend), &b = *d.layout.tracks.find(steep);
        EXPECT_EQ(a.to, arc.from);
        EXPECT_EQ(arc.to, b.from);
        const auto turn = bendOf(arc);
        ASSERT_TRUE(turn);
        for (const auto& [line, at] : {std::pair{a, arc.from}, {b, arc.to}}) { // the radius stands on both lines
            const Point along = line.to - line.from, radius = at - turn->centre;
            EXPECT_NEAR((double(along.x) * double(radius.x) + double(along.y) * double(radius.y)) / lengthOf(along) / lengthOf(radius), 0.0, 1e-4);
        }
    };
    auto next = trial.d;
    auto edit = dragCopper(*trial.board(), flat, pt(1, 0), pt(1, 1), 1000);
    ASSERT_TRUE(edit.problem.isEmpty()) << edit.problem.toStdString();
    edit.apply(next);
    EXPECT_EQ(next.layout.tracks.find(flat)->from, pt(0, 1));
    isRound(next);
    for (const Point held : {*round.tracks[1].over, round.tracks[1].from, round.tracks[1].to}) { // the arc itself, and where it begins
        next = trial.d;
        edit = dragCopper(*trial.board(), bend, held, held + pt(1, -1), 1000);
        ASSERT_TRUE(edit.problem.isEmpty()) << edit.problem.toStdString();
        edit.apply(next);
        EXPECT_EQ(next.layout.tracks.find(flat)->from, Point{});
        EXPECT_EQ(next.layout.tracks.find(steep)->to, pt(10, 4));
        isRound(next);
    }
}

TEST(BoardHandRoute, WhatWasWrongBeforeIsNoReasonToRefuse) {
    Trial trial;
    const auto track = trial.put({}, pt(10, 0));
    auto other = trial.line(pt(8, -3), pt(8, 3));
    other.net = trial.b;
    trial.d.layout.tracks.put(other);
    RouteEdit branch; // far from where the two cross
    branch.tracks.push_back(trial.line(pt(2, 3), pt(2, 0)));
    checkEdit(*trial.board(), branch);
    EXPECT_TRUE(branch.problem.isEmpty()) << branch.problem.toStdString();
    EXPECT_EQ(branch.tracks.size(), 3u);
    RouteEdit worse;
    worse.tracks.push_back(trial.line(pt(2, 2), pt(9, 2)));
    checkEdit(*trial.board(), worse);
    EXPECT_FALSE(worse.problem.isEmpty());

    const auto board = trial.board();
    Design next = trial.d;
    next.layout.tracks.edit(track, [](Track& t) { t.locked = true; });
    QString why;
    EXPECT_TRUE(checkCopper(*board, next, &why)) << why.toStdString();
    const auto locked = std::make_unique<BoardDocument>(QStringLiteral("Trial"), next);
    Design again = next;
    again.layout.tracks.edit(track, [](Track& t) { t.locked = false; });
    EXPECT_TRUE(checkCopper(*locked, again, &why)) << why.toStdString();
    EXPECT_FALSE(again.layout.tracks.find(track)->locked);
}

TEST(BoardHandRoute, StraightPiecesBecomeOneButNotAcrossAVia) {
    Trial trial;
    RouteEdit edit;
    edit.tracks = {trial.line({}, pt(3, 0)), trial.line(pt(3, 0), pt(5, 0)), trial.line(pt(5, 0), pt(9, 0)), trial.line(pt(9, 0), pt(9, 4))};
    edit.vias = {Via{QUuid::createUuid(), trial.a, pt(5, 0)}};
    joinStraight(edit);
    ASSERT_EQ(edit.tracks.size(), 3u);
    EXPECT_EQ(edit.tracks[0].to, pt(5, 0));
}

TEST(BoardHandRoute, PointerOnFiveHundredParts) {
    bench::CheckBoard model;
    Check rules;
    rules.follow(model.design);
    const auto result = bench::handStroke(model, rules);
    EXPECT_EQ(result.first, 500);
    EXPECT_GT(result.second, 0);
}
} // namespace
} // namespace bl::board
