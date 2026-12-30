// Changing the boundary of a copper area: corners, arcs, steps, copies on other layers, and its rows in the table of properties.

#include "bench/CopperBoard.h"
#include "board/AreaEdit.h"
#include "board/BoardDocument.h"
#include "board/CopperFill.h"
#include "board/LayoutEdit.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <random>

namespace bl::board {
namespace {

constexpr Length mm = planar::kPerMm;

Point at(double x, double y) { return {planar::fromMm(x), planar::fromMm(y)}; }
double sizeOf(const Contour& c) { return areaOf(c).area() * 1e-12; } // square mm
double lengthOf(Point way) { return std::hypot(static_cast<double>(way.x), static_cast<double>(way.y)); }

// A star round the origin, some of its sides bent outwards or inwards.
Contour randomContour(std::mt19937& random) {
    const int count = std::uniform_int_distribution(3, 9)(random);
    std::uniform_real_distribution<double> radius(10.0, 30.0), part(0.0, 1.0);
    Contour c;
    for (int i = 0; i < count; ++i) {
        const double angle = 2 * std::numbers::pi * i / count, r = radius(random);
        c << at(r * std::cos(angle), r * std::sin(angle));
    }
    for (int i = 0; i < count; ++i) {
        if (part(random) < 0.4) {
            const Point a = c[i], b = c[(i + 1) % count];
            const double k = 1.0 + 0.2 * (part(random) - 0.4);
            c.bends.insert(i, {std::llround(k * static_cast<double>(a.x + b.x) / 2), std::llround(k * static_cast<double>(a.y + b.y) / 2)});
        }
    }
    return c;
}

TEST(BoardAreaEdit, ANewCornerLeavesTheAreaAsItIs) {
    std::mt19937 random(31);
    for (int run = 0; run < 300; ++run) {
        const Contour c = randomContour(random);
        ASSERT_EQ(whyNot(c), QString());
        const int side = std::uniform_int_distribution(0, static_cast<int>(c.size()) - 1)(random);
        std::uniform_real_distribution<double> place(-30.0, 30.0);
        const Point near = at(place(random), place(random));
        const Contour more = withNewCorner(c, side, near);
        ASSERT_EQ(more.size(), c.size() + 1);
        // Everything else is where it was, and arcs belong to the sides they belonged to.
        for (int i = 0; i < c.size(); ++i) {
            EXPECT_EQ(more[i <= side ? i : i + 1], c[i]);
            if (i != side) EXPECT_EQ(more.bends.value(i < side ? i : i + 1), c.bends.value(i));
        }
        EXPECT_NEAR(sizeOf(more), sizeOf(c), 0.02) << run;
        // The new corner is as near as the side goes, as a slow walk along it finds it. Beside the end of an arc it is the
        // next point of its polygon, as there cannot be two corners at one place.
        const auto way = along(Track{.from = c[side], .to = c[(side + 1) % c.size()],
                                     .over = c.bends.contains(side) ? std::optional(c.bends[side]) : std::nullopt});
        double best = 1e300;
        for (std::size_t i = 1; i < way.size(); ++i) {
            for (int k = 0; k <= 2000; ++k) {
                const Point p{way[i - 1].x + (way[i].x - way[i - 1].x) * k / 2000, way[i - 1].y + (way[i].y - way[i - 1].y) * k / 2000};
                best = std::min(best, lengthOf(p - near));
            }
            if (way.size() > 200) break; // enough of them are tried
        }
        if (way.size() <= 200) {
            EXPECT_NEAR(nearestOn(c, side, near).distance, best, 20'000.0);
            const bool atEnd = way.size() > 2 && best > std::min(lengthOf(way.front() - near), lengthOf(way.back() - near)) - 1.0;
            const Point next = lengthOf(way.front() - near) < lengthOf(way.back() - near) ? way[1] : way[way.size() - 2];
            EXPECT_NEAR(lengthOf(more[side + 1] - near), atEnd ? lengthOf(next - near) : best, 20'000.0);
        }
        // Taken away again, a straight side is as before.
        if (!c.bends.contains(side)) {
            EXPECT_EQ(withoutCorner(more, side + 1), c);
        }
    }
}

TEST(BoardAreaEdit, ArcsGoAlongWithTheirCorners) {
    std::mt19937 random(32);
    for (int run = 0; run < 200; ++run) {
        const Contour c = randomContour(random);
        const int corner = std::uniform_int_distribution(0, static_cast<int>(c.size()) - 1)(random);
        const Contour moved = withCornerAt(c, corner, c[corner] + at(3, -2));
        EXPECT_EQ(moved[corner], c[corner] + at(3, -2));
        EXPECT_EQ(moved.bends.keys(), c.bends.keys());
        for (const auto& [side, over] : c.bends.asKeyValueRange()) {
            const int end = (side + 1) % static_cast<int>(c.size());
            if (side != corner && end != corner) {
                EXPECT_EQ(moved.bends[side], over);
                continue;
            }
            // The point on the way sees both ends of the side under the same angle, so the arc turns as far as it did.
            const auto seen = [&](const Contour& of, Point from) {
                const Point a = of[side] - from, b = of[end] - from;
                return std::atan2(static_cast<double>(a.x) * static_cast<double>(b.y) - static_cast<double>(a.y) * static_cast<double>(b.x),
                                  static_cast<double>(a.x) * static_cast<double>(b.x) + static_cast<double>(a.y) * static_cast<double>(b.y));
            };
            EXPECT_NEAR(std::remainder(seen(moved, moved.bends[side]) - seen(c, over), 2 * std::numbers::pi), 0.0, 1e-5);
        }
        const Contour back = withCornerAt(moved, corner, c[corner]);
        for (const auto& [side, over] : c.bends.asKeyValueRange()) EXPECT_LE(lengthOf(back.bends[side] - over), 3.0);
    }
}

TEST(BoardAreaEdit, CornersArcsAndWhatCannotBe) {
    const Contour square{at(0, 0), at(10, 0), at(10, 10), at(0, 10)};
    EXPECT_EQ(middleOf(square, 3), at(0, 5));
    const Contour round = withArc(square, 0, at(5, -5), 1000);
    EXPECT_NEAR(sizeOf(round), 100 + std::numbers::pi * 12.5, 0.02);
    EXPECT_EQ(withArc(round, 0, at(4, 0.0005), 1000), square) << "straight again";
    EXPECT_EQ(withoutCorner(round, 1).bends.size(), 0) << "the arc went with its end";
    EXPECT_EQ(withoutCorner(round, 2).bends.keys(), QList<int>{0});
    EXPECT_EQ(withoutCorner(withArc(square, 2, at(5, 13), 1000), 0).bends.keys(), QList<int>{1}) << "sides are counted anew";
    EXPECT_FALSE(whyNot({at(0, 0), at(1, 0)}).isEmpty());
    EXPECT_FALSE(whyNot({at(0, 0), at(1, 0), at(2, 0)}).isEmpty());
    EXPECT_FALSE(whyNot({at(0, 0), at(900, 0), at(0, 5)}).isEmpty());
    Contour half{at(0, 0), at(10, 0)};
    half.bends.insert(0, at(5, -5));
    EXPECT_EQ(whyNot(half), QString());

    EXPECT_EQ(inSteps(at(1, 1), at(8, 2)), at(8, 1));
    EXPECT_EQ(inSteps(at(1, 1), at(2, -7)), at(1, -7));
    EXPECT_EQ(inSteps(at(1, 1), at(-4, 5)), at(-4, 6));
}

TEST(BoardAreaEdit, CopiesOnOtherLayers) {
    bench::CopperBoard board;
    Design& d = board.design;
    const CopperArea original = *d.layout.areas.find(board.piece);
    const qsizetype before = d.layout.areas.size();
    const Layer inner{LayerKind::Copper, false, 1}, bottom{LayerKind::Copper, true};
    const QList<QUuid> made = copyArea(d, board.piece, {original.layer, inner, bottom});
    ASSERT_EQ(made.size(), 2) << "none on the layer it is on";
    EXPECT_EQ(d.layout.areas.size(), before + 2);
    for (const QUuid& id : made) {
        CopperArea copy = *d.layout.areas.find(id);
        EXPECT_TRUE(copy.layer == inner || copy.layer == bottom);
        copy.id = original.id, copy.layer = original.layer;
        EXPECT_EQ(copy, original);
    }
    EXPECT_TRUE(copyArea(d, board.piece, {inner, bottom}).isEmpty()) << "they have it already";
    EXPECT_EQ(nameOf(d, original), "+3V3 on Top copper");
}

TEST(BoardAreaEdit, ItsRowsInTheTable) {
    bench::CopperBoard board;
    BoardDocument document("Test", board.design);
    const auto row = [&](const QSet<QUuid>& ids, const char* key) {
        for (const Property& p : propertiesOf(document.design(), ids)) {
            if (p.key == QLatin1String(key)) return p;
        }
        return Property();
    };
    const auto set = [&](const char* key, const QVariant& value) {
        QString why;
        document.transact("Change", [&](Design& d) { return setProperty(d, {board.piece}, key, value, &why); });
        return why;
    };
    const auto now = [&] { return *document.design().layout.areas.find(board.piece); };
    const Property net = row({board.piece}, "net");
    EXPECT_EQ(net.kind, Property::Kind::Choice);
    EXPECT_FALSE(net.fixed);
    EXPECT_EQ(net.value.toString(), board.supply.toString());
    EXPECT_EQ(set("net", board.ground.toString()), QString());
    EXPECT_EQ(now().net, board.ground);
    document.undo();
    EXPECT_EQ(now().net, board.supply);
    EXPECT_EQ(set("net", QString()), QString());
    EXPECT_TRUE(now().net.isNull());
    document.undo();

    for (const auto& [key, value] : {std::pair("pads", "solid"), {"holes", "none"}, {"vias", "spokes"}, {"islands", "keep"}}) {
        EXPECT_EQ(set(key, QString(value)), QString());
        EXPECT_EQ(row({board.piece}, key).value.toString(), value);
    }
    EXPECT_EQ(now().smallestIsland, kEveryIsland);
    EXPECT_EQ(set("islands", "large"), QString());
    EXPECT_EQ(set("smallestIsland", QVariant::fromValue<qint64>(2 * mm)), QString());
    EXPECT_EQ(now().smallestIsland, 2 * mm);
    EXPECT_EQ(set("order", 5), QString());
    EXPECT_FALSE(set("spokes", 0).isEmpty());
    EXPECT_FALSE(set("fewestSpokes", 9).isEmpty());
    EXPECT_FALSE(set("narrowest", QVariant::fromValue<qint64>(0)).isEmpty());
    EXPECT_EQ(now().spokes, 4);
    EXPECT_FALSE(row({board.piece}, "fromEdge").value.isValid()) << "it has an outline of its own";
    // Together with a via the net is only told.
    const Property both = row({board.piece, board.via}, "net");
    EXPECT_TRUE(both.fixed);
    EXPECT_EQ(both.kind, Property::Kind::Text);
}

} // namespace
} // namespace bl::board
