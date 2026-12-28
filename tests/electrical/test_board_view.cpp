#include "board/ScenePicture.h"
#include "spikes/board_view/Model.h"

#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <numbers>
#include <random>
#include <stdexcept>
#include <tuple>

namespace bl::board {
namespace {

TEST(BoardView, PackedInstances) {
    const planar::Point p{998'000'010, -1'500'000};
    const auto line = Instance::line(p, p + planar::Point{5, 1000}, 200'000);
    EXPECT_EQ(line.shape, Instance::Line);
    EXPECT_EQ(line.origin[0], 998);
    EXPECT_FLOAT_EQ(line.origin[2], 0.00001f);
    EXPECT_EQ(line.origin[1], -1);
    EXPECT_EQ(line.origin[3], -0.5f);
    EXPECT_FLOAT_EQ(line.extent[0], 0.000005f);
    EXPECT_FLOAT_EQ(line.radius, 0.1f);
    const auto arc = Instance::arc({}, {1'000'000, 0}, -std::numbers::pi, 100'000);
    EXPECT_EQ(arc.shape, Instance::Arc);
    EXPECT_FLOAT_EQ(arc.turn, -std::numbers::pi_v<float>);
    EXPECT_EQ(arc.extent[0], 1);
    const auto box = Instance::box({}, {1'000'000, 2'000'000}, 250'000);
    EXPECT_EQ(box.extent[0], 0.5f);
    EXPECT_EQ(box.radius, 0.25f);
    EXPECT_THROW(Instance::box({}, {10, 20}, 6), std::invalid_argument);
    EXPECT_THROW(Instance::arc({}, {}, 1, 1), std::invalid_argument);
    EXPECT_THROW(Instance::line({}, p, -1), std::invalid_argument);
}

TEST(BoardView, TrianglesLeaveHolesOpen) {
    using Ring = std::vector<planar::Point>;
    const std::array contours{
        Ring{{0, 0}, {8'000'000, 0}, {8'000'000, 8'000'000}, {0, 8'000'000}},
        Ring{{4'000'000, 2'000'000}, {6'000'000, 4'000'000}, {4'000'000, 6'000'000}, {2'000'000, 4'000'000}}};
    DisplayList list;
    list.fill(contours);
    double sum = 0;
    int boundaries = 0;
    for (const auto& shape : list.items()) {
        if (shape.shape == Instance::Line) {
            ++boundaries;
            EXPECT_EQ(shape.radius, 0);
        } else {
            ASSERT_EQ(shape.shape, Instance::Triangle);
            const auto [x, y, u, v] = shape.extent;
            sum += (x * v - y * u) / 2;
        }
    }
    EXPECT_EQ(sum, 56);
    EXPECT_EQ(boundaries, 8);
}

// A copper area has thousands of corners at different heights. The number of triangles has to
// grow with the corners, not with corners times everything beside them.
TEST(BoardView, LargeAreasStaySmall) {
    std::vector<std::vector<planar::Point>> contours{
        {{0, 0}, {100'000'000, 0}, {100'000'000, 100'000'000}, {0, 100'000'000}}};
    double holes = 0;
    for (int i = 0; i < 1000; ++i) { // openings of 16 corners, none two at the same height
        const planar::Point centre{(3 * (i % 32) + 3) * planar::kPerMm, (3 * (i / 32) + 2) * planar::kPerMm + i * 97};
        auto& ring = contours.emplace_back();
        for (int k = 0; k < 16; ++k) {
            const double a = (2 * k + 0.3) * std::numbers::pi / 16;
            ring.push_back(centre + planar::Point{std::llround(900'000 * std::cos(a)), std::llround(900'000 * std::sin(a))});
        }
        for (size_t k = 0; k < ring.size(); ++k) {
            const auto a = ring[k] - centre, b = ring[(k + 1) % ring.size()] - centre;
            holes += (double(a.x) * b.y - double(a.y) * b.x) / 2e12;
        }
    }
    DisplayList list;
    list.fill(contours);
    size_t triangles = 0;
    double sum = 0;
    for (const auto& shape : list.items()) {
        if (shape.shape != Instance::Triangle) continue;
        ++triangles;
        const auto [x, y, u, v] = shape.extent;
        EXPECT_GE(x * v - y * u, 0);
        sum += (double(x) * v - double(y) * u) / 2;
    }
    EXPECT_LT(triangles, 40'000u); // 16,004 corners; a row for each height would need some 500,000
    EXPECT_NEAR(sum, 10'000 - holes, 0.01);
}

TEST(BoardView, UploadOnlyEditedRanges) {
    DisplayList list;
    Seen card, late;
    const auto pad = Instance::disc({}, 1'000'000);
    for (size_t i = 0; i < 20; ++i) EXPECT_EQ(list.add(pad), i);
    const std::vector<Upload> full{{0, 20}};
    EXPECT_EQ(list.changedItems(card), full);
    EXPECT_TRUE(list.changedItems(card).empty());
    list.replace(2, Instance::line({}, {55, 10}, 1));
    EXPECT_EQ(list.changedItems(card), (std::vector<Upload>{{2, 1}}));
    for (auto i : {9, 10, 11, 4, 9}) list.replace(i, pad);
    list.add(pad);
    EXPECT_EQ(list.changedItems(card), (std::vector<Upload>{{4, 1}, {9, 3}, {20, 1}}));
    EXPECT_EQ(list.changedItems(late), (std::vector<Upload>{{0, 21}})); // a second view has its own copy
    EXPECT_THROW(list.replace(21, pad), std::out_of_range);

    Seen marks;
    EXPECT_EQ(list.changedMarks(marks), (std::vector<Upload>{{0, 21}}));
    list.mark(5, Lit);
    list.mark(6, 0); // as it was
    EXPECT_EQ(list.changedMarks(marks), (std::vector<Upload>{{5, 1}}));
    EXPECT_TRUE(list.changedItems(card).empty()); // the shapes stay where they are
    list.clear();
    EXPECT_TRUE(list.changedItems(card).empty());
    list.add(pad);
    EXPECT_EQ(list.changedItems(card), (std::vector<Upload>{{0, 1}}));

    // A copy that was not asked for long gets everything, never something wrong.
    for (int i = 0; i < 5000; ++i) list.add(pad);
    list.changedItems(card);
    late = card;
    for (int i = 0; i < 200'000; ++i) list.replace(static_cast<size_t>(i % 7), pad);
    EXPECT_EQ(list.changedItems(late), (std::vector<Upload>{{0, 5001}}));
    for (size_t i = 0; i < 5000; i += 2) list.replace(i, pad);
    EXPECT_EQ(list.changedItems(late), (std::vector<Upload>{{0, 4999}})); // one call instead of 2,500
}

TEST(BoardView, TrialScene) {
    Scene scene;
    view_trial::fill(scene);
    ASSERT_TRUE(view_trial::valid(scene));
    view_trial::Follower card;
    EXPECT_EQ(card.follow(scene), view_trial::count * (sizeof(Instance) + sizeof(float)));
    EXPECT_EQ(card.follow(scene), 0u);
    for (int step = 1; step < 20; ++step) { // as board.view-change
        view_trial::change(scene, step);
        const size_t sent = card.follow(scene);
        EXPECT_GE(sent, sizeof(Instance) + 400 * sizeof(float));
        EXPECT_LE(sent, sizeof(Instance) + 800 * sizeof(float));
    }
    const auto order = view_trial::look().frontToBack();
    for (int i = 0; i < 1000; ++i) { // as board.view-pick
        const auto found = scene.at(view_trial::padAt(i * 49), 50'000, order);
        ASSERT_FALSE(found.empty());
        EXPECT_EQ(scene.shape(found.front()).id, scene.shape(2 * i * 49).id);
    }
}

// --- scenes -------------------------------------------------------------------------------------------

using Random = std::mt19937_64;

QUuid idOf(int number) { return QUuid(static_cast<uint>(number) + 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0); }

Point pointOf(Random& random, Length within) {
    std::uniform_int_distribution<Length> length(-within, within);
    return {length(random), length(random)};
}

Figure figureOf(Random& random, Point at) {
    const auto length = [&](Length low, Length high) { return std::uniform_int_distribution<Length>(low, high)(random); };
    const double angle = std::uniform_real_distribution<double>(-7.0, 7.0)(random);
    switch (length(0, 9)) {
    case 0: return Bend{at, at + pointOf(random, 5'000'000) + Point{6'000'000, 0}, angle, length(0, 800'000)};
    case 1:
    case 2:
    case 3: {
        const Point size{length(100'000, 3'000'000), length(100'000, 3'000'000)};
        return Rounded{at, size, length(0, std::min(size.x, size.y) / 2), angle};
    }
    case 4: {
        Filled area;
        for (const double r : {8e6, 3e6}) {
            auto& ring = area.rings.emplace_back();
            for (int i = 0; i < 9; ++i) {
                const double a = i * std::numbers::pi / 4.5, out = r * std::uniform_real_distribution<double>(0.6, 1.0)(random);
                ring.push_back(at + Point{std::llround(out * std::cos(a)), std::llround(out * std::sin(a))});
            }
        }
        return area;
    }
    case 5: return Stroke{at, at, length(0, 2'000'000)};
    default: return Stroke{at, at + pointOf(random, 6'000'000), length(0, 1'000'000)};
    }
}

// The figure as an area of the exact geometry, for a second opinion about distances.
planar::Area areaOf(const Figure& figure) {
    if (const auto* s = std::get_if<Stroke>(&figure)) {
        return planar::Area::track(s->from, s->to, s->width / 2);
    }
    if (const auto* f = std::get_if<Filled>(&figure)) {
        return planar::Area::clean(f->rings);
    }
    if (const auto* r = std::get_if<Rounded>(&figure)) {
        auto rings = planar::Area::rectangle(Point{} - Point{r->size.x / 2, r->size.y / 2}, {r->size.x / 2, r->size.y / 2}, r->corner).rings();
        for (auto& ring : rings) {
            for (Point& p : ring) {
                const double x = static_cast<double>(p.x), y = static_cast<double>(p.y), c = std::cos(r->angle), s = std::sin(r->angle);
                p = r->centre + Point{std::llround(x * c - y * s), std::llround(x * s + y * c)};
            }
        }
        return planar::Area::clean(rings);
    }
    const auto& b = std::get<Bend>(figure); // short straight pieces, 0.2 micrometres off at most
    std::vector<planar::Area> pieces;
    const double x = static_cast<double>(b.start.x - b.centre.x), y = static_cast<double>(b.start.y - b.centre.y), sweep = std::clamp(b.sweep, -2 * std::numbers::pi, 2 * std::numbers::pi);
    const auto at = [&](int i) {
        const double a = sweep * i / 1000;
        return b.centre + Point{std::llround(x * std::cos(a) - y * std::sin(a)), std::llround(x * std::sin(a) + y * std::cos(a))};
    };
    for (int i = 0; i < 1000; ++i) {
        pieces.push_back(planar::Area::track(at(i), at(i + 1), b.width / 2));
    }
    return planar::Area::join(pieces);
}

TEST(BoardView, DistancesAndBoundsOfShapes) {
    Random random(5);
    std::array<int, 4> seen{};
    int under = 0;
    for (int i = 0; i < 400; ++i) {
        const Figure figure = figureOf(random, pointOf(random, 300'000'000));
        if (std::holds_alternative<Bend>(figure) && seen[1] > 12) continue; // slow to work out the other way
        ++seen[figure.index()];
        const planar::Area area = areaOf(figure);
        if (area.empty()) continue; // no width
        const Bounds box = boundsOf(figure), exact = area.bounds();
        // The other way has straight pieces in place of round ones, up to half a micrometre inside them.
        const Length off = std::holds_alternative<Filled>(figure) ? 0 : 700;
        for (const Length more : {exact.low.x - box.low.x, exact.low.y - box.low.y, box.high.x - exact.high.x, box.high.y - exact.high.y}) {
            EXPECT_GE(more, -2) << figure.index();
            EXPECT_LE(more, off) << figure.index();
        }
        for (int k = 0; k < 20; ++k) {
            const Point at = exact.low + Point{std::uniform_int_distribution<Length>(0, exact.high.x - exact.low.x)(random), std::uniform_int_distribution<Length>(0, exact.high.y - exact.low.y)(random)};
            const double made = distanceTo(figure, at);
            if (area.contains(at)) {
                EXPECT_LE(made, 1500) << figure.index();
                ++under;
            } else {
                EXPECT_NEAR(made, area.distance(planar::Area::circle(at, 1000)) + 1000, 1500) << figure.index();
            }
        }
    }
    for (const int count : seen) EXPECT_GT(count, 10);
    EXPECT_GT(under, 1000);
}

TEST(BoardView, LayersInTheirOrder) {
    Scene scene;
    Look look;
    look.layers = {{9, Qt::black, 1.0, true, LayerLook::Place::Above}, {1, Qt::red}, {2, Qt::green, 0.8}, {3, Qt::blue, 1.0, false}, {4, Qt::cyan}, {0, Qt::gray, 1.0, true, LayerLook::Place::Below}};
    EXPECT_EQ(look.frontToBack(), (std::vector<int>{9, 1, 2, 4, 0}));
    look.fromBelow = true;
    EXPECT_EQ(look.frontToBack(), (std::vector<int>{9, 4, 2, 1, 0}));
    look.active = 2;
    look.others = 0.5;
    EXPECT_EQ(look.frontToBack(), (std::vector<int>{9, 2, 4, 1, 0}));
    const auto order = scene.backToFront(look);
    ASSERT_EQ(order.size(), 5u);
    const std::array expected{std::pair(0, 1.0), std::pair(1, 0.5), std::pair(4, 0.5), std::pair(2, 0.8), std::pair(9, 1.0)};
    for (size_t i = 0; i < 5; ++i) {
        EXPECT_EQ(order[i].layer, expected[i].first);
        EXPECT_NEAR(order[i].opacity, expected[i].second, 1e-4);
    }
    look.unlit = 0.1;
    scene.mark(Lit, {idOf(1)});
    EXPECT_NEAR(scene.backToFront(look)[3].opacity, 0.08, 1e-4);
    look.active = 3; // not to be seen: stays away
    EXPECT_EQ(look.frontToBack(), (std::vector<int>{9, 4, 2, 1, 0}));

    // Under the pointer: by layer, then the smallest; what is only near comes last, whatever its layer.
    const auto disc = [&](int id, int layer, Point at, Length width) { return scene.add({idOf(id), {}, layer, Stroke{at, at, width}}); };
    look = {};
    look.layers = {{1, Qt::red}, {2, Qt::green}};
    disc(1, 2, {}, 1'000'000);
    disc(2, 1, {}, 4'000'000);
    disc(3, 1, {}, 2'000'000);
    const int beside = disc(4, 1, {3'000'000, 0}, 200'000);
    scene.add({{}, {}, 1, Stroke{{}, {}, 100'000}}); // of nothing: never picked
    const auto ids = [&](Point at, Length reach) {
        std::vector<int> out;
        for (const int n : scene.at(at, reach, look.frontToBack())) out.push_back(static_cast<int>(scene.shape(n).id.data1) - 1);
        return out;
    };
    EXPECT_EQ(ids({}, 100'000), (std::vector<int>{3, 2, 1}));
    EXPECT_EQ(ids({}, 3'000'000), (std::vector<int>{3, 2, 1, 4}));
    look.fromBelow = true;
    EXPECT_EQ(ids({}, 100'000), (std::vector<int>{1, 3, 2}));
    look.layers[0].visible = false;
    EXPECT_EQ(ids({}, 3'000'000), std::vector<int>{1});
    EXPECT_EQ(scene.at({3'150'000, 0}, 100'000, std::vector{1}), std::vector<int>{beside});
}

TEST(BoardView, PickingAsASlowSearchFindsIt) {
    Random random(11);
    Scene scene;
    constexpr int kShapes = 100'000;
    for (int i = 0; i < kShapes; ++i) { // on 400 x 400 mm; three in a row are one part
        scene.add({idOf(i / 3), idOf(1'000'000 + i % 500), static_cast<int>(i % 5), figureOf(random, pointOf(random, 200'000'000))});
    }
    ASSERT_EQ(scene.size(), static_cast<size_t>(kShapes));
    const std::vector<int> order{3, 0, 4}; // the others cannot be seen
    const auto check = [&] {
        int found = 0;
        for (int q = 0; q < 25; ++q) {
            const Point at = pointOf(random, 200'000'000);
            const Length reach = q % 3 * 400'000;
            std::vector<std::tuple<bool, double, double, int>> slow;
            for (int n = 0; n < kShapes; ++n) {
                const auto layer = std::ranges::find(order, scene.shape(n).layer);
                const double far = distanceTo(scene.shape(n).figure, at);
                if (layer != order.end() && far <= static_cast<double>(reach)) {
                    slow.emplace_back(far > 0.0, far > 0.0 ? far : static_cast<double>(layer - order.begin()), 0.0, n);
                }
            }
            const auto quick = scene.at(at, reach, order);
            ASSERT_EQ(quick.size(), slow.size());
            found += static_cast<int>(quick.size());
            std::ranges::sort(slow);
            for (size_t i = 0; i < quick.size(); ++i) { // those of one layer come by their size
                const double far = distanceTo(scene.shape(quick[i]).figure, at);
                ASSERT_EQ(far > 0.0, std::get<0>(slow[i]));
                ASSERT_EQ(far > 0.0 ? far : static_cast<double>(std::ranges::find(order, scene.shape(quick[i]).layer) - order.begin()), std::get<1>(slow[i]));
            }
        }
        EXPECT_GT(found, 25);
        for (const Length half : {4'000'000, 30'000'000, 150'000'000}) {
            const Point middle = pointOf(random, 50'000'000);
            const Bounds box{middle - Point{half, half}, middle + Point{half, half}};
            std::map<QUuid, std::pair<int, int>> parts; // seen, and of these inside
            for (int n = 0; n < kShapes; ++n) {
                if (std::ranges::find(order, scene.shape(n).layer) != order.end()) {
                    const Bounds own = boundsOf(scene.shape(n).figure);
                    auto& [all, in] = parts[scene.shape(n).id];
                    ++all;
                    in += box.contains(own.low) && box.contains(own.high);
                }
            }
            QSet<QUuid> slow;
            for (const auto& [id, count] : parts) {
                if (count.first == count.second) slow.insert(id);
            }
            const auto quick = scene.inside(box, order);
            EXPECT_EQ(QSet<QUuid>(quick.begin(), quick.end()), slow);
            EXPECT_EQ(static_cast<qsizetype>(quick.size()), slow.size());
        }
    };
    check();
    for (int i = 0; i < 20'000; ++i) { // the index follows
        const int n = static_cast<int>(random() % kShapes);
        auto shape = scene.shape(n);
        shape.figure = figureOf(random, pointOf(random, 200'000'000));
        shape.layer = static_cast<int>(random() % 5);
        scene.replace(n, shape);
    }
    check();
}

// What the card holds after many edits: every shape once, with its marks, and nothing else.
TEST(BoardView, TheListsFollowTheShapes) {
    Random random(3);
    Scene scene;
    std::map<int, Shape> model;
    struct Copy {
        std::vector<Instance> items;
        std::vector<float> marks;
        Seen items_, marks_;
    };
    std::map<int, Copy> card;
    const auto same = [](const Instance& a, const Instance& b) {
        return a.origin == b.origin && a.extent == b.extent && a.shape == b.shape && a.radius == b.radius && a.turn == b.turn;
    };
    const auto key = [](const Instance& i) { return std::tuple(i.shape, i.origin, i.extent, i.radius, i.turn); };
    size_t largest = 0;
    for (int step = 0; step < 6000; ++step) {
        const int kind = static_cast<int>(random() % 10);
        // It grows to some 1,500 shapes and then shrinks.
        if (kind < (step < 3000 ? 6 : 1) || model.empty()) {
            Shape shape{idOf(step % 700), idOf(5000 + step % 9), static_cast<int>(random() % 3), figureOf(random, pointOf(random, 100'000'000))};
            const int n = scene.add(shape);
            ASSERT_TRUE(model.emplace(n, shape).second);
        } else {
            auto it = model.lower_bound(static_cast<int>(random() % (static_cast<unsigned>(model.rbegin()->first) + 1)));
            if (kind < 8) {
                scene.remove(it->first);
                model.erase(it);
            } else {
                it->second.figure = figureOf(random, pointOf(random, 100'000'000));
                it->second.layer = static_cast<int>(random() % 3);
                scene.replace(it->first, it->second);
            }
        }
        if (step % 50 == 0) {
            scene.mark(Lit, step % 100 ? QSet<QUuid>{idOf(5000 + step % 9)} : QSet<QUuid>());
            scene.mark(Selected, {idOf(step % 700), idOf(5)});
        }
        if (step % 97 && step != 5999) continue;
        for (const auto& [layer, list] : scene.lists()) {
            Copy& copy = card[layer];
            copy.items.resize(list.items().size());
            copy.marks.resize(list.items().size());
            for (const auto [first, count] : list.changedItems(copy.items_)) {
                std::copy_n(list.items().begin() + static_cast<std::ptrdiff_t>(first), count, copy.items.begin() + static_cast<std::ptrdiff_t>(first));
            }
            for (const auto [first, count] : list.changedMarks(copy.marks_)) {
                std::copy_n(list.marks().begin() + static_cast<std::ptrdiff_t>(first), count, copy.marks.begin() + static_cast<std::ptrdiff_t>(first));
            }
            std::vector<std::pair<std::tuple<float, std::array<float, 4>, std::array<float, 4>, float, float>, float>> held, wanted;
            for (size_t i = 0; i < copy.items.size(); ++i) {
                if (!same(copy.items[i], Instance::nothing())) held.emplace_back(key(copy.items[i]), copy.marks[i]);
            }
            for (const auto& [n, shape] : model) {
                if (shape.layer != layer) continue;
                Scene one;
                one.add(shape);
                float marks = 0;
                const int m = scene.marksOf(n);
                marks = static_cast<float>(m);
                for (const Instance& i : one.lists().at(layer).items()) {
                    if (!same(i, Instance::nothing())) wanted.emplace_back(key(i), marks);
                }
            }
            std::ranges::sort(held);
            std::ranges::sort(wanted);
            ASSERT_EQ(held.size(), wanted.size()) << step;
            ASSERT_TRUE(held == wanted) << step;
            largest = std::max(largest, copy.items.size());
            if (copy.items.size() > 3000) {
                ASSERT_GT(3 * wanted.size() + 3072, copy.items.size()) << "mostly empty";
            }
        }
    }
    EXPECT_GT(largest, 3000u);
}

TEST(BoardView, WhatCannotBeShownIsRefused) {
    Scene scene;
    const int one = scene.add({idOf(1), {}, 0, Stroke{{}, {1'000'000, 0}, 200'000}});
    EXPECT_THROW(scene.add({idOf(2), {}, 0, Stroke{{}, {1'000'000, 0}, -5}}), std::invalid_argument);
    EXPECT_THROW(scene.add({idOf(2), {}, 0, Stroke{{}, {1'000'000'001, 0}, 5}}), std::invalid_argument);
    EXPECT_THROW(scene.add({idOf(2), {}, 0, Rounded{{}, {10, 10}, 6}}), std::invalid_argument);
    EXPECT_THROW(scene.add({idOf(2), {}, 0, Filled{}}), std::invalid_argument);
    EXPECT_THROW(scene.add({idOf(2), {}, 0, Bend{{}, {5, 5}, std::nan(""), 3}}), std::invalid_argument);
    EXPECT_THROW(scene.replace(one, {idOf(2), {}, 0, Rounded{{}, {10, 10}, 6}}), std::invalid_argument);
    EXPECT_EQ(scene.size(), 1u);
    EXPECT_FALSE(scene.contains(idOf(2)));
    EXPECT_EQ(scene.at({500'000, 0}, 0, std::vector{0}), std::vector<int>{one}); // as before
    EXPECT_EQ(scene.of(idOf(1)), std::vector<int>{one});
    scene.clear();
    EXPECT_EQ(scene.size(), 0u);
    EXPECT_TRUE(scene.bounds().empty());
    EXPECT_TRUE(scene.at({}, 1'000'000, std::vector{0}).empty());
}

TEST(BoardView, PaintedWithoutTheCard) {
    Scene scene;
    Look look;
    look.background = Qt::black;
    look.layers = {{1, QColor(255, 0, 0), 0.5}, {0, QColor(0, 0, 255)}};
    look.lit = QColor(255, 255, 255, 255);
    look.unlit = 0.5;
    const auto mm = [](double x, double y) { return Point{planar::fromMm(x), planar::fromMm(y)}; };
    scene.add({idOf(1), {}, 0, Rounded{mm(0, 0), mm(20, 20)}});
    scene.add({idOf(2), {}, 1, Stroke{mm(-5, 0), mm(5, 0), planar::fromMm(4)}});
    scene.add({idOf(3), {}, 1, Stroke{mm(0, -5), mm(0, 5), planar::fromMm(4)}}); // crosses it: no darker there
    scene.add({idOf(4), {}, 1, Filled{{{mm(12, 12), mm(18, 12), mm(18, 18), mm(12, 18)}, {mm(14, 14), mm(16, 14), mm(16, 16), mm(14, 16)}}}});
    const Camera camera{{0, 0}, 10};
    const QSize size(400, 400);
    const auto at = [&](const QImage& image, double x, double y) { return image.pixelColor(200 + qRound(10 * x), 200 - qRound(10 * y)); };
    const auto near = [](QColor c, int r, int g, int b) { return std::abs(c.red() - r) < 3 && std::abs(c.green() - g) < 3 && std::abs(c.blue() - b) < 3; };
    QImage image = pictureOf(scene, look, camera, size);
    EXPECT_TRUE(near(at(image, 8, 8), 0, 0, 255));
    EXPECT_TRUE(near(at(image, 4, 0), 128, 0, 128));
    EXPECT_TRUE(near(at(image, 0, 0), 128, 0, 128));
    EXPECT_TRUE(near(at(image, 13, 13), 128, 0, 0));
    EXPECT_TRUE(near(at(image, 15, 15), 0, 0, 0)); // the hole
    EXPECT_TRUE(near(at(image, 6.5, 0), 128, 0, 128)); // round ends
    EXPECT_TRUE(near(at(image, 7.5, 0), 0, 0, 255));
    scene.mark(Lit, {idOf(2)});
    image = pictureOf(scene, look, camera, size);
    EXPECT_TRUE(near(at(image, 4, 0), 255, 255, 255)); // opaque
    EXPECT_TRUE(near(at(image, 0, 4), 64, 0, 96));     // half of a half red over half blue
    scene.mark(Lit, {});
    look.fromBelow = true;
    image = pictureOf(scene, look, {{0, 0}, 10, true}, size);
    EXPECT_TRUE(near(at(image, -13, 13), 128, 0, 0)); // mirrored, and the other layer in front
    EXPECT_TRUE(near(at(image, 0, 0), 0, 0, 255));
}

} // namespace
} // namespace bl::board
