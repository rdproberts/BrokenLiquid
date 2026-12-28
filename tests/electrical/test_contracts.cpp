// What the electrical and board libraries share: lengths, layers and kinds of pin.

#include "board/Layer.h"
#include "electrical/PinKind.h"
#include "planar/Point.h"

#include <gtest/gtest.h>

#include <set>

using namespace bl;

TEST(PlanarPoint, IsExactToTheNanometre) {
    EXPECT_EQ(planar::fromMm(0.1) * 10, planar::fromMm(1.0));
    EXPECT_EQ(planar::fromMm(25.4), 25'400'000);
    EXPECT_EQ(planar::fromMm(-0.0000015), -2);
    EXPECT_DOUBLE_EQ(planar::toMm(planar::fromMm(123.456789)), 123.456789);
    EXPECT_EQ((planar::Point{3, 4} - planar::Point{1, 6}), (planar::Point{2, -2}));
}

TEST(ElectricalPinKind, KeysAreReadBack) {
    std::set<std::string_view> keys;
    for (int i = 0; i < electrical::kPinKinds; ++i) {
        const auto kind = static_cast<electrical::PinKind>(i);
        keys.insert(electrical::keyOf(kind));
        EXPECT_EQ(electrical::pinKind(electrical::keyOf(kind)), kind);
    }
    EXPECT_EQ(keys.size(), size_t(electrical::kPinKinds));
    EXPECT_FALSE(electrical::pinKind("Input"));
}

TEST(BoardLayer, KeysAreReadBack) {
    using enum board::LayerKind;
    for (const auto kind : {Copper, Mask, Paste, Silkscreen, Courtyard, Notes})
        for (const bool bottom : {false, true}) {
            const board::Layer layer{kind, bottom};
            EXPECT_EQ(board::layer(board::keyOf(layer)), layer) << board::keyOf(layer);
        }
    EXPECT_EQ(board::keyOf({Copper, true}), "bottom-copper");
    EXPECT_EQ(board::layer("inner-2"), (board::Layer{Copper, false, 2}));
    EXPECT_EQ(board::layer("outline"), board::Layer{Outline});
    for (const auto* wrong : {"", "copper", "top-", "top-outline", "inner-0", "inner-7", "inner-2x", "inner-"})
        EXPECT_FALSE(board::layer(wrong)) << wrong;
}

TEST(BoardLayer, TurnsOver) {
    using enum board::LayerKind;
    EXPECT_EQ(board::flipped({Mask}, 4), (board::Layer{Mask, true}));
    EXPECT_EQ(board::flipped({Copper, false, 1}, 4), (board::Layer{Copper, false, 2}));
    EXPECT_EQ(board::flipped({Outline}, 4), board::Layer{Outline});
    for (int inner = 1; inner <= 6; ++inner)
        EXPECT_EQ(board::flipped(board::flipped({Copper, false, inner}, 8), 8), (board::Layer{Copper, false, inner}));
}
