#include "ui/CommandBarLayout.h"

#include <gtest/gtest.h>

namespace bl::ui {
namespace {

TEST(CommandBar, ExactFitDoesNotReserveMore) {
    const std::vector<CommandItem> items{{54}, {78}, {65}};
    const auto exact = fitCommands(items, 201, 2, 54);
    EXPECT_FALSE(exact.more);
    EXPECT_EQ(exact.visible, (std::vector<bool>{true, true, true}));
    const auto narrow = fitCommands(items, 200, 2, 54);
    EXPECT_TRUE(narrow.more);
    EXPECT_EQ(narrow.visible, (std::vector<bool>{true, true, false}));
}

TEST(CommandBar, KeepsCommonToolsAndOneSeparatorAcrossHiddenGroups) {
    const std::vector<CommandItem> items{{60, false, true}, {5, true}, {80}, {5, true}, {70, false, true}};
    const auto narrow = fitCommands(items, 195, 2, 54);
    EXPECT_TRUE(narrow.more);
    EXPECT_EQ(narrow.visible, (std::vector<bool>{true, false, false, true, true}));
    const auto smaller = fitCommands(items, 194, 2, 54);
    EXPECT_EQ(smaller.visible, (std::vector<bool>{true, false, false, false, false}));
}

TEST(CommandBar, LongLabelsMoveWholeAndReturnWhenThereIsRoom) {
    const std::vector<CommandItem> items{{150}, {5, true}, {60}};
    const auto small = fitCommands(items, 120, 2, 54);
    EXPECT_TRUE(small.more);
    EXPECT_EQ(small.visible, (std::vector<bool>{false, false, false}));
    const auto wide = fitCommands(items, 220, 2, 54);
    EXPECT_FALSE(wide.more);
    EXPECT_EQ(wide.visible, (std::vector<bool>{true, true, true}));
}

} // namespace
} // namespace bl::ui
