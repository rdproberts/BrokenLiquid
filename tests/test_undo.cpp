#include "core/UndoHistory.h"

#include <gtest/gtest.h>

using bl::UndoHistory;

TEST(UndoHistory, UndoRedoReturnTheRightStates) {
    UndoHistory<int> h;
    EXPECT_FALSE(h.canUndo());
    h.push("one", 0, 1);
    h.push("two", 1, 2);
    EXPECT_EQ(h.undoLabel(), "two");
    EXPECT_EQ(h.undo(), 1);
    EXPECT_EQ(h.redoLabel(), "two");
    EXPECT_EQ(h.undo(), 0);
    EXPECT_FALSE(h.canUndo());
    EXPECT_EQ(h.redo(), 1);
    EXPECT_EQ(h.redo(), 2);
    EXPECT_FALSE(h.canRedo());
}

TEST(UndoHistory, NewChangeDropsRedo) {
    UndoHistory<int> h;
    h.push("a", 0, 1);
    h.push("b", 1, 2);
    h.undo();
    h.push("c", 1, 5);
    EXPECT_FALSE(h.canRedo());
    EXPECT_EQ(h.undoLabel(), "c");
}

TEST(UndoHistory, TracksCleanState) {
    UndoHistory<int> h;
    EXPECT_TRUE(h.isClean());
    h.push("a", 0, 1);
    EXPECT_FALSE(h.isClean());
    h.setClean(); // saved after "a"
    EXPECT_TRUE(h.isClean());
    h.push("b", 1, 2);
    EXPECT_FALSE(h.isClean());
    h.undo();
    EXPECT_TRUE(h.isClean()); // back at the saved state
    h.undo();
    EXPECT_FALSE(h.isClean());
    h.redo();
    EXPECT_TRUE(h.isClean());
}

TEST(UndoHistory, CleanStateOnDiscardedBranchIsUnreachable) {
    UndoHistory<int> h;
    h.push("a", 0, 1);
    h.push("b", 1, 2);
    h.setClean(); // saved at 2
    h.undo();
    h.push("c", 1, 3); // the saved state can no longer be reached
    EXPECT_FALSE(h.isClean());
    h.undo();
    EXPECT_FALSE(h.isClean());
}

TEST(UndoHistory, RespectsLimit) {
    UndoHistory<int> h(3);
    for (int i = 0; i < 10; ++i) {
        h.push("step", i, i + 1);
    }
    EXPECT_EQ(h.undoCount(), 3u);
    EXPECT_EQ(h.undo(), 9);
    EXPECT_EQ(h.undo(), 8);
    EXPECT_EQ(h.undo(), 7);
    EXPECT_FALSE(h.canUndo());
}

TEST(UndoHistory, CompactsOldEntriesOnce) {
    UndoHistory<int> h(6);
    h.setCompaction(3, [](int& v) { v += 1000; });
    for (int i = 0; i < 10; ++i) {
        h.push("step", i, i + 1);
    }
    // Kept: steps 4..9; the three newest as they were, the older ones compacted once.
    EXPECT_EQ(h.undo(), 9);
    EXPECT_EQ(h.undo(), 8);
    EXPECT_EQ(h.undo(), 7);
    EXPECT_EQ(h.undo(), 1006);
    EXPECT_EQ(h.undo(), 1005);
    EXPECT_EQ(h.undo(), 1004);
    EXPECT_FALSE(h.canUndo());
    EXPECT_EQ(h.redo(), 1005);
    EXPECT_EQ(h.redo(), 1006);
    EXPECT_EQ(h.redo(), 1007);
    EXPECT_EQ(h.redo(), 8);
}

TEST(UndoHistory, JoinsWhatAScriptDid) {
    UndoHistory<int> h;
    h.push("before", 0, 1);
    const size_t mark = h.mark();
    h.push("a", 1, 2);
    h.push("b", 2, 3);
    h.push("c", 3, 4);
    h.undo();
    h.join(mark, "script");
    EXPECT_EQ(h.undoCount(), 2u);
    EXPECT_EQ(h.undoLabel(), "script");
    EXPECT_EQ(h.undo(), 1);
    EXPECT_EQ(h.redo(), 3);

    // Nothing done: nothing to join.
    h.join(h.mark(), "nothing");
    EXPECT_EQ(h.undoLabel(), "script");
    // Undone past where it began: the steps before stay as they are.
    const size_t later = h.mark();
    h.undo();
    h.join(later, "undone");
    EXPECT_EQ(h.undoLabel(), "before");
}

TEST(UndoHistory, JoinKeepsTrackOfTheSavedState) {
    UndoHistory<int> h;
    size_t mark = h.mark();
    h.push("a", 0, 1);
    h.push("b", 1, 2);
    h.setClean(); // the script saved at its end
    h.join(mark, "script");
    EXPECT_TRUE(h.isClean());
    h.undo();
    EXPECT_FALSE(h.isClean());
    h.redo();

    mark = h.mark();
    h.push("c", 2, 3);
    h.setClean(); // and half-way through
    h.push("d", 3, 4);
    h.join(mark, "script");
    EXPECT_FALSE(h.isClean());
    h.undo();
    EXPECT_FALSE(h.isClean());
}

TEST(UndoHistory, AScriptDoesNotPushTheStateBeforeItOverTheLimit) {
    UndoHistory<int> h(5);
    h.push("first", 0, 1);
    const size_t mark = h.mark();
    for (int i = 1; i <= 20; ++i) {
        h.push("step", i, i + 1);
    }
    h.join(mark, "script");
    EXPECT_EQ(h.undoCount(), 2u);
    EXPECT_EQ(h.undo(), 1);
    EXPECT_EQ(h.undo(), 0);

    // One script in another: the limit waits for the outer one.
    const size_t outer = h.mark();
    for (int i = 0; i < 4; ++i) {
        h.push("step", i, i + 1);
    }
    const size_t inner = h.mark();
    for (int i = 4; i < 10; ++i) {
        h.push("step", i, i + 1);
    }
    h.join(inner, "inner");
    EXPECT_EQ(h.undoCount(), 5u);
    h.join(outer, "outer");
    EXPECT_EQ(h.undoCount(), 1u);
    EXPECT_EQ(h.undo(), 0);
}
