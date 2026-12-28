#include "board/DisplayList.h"
#include "spikes/board_view/Model.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>
#include <stdexcept>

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
    EXPECT_FLOAT_EQ(arc.sweep, -std::numbers::pi_v<float>);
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
    const auto pad = Instance::disc({}, 1'000'000);
    for (size_t i = 0; i < 20; ++i) EXPECT_EQ(list.add(pad), i);
    const std::vector<Upload> full{{0, 20}};
    EXPECT_EQ(list.takeChanges(), full);
    EXPECT_TRUE(list.takeChanges().empty());
    list.replace(2, Instance::line({}, {55, 10}, 1));
    EXPECT_EQ(list.takeChanges(), (std::vector<Upload>{{2, 1}}));
    for (auto i : {9, 10, 11, 4, 9}) list.replace(i, pad);
    list.add(pad);
    EXPECT_EQ(list.takeChanges(), (std::vector<Upload>{{4, 1}, {9, 3}, {20, 1}}));
    EXPECT_EQ(list.takeChanges(true), (std::vector<Upload>{{0, 21}}));
    EXPECT_THROW(list.replace(21, pad), std::out_of_range);
}

TEST(BoardView, TrialScene) {
    auto layers = view_trial::model();
    ASSERT_TRUE(view_trial::valid(layers));
    layers.at(view_trial::bottom).replace(0, Instance::line({}, {2'000'000, 0}, 40'000));
    EXPECT_TRUE(layers.at(view_trial::top).takeChanges().empty());
    EXPECT_EQ(layers.at(view_trial::bottom).takeChanges(), (std::vector<Upload>{{0, 1}}));
}

} // namespace
} // namespace bl::board
