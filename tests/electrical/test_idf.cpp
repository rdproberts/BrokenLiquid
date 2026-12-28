#include "bench/IdfModel.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <algorithm>
#include <limits>

namespace bl::board::idf {
namespace {

Design fixture() {
    const auto folder = std::filesystem::path(__FILE__).parent_path() / "data";
    return open(folder / "trial.emn", folder / "trial.emp");
}

TEST(BoardIdf, AllSectionsAndOwnership) {
    const auto d = fixture();
    const auto& b = d.board;
    EXPECT_EQ(b.header.revision, 7);
    EXPECT_EQ(b.name, "Input card");
    EXPECT_EQ(b.owner, Owner::Mechanical);
    EXPECT_EQ(b.thickness, 1'600'001);
    ASSERT_EQ(b.outline.size(), 3u);
    EXPECT_EQ(b.outline[0].vertices.at(2).sweep, 180);
    EXPECT_EQ(b.outline[0].vertices.back().sweep, -60);
    EXPECT_EQ(b.outline[1].vertices.size(), 2u);
    EXPECT_EQ(b.outline[1].vertices.back().sweep, 360);
    EXPECT_EQ(b.outline[2].label, 2);
    ASSERT_EQ(b.areas.size(), 8u);
    EXPECT_EQ(b.areas[0].loops.size(), 2u);
    EXPECT_EQ(b.areas[0].height, 800'000);
    EXPECT_EQ(b.areas[1].kind, Kind::RouteOutline);
    EXPECT_EQ(b.areas[1].side, Side::Inner);
    EXPECT_EQ(b.areas[2].side, Side::Top);
    EXPECT_EQ(b.areas[2].height, 12'750'000);
    EXPECT_EQ(b.areas[3].side, Side::Bottom);
    EXPECT_FALSE(b.areas[3].height);
    EXPECT_EQ(b.areas[4].kind, Kind::RouteKeepout);
    EXPECT_EQ(b.areas[4].side, Side::All);
    EXPECT_EQ(b.areas[5].kind, Kind::ViaKeepout);
    EXPECT_EQ(b.areas[6].height, 0);
    EXPECT_EQ(b.areas[7].name, "Signal front end");
    ASSERT_EQ(b.holes.size(), 5u);
    EXPECT_EQ(b.holes[2].owner, Owner::Mechanical);
    EXPECT_FALSE(b.holes[2].plated);
    EXPECT_EQ(b.holes[4].kind, "Test fixture");
    EXPECT_EQ(b.notes.at(0).text, "Leave clear");
    ASSERT_EQ(b.placements.size(), 2u);
    EXPECT_EQ(b.placements[0].offset, 750'000);
    EXPECT_EQ(b.placements[0].angle, -90);
    EXPECT_TRUE(b.placements[0].locked());
    EXPECT_EQ(b.placements[1].status, Status::Mechanical);
    EXPECT_EQ(b.placements[1].side, Side::Bottom);
    const auto& parts = d.library.components;
    ASSERT_EQ(parts.size(), 2u);
    EXPECT_EQ(parts[0].height, 5'080'000);
    EXPECT_EQ(parts[0].outline.vertices.at(0).point.x, -1'270'000);
    EXPECT_EQ(parts[0].properties.at(1).second, "Dark blue");
    EXPECT_EQ(parts[1].height, 2'100'000);
    EXPECT_FALSE(parts[1].electrical);
    const auto pair = write(d);
    EXPECT_EQ(read(pair), d);
    EXPECT_EQ(write(read(pair)), pair);
    EXPECT_EQ(pair.board.find('\r'), std::string::npos);
    EXPECT_EQ(pair.library.find('\r'), std::string::npos);
    EXPECT_TRUE(pair.board.ends_with(".END_PLACEMENT\n"));
}

TEST(BoardIdf, ThousandthsAndMillimetres) {
    const auto input = [](std::string units, std::string dimension) {
        return ".header\r\nboard_file 3.0 Example 2025/01/01.00:00:00 1\r\nTest " + units +
               "\r\n.end_header\r\n.board_outline unowned\r\n" + dimension + "\r\n0 0 0 0\r\n0 " +
               dimension + " 0 360\r\n.end_board_outline\r\n.placement\r\n.end_placement\r\n";
    };
    auto metric = readBoard(input("mm", "2.54"));
    auto imperial = readBoard(input("Thou", "100"));
    EXPECT_EQ(metric.outline, imperial.outline);
    EXPECT_EQ(metric.thickness, imperial.thickness);
    EXPECT_NE(writeBoard(metric), writeBoard(imperial));
    imperial.thickness = 1;
    EXPECT_EQ(readBoard(writeBoard(imperial)), imperial);
}

TEST(BoardIdf, BasicVersionTwoOrPlainRefusal) {
    const std::string older = R"(.HEADER
BOARD_FILE 2.0 "Test source" 03/21/96.11:00:00 1
Unit THOU
.END_HEADER
.BOARD_OUTLINE
42
0 0 0 0
0 1000 0 360
.END_BOARD_OUTLINE
.DRILLED_HOLES
10 80 100 PTH J2
.END_DRILLED_HOLES
.PLACEMENT
Foot Pin J2
10 15 30 TOP PLACED
.END_PLACEMENT
)";
    const auto b = readBoard(older);
    EXPECT_EQ(b.header.date, "1996/03/21.11:00:00");
    EXPECT_EQ(b.owner, Owner::Unowned);
    EXPECT_EQ(b.holes.at(0).kind, "OTHER");
    EXPECT_EQ(b.placements.at(0).offset, 0);
    EXPECT_FALSE(b.placements[0].locked());
    EXPECT_EQ(readBoard(writeBoard(b)), b);
    auto unsupported = older;
    unsupported.replace(older.find("THOU"), 4, "UNKNOWN");
    try {
        readBoard(unsupported);
        FAIL();
    } catch (const std::invalid_argument& error) {
        EXPECT_NE(std::string(error.what()).find("IDF 2.0"), std::string::npos);
    }
}

// Small mistakes of other programs do not keep a board from opening. What is read is put right,
// so that it can be written again.
TEST(BoardIdf, SmallMistakesArePutRight) {
    const auto read = [](const std::string& outline, const std::string& date = "2025/01/01.00:00:00") {
        return readBoard(".HEADER\nBOARD_FILE 3.0 Example " + date + " 1\nTest MM\n.END_HEADER\n"
                         ".BOARD_OUTLINE UNOWNED\n1.6\n" + outline + ".END_BOARD_OUTLINE\n"
                         ".PLACEMENT\n.END_PLACEMENT\n.NOTES\n1 2 1 5 Late\n.END_NOTES\n");
    };
    // An outline with a round end and a cut-out, as the specification has them.
    const auto good = read("0 0 0 0\n0 40 0 0\n0 40 20 180\n0 0 20 0\n0 0 0 0\n"
                           "1 8 5 0\n1 8 7 0\n1 10 7 0\n1 8 5 0\n");
    EXPECT_EQ(good.notes.size(), 1u); // after the placements
    // Both run the other way round. The arc keeps its place: it bulges outwards still.
    const auto turned = read("0 0 0 0\n0 0 20 0\n0 40 20 0\n0 40 0 -180\n0 0 0 0\n"
                             "1 8 5 0\n1 10 7 0\n1 8 7 0\n1 8 5 0\n");
    EXPECT_EQ(turned.outline, good.outline);
    EXPECT_EQ(readBoard(writeBoard(turned)), turned);
    // A repeated point, and an end that misses the start by a rounding.
    EXPECT_EQ(read("0 0 0 0\n0 40 0 0\n0 40 0 0\n0 40 20 180\n0 0 20 0\n0 0.0004 0 0\n"
                   "1 8 5 0\n1 8 7 0\n1 10 7 0\n1 8 5 0\n").outline, good.outline);
    EXPECT_THROW(read("0 0 0 0\n0 40 0 0\n0 40 20 0\n0 0.1 0 0\n"), std::invalid_argument); // really open
    EXPECT_EQ(read("0 5 5 0\n0 9 5 -360\n").outline[0].vertices.back().sweep, 360);
    EXPECT_EQ(read("0 5 5 0\n0 9 5 360\n", "23-JAN-2025").header.date, Header{}.date);
    EXPECT_EQ(read("0 5 5 0\n0 9 5 360\n", "2025/02/31.00:00:00").header.date, Header{}.date);
}

TEST(BoardIdf, SavePairAndKeepOriginalsAfterInvalidEdit) {
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    const auto path = std::filesystem::path(folder.path().toStdString());
    const auto board = path / "Example.emn", library = path / "Example.emp";
    auto d = fixture();
    save(d, board, library);
    EXPECT_EQ(open(board, library), d);
    EXPECT_THROW(save(d, board, board), std::invalid_argument);
    d.library.components.clear();
    EXPECT_THROW(save(d, board, library), std::invalid_argument);
    EXPECT_EQ(open(board, library), fixture());
}

TEST(BoardIdf, SeededRoundTrips) {
    for (unsigned i = 0; i < 500; ++i) {
        SCOPED_TRACE(i);
        const auto d = bench::idfModel(29'003 + i, 1 + i % 23);
        const auto files = write(d);
        const auto again = read(files);
        ASSERT_EQ(again, d);
        ASSERT_EQ(write(again), files);
    }
    const auto large = bench::idfModel(109, 500);
    EXPECT_EQ(read(write(large)), large);
}

TEST(BoardIdf, RejectDamageAndInvalidOutput) {
    const auto pair = write(fixture());
    for (const auto& [from, to] : std::vector<std::pair<std::string, std::string>>{
             {"1.600001", "9e999"}, {"1.600001", "-1"}, {"\"Input card\"", "\"Input card"}, {"1.600001", "NaN"},
             {"MCAD", "UNKNOWN"}, {"1.600001", "1,3"}, {"0 0.000000 0.000000 -60", "0 0 1 -60"},
             {"360\n", "361\n"}, {"NPTH", "OTHER"}, {"TOP ECAD", "BOTH ECAD"},
             {".END_BOARD_OUTLINE", ".END_OTHER_OUTLINE"}}) {
        auto damaged = pair.board;
        const auto pos = damaged.find(from);
        ASSERT_NE(pos, std::string::npos) << from;
        damaged.replace(pos, from.size(), to);
        EXPECT_THROW(readBoard(damaged), std::invalid_argument);
    }
    for (size_t i = 0; i + 1 < pair.board.size(); i += 13) {
        EXPECT_THROW(readBoard(pair.board.substr(0, i)), std::invalid_argument);
    }
    EXPECT_THROW(readLibrary(pair.library + ".MECHANICAL\n"), std::invalid_argument);
    EXPECT_THROW(readLibrary(pair.board), std::invalid_argument);
    auto bad = fixture();
    bad.library.components.clear();
    EXPECT_THROW(write(bad), std::invalid_argument);
    bad.board.placements.front().angle = std::numeric_limits<double>::infinity();
    EXPECT_THROW(writeBoard(bad.board), std::invalid_argument);
    bad = fixture();
    bad.board.name += '\n';
    EXPECT_THROW(write(bad), std::invalid_argument);
    bad = fixture();
    bad.board.outline[1].vertices[1].point = bad.board.outline[1].vertices[0].point;
    EXPECT_THROW(write(bad), std::invalid_argument);
    bad = fixture();
    auto& cutout = bad.board.outline[2].vertices;
    std::reverse(cutout.begin(), cutout.end());
    EXPECT_THROW(write(bad), std::invalid_argument);
}

} // namespace
} // namespace bl::board::idf
