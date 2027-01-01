#include "bench/Controller.h"
#include "bench/IdfModel.h"
#include "board/read/BoardFile.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <random>

namespace bl::board {
namespace {

TEST(BoardController, FollowRevisionAndReadBackTheOutline) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    EXPECT_TRUE(bench::fitController(dir.filePath("Controller.board_pcb")));
}

TEST(BoardController, FiveThousandDamagedRevisions) {
    std::mt19937 rng(1642026);
    const auto source = bench::controllerText(true).toStdString();
    const auto pair = idf::write(bench::idfModel(164, 4));
    const auto damage = [&](std::string& text, int kind) {
        const auto pos = rng() % text.size();
        switch (kind) {
        case 0:
            text.resize(pos);
            break;
        case 1:
            text[pos] = char(rng() & 255);
            break;
        case 2:
            text.insert(pos, "\n)(\"");
            break;
        case 3:
            text.erase(pos, 1 + rng() % 35);
            break;
        case 4:
            text.insert(pos, "1e900");
            break;
        }
    };
    int rejected = 0, invalidPair = 0;
    for (int i = 0; i < 5000; ++i) {
        SCOPED_TRACE(i);
        if (i % 2) {
            auto text = source;
            damage(text, i % 5);
            try {
                auto b = read::readBoard(text);
                for (const auto& hole : b.mountingHoles) {
                    ASSERT_LT(hole.part, b.parts.size());
                    ASSERT_LT(hole.pad, b.parts[hole.part].pads.size());
                }
            } catch (const read::Error& error) {
                ASSERT_GT(error.where.line, 0u);
                ASSERT_GT(error.where.column, 0u);
                ++rejected;
            }
        } else {
            auto files = pair;
            damage(i % 4 ? files.board : files.library, i % 5);
            try {
                idf::read(files);
            } catch (const std::invalid_argument& e) {
                ASSERT_STRNE(e.what(), "");
                ++invalidPair;
            }
        }
    }
    // Some changes affect only a name or whitespace. Truncations alone
    // should be enough to exercise both rejection paths many times.
    EXPECT_GT(rejected, 400);
    EXPECT_GT(invalidPair, 400);
    EXPECT_EQ(read::readBoard(source).mountingHoles.size(), 3u);
    EXPECT_EQ(idf::read(pair).board.placements.size(), 4u);
}

} // namespace
} // namespace bl::board
