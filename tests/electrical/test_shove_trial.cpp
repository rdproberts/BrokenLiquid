#include "spikes/shove/Verify.h"

#include <gtest/gtest.h>

namespace bl::shove {
namespace {

TEST(BoardShove, OutAndBack) {
    const auto tips = motion();
    for (const auto scene : scenes) {
        SCOPED_TRACE(name(scene));
        const auto board = fixture(scene);
        const Stroke stroke(board);
        const auto frames = sweep(stroke, tips);
        EXPECT_TRUE(checked(scene, board, tips, frames));
        EXPECT_EQ(stroke.saved().tracks, board);
        EXPECT_TRUE(stroke.saved().drawing.empty());
    }
}

TEST(BoardShove, FirstContactAndRollback) {
    Stroke stroke(fixture(Scene::Eight));
    const auto saved = stroke.saved();
    EXPECT_EQ(stroke.preview({1'600'000, 0}).tracks, saved.tracks);
    const auto one = stroke.preview({1'600'001, 0});
    EXPECT_EQ(one.tracks[0].spine, 2'000'001);
    EXPECT_EQ(one.tracks[1], saved.tracks[1]);
    const Point tip{9 * mm, 0};
    const auto shortChain = stroke.preview(tip, 7);
    EXPECT_EQ(shortChain.stop, Stop::Depth);
    EXPECT_EQ(shortChain.tracks, saved.tracks);
    const auto full = stroke.preview(tip, 8);
    EXPECT_EQ(full.stop, Stop::None);
    EXPECT_NE(full.tracks.back(), saved.tracks.back());
    EXPECT_EQ(stroke.saved(), saved);
    EXPECT_TRUE(stroke.click(tip));
    EXPECT_EQ(stroke.saved(), full);
}

TEST(BoardShove, IndependentCheckFindsFaults) {
    const auto board = fixture(Scene::Eight);
    const Stroke stroke(board);
    const Point tip{mm, 0};
    auto frame = stroke.preview(tip);
    ASSERT_TRUE(verify(board, tip, frame).empty());
    frame.tracks[2].via->x++;
    EXPECT_EQ(verify(board, tip, frame), "disconnected via");
    frame = stroke.preview(tip);
    frame.tracks[0].path.front().y++;
    EXPECT_EQ(verify(board, tip, frame), "lost an endpoint");
    frame = stroke.preview(tip);
    frame.drawing.back().x = 5 * mm;
    EXPECT_FALSE(verify(board, frame.drawing.back(), frame).empty());
    EXPECT_FALSE(verify(board, {}, stroke.preview({5 * mm, 0})).empty());
    EXPECT_FALSE(separate({{-mm, -mm}, {mm, mm}, wire}, {{-mm, mm}, {mm, -mm}, wire}));
}

} // namespace
} // namespace bl::shove
