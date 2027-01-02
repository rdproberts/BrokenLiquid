// Files for a factory compared with their board: no difference where there is none, and each mistake found and called by its name.

#include "FactoryBoards.h"
#include "board/BoardDocument.h"
#include "board/FactoryFiles.h"
#include "board/FileCheck.h"
#include "board/PartsList.h"
#include "fabrication/read/Compare.h"

#include <QDir>
#include <QDirIterator>
#include <QRegularExpression>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <set>

namespace bl::board {
namespace {

namespace read = fabrication::read;
using namespace tests;
using planar::Area;

using Files = std::vector<BoardFile>;
Files filesOf(const Design& design, const FactoryOptions& options = {}) {
    Files out;
    for (const FactoryFile& file : factoryFiles(design, options)) {
        out.push_back({file.name, file.bytes, {}});
    }
    return out;
}
BoardFile& file(Files& files, const QString& ending) {
    const auto it = std::ranges::find_if(files, [&](const BoardFile& f) { return f.name.endsWith(ending); });
    if (it == files.end()) throw std::runtime_error(("no file " + ending).toStdString());
    return *it;
}
std::string told(const FileReport& report) {
    std::string out;
    for (const FileFinding& f : report.findings) {
        out += std::string(keyOf(f.fault)) + ": " + f.text.toStdString() + "\n";
    }
    return out;
}
int count(const FileReport& report, FileFault fault) { return static_cast<int>(std::ranges::count(report.findings, fault, &FileFinding::fault)); }
std::set<std::string> kinds(const FileReport& report) {
    std::set<std::string> out;
    for (const FileFinding& f : report.findings) out.insert(std::string(keyOf(f.fault)));
    return out;
}
using Kinds = std::set<std::string>;

// --- changing files as text ------------------------------------------------------------------------------

QList<qsizetype> linesWith(const QList<QByteArray>& lines, const QByteArray& end) {
    QList<qsizetype> out;
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines[i].trimmed().endsWith(end)) out << i;
    }
    return out;
}
void removeLine(QByteArray& bytes, qsizetype line) {
    QList<QByteArray> lines = bytes.split('\n');
    lines.removeAt(line);
    bytes = lines.join('\n');
}
void insertLine(QByteArray& bytes, qsizetype before, const QByteArray& text) {
    QList<QByteArray> lines = bytes.split('\n');
    lines.insert(before, text);
    bytes = lines.join('\n');
}
qsizetype afterFormat(const QByteArray& bytes) { // the line after the units of a Gerber file
    const QList<QByteArray> lines = bytes.split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines[i].startsWith("%MO")) return i + 1;
    }
    throw std::runtime_error("no units");
}
QByteArray coordinates(Point p) { return "X" + QByteArray::number(qlonglong(p.x)) + "Y" + QByteArray::number(qlonglong(p.y)); } // the files count nanometres
QByteArray pen(Length width) { // the number of a new round aperture, and its definition
    return "%ADD9999C," + QByteArray::number(planar::toMm(width), 'f', 6) + "*%\nD9999*\n";
}
void addAtEnd(QByteArray& bytes, const QByteArray& text) {
    const qsizetype end = bytes.lastIndexOf("M02*");
    bytes.insert(end, "%TD*%\n%LPD*%\nG01*\n" + text + "\n");
}

std::string shownIn(const FileReport& report) { return report.findings.isEmpty() ? "no findings\n" : told(report); }

// --- nothing where there is nothing ------------------------------------------------------------------------

class BoardFileCheckRandom : public ::testing::TestWithParam<int> {};

TEST_P(BoardFileCheckRandom, RightFilesHaveNoDifference) {
    for (int i = 0; i < 50; ++i) {
        const unsigned seed = static_cast<unsigned>(10'000 + GetParam() * 50 + i);
        SCOPED_TRACE("board " + std::to_string(seed));
        const Chance board(seed);
        const FactoryOptions options{.board = "card"};
        const Files files = filesOf(board.d, options);
        const FileReport own = FileCheck(board.d, {.own = true}).of(files);
        EXPECT_TRUE(own.findings.isEmpty()) << told(own);
        EXPECT_EQ(own.compared.size(), static_cast<qsizetype>(files.size()));
        EXPECT_TRUE(own.others.isEmpty());
        // Likewise when nothing is known of where they come from, and with another origin.
        FactoryOptions other = options;
        other.origin = at(-20, 33);
        const FileReport sent = FileCheck(board.d).of(filesOf(board.d, other));
        EXPECT_TRUE(sent.findings.isEmpty()) << told(sent);
        EXPECT_TRUE(sent.origin && *sent.origin == at(-20, 33));
        if (HasFailure()) return;
    }
}
INSTANTIATE_TEST_SUITE_P(Boards, BoardFileCheckRandom, ::testing::Range(0, 10));

// --- many mistakes ----------------------------------------------------------------------------------------

// One at a time in the files of a board by chance. What is wrong in the picture is worked out from the pictures themselves.
class BoardFileCheckMistakes : public ::testing::TestWithParam<int> {};

TEST_P(BoardFileCheckMistakes, AreFoundAndCalledByTheirName) {
    std::map<std::string, int> made;
    const int rounds = std::max(1, qEnvironmentVariableIntValue("BL_FUZZ_ROUNDS"));
    for (int b = 0; b < rounds; ++b) {
        const unsigned seed = static_cast<unsigned>(700 + GetParam() * 4 + b);
        const Chance board(seed);
        const FileCheck check(board.d, {.own = true});
        const Files right = filesOf(board.d);
        std::mt19937 random(seed);
        const auto whole = [&](qsizetype low, qsizetype high) { return std::uniform_int_distribution<qsizetype>(low, high)(random); };
        ASSERT_TRUE(check.of(right).findings.isEmpty());
        for (int i = 0; i < 25; ++i) {
            SCOPED_TRACE("board " + std::to_string(seed) + ", mistake " + std::to_string(i));
            Files files = right;
            QList<qsizetype> drawn, drilled; // files with something in them
            for (qsizetype k = 0; k < static_cast<qsizetype>(files.size()); ++k) {
                const BoardFile& f = files[static_cast<std::size_t>(k)];
                if (f.name.endsWith(".drl")) drilled << k;
                else if (!f.name.endsWith("-outline.gbr") && f.bytes.contains("D03*")) drawn << k;
            }
            switch (i % 10) {
            case 0: case 1: { // a pad is missing
                if (drawn.isEmpty()) break;
                BoardFile& f = files[static_cast<std::size_t>(drawn[whole(0, drawn.size() - 1)])];
                const Area before = readArtwork(f).image;
                const auto lines = linesWith(f.bytes.split('\n'), "D03*");
                removeLine(f.bytes, lines[whole(0, lines.size() - 1)]);
                const Area gone = before.subtract(readArtwork(f).image);
                const FileReport report = check.of(files);
                const bool seen = !gone.offset(-read::kSame / 2).empty();
                const int found = count(report, FileFault::Copper) + count(report, FileFault::Mask) + count(report, FileFault::Paste) + count(report, FileFault::Print);
                EXPECT_EQ(found > 0, seen) << shownIn(report);
                for (const FileFinding& finding : report.findings) {
                    if (finding.width > 0) EXPECT_TRUE(gone.moved(board.d.layout.origin).contains(*finding.at)) << finding.text.toStdString();
                }
                ++made["missing pad"];
                break;
            }
            case 2: { // a hole is 0.05 mm off
                if (drilled.isEmpty()) break;
                BoardFile& f = files[static_cast<std::size_t>(drilled[whole(0, drilled.size() - 1)])];
                QList<QByteArray> lines = f.bytes.split('\n');
                QList<qsizetype> hits;
                for (qsizetype k = 0; k < lines.size(); ++k) {
                    if (lines[k].startsWith('X') && !lines[k].contains('G')) hits << k;
                }
                if (hits.isEmpty()) break;
                QByteArray& line = lines[hits[whole(0, hits.size() - 1)]];
                const qsizetype y = line.indexOf('Y');
                line = "X" + QByteArray::number(line.mid(1, y - 1).toDouble() + 0.05, 'f', 6) + line.mid(y);
                f.bytes = lines.join('\n');
                const FileReport report = check.of(files);
                EXPECT_EQ(count(report, FileFault::Hole), 1) << shownIn(report);
                EXPECT_TRUE(report.findings.size() > 0 && report.findings.last().text.startsWith("Moved by 0.05 mm")) << shownIn(report);
                ++made["moved hole"];
                break;
            }
            case 3: { // a layer is mirrored
                if (drawn.isEmpty()) break;
                BoardFile& f = files[static_cast<std::size_t>(drawn[whole(0, drawn.size() - 1)])];
                insertLine(f.bytes, afterFormat(f.bytes), "%MIA1B0*%");
                const FileReport report = check.of(files);
                ASSERT_EQ(count(report, FileFault::Lies), 1) << shownIn(report);
                EXPECT_TRUE(told(report).find("mirrored") != std::string::npos) << shownIn(report);
                EXPECT_EQ(report.findings.front().file, f.name);
                ++made["mirrored"];
                break;
            }
            case 4: { // two files have changed places
                const auto one = static_cast<std::size_t>(whole(0, 3)), other = one + 1; // layers come first
                std::swap(files[one].bytes, files[other].bytes);
                const FileReport report = check.of(files);
                EXPECT_EQ(count(report, FileFault::Misnamed), 2) << shownIn(report);
                ++made["swapped"];
                break;
            }
            case 5: { // a file ends too early
                BoardFile& f = files[static_cast<std::size_t>(whole(0, std::ssize(files) - 1))];
                f.bytes.truncate(whole(1, f.bytes.lastIndexOf(f.name.endsWith(".drl") ? "M30" : "M02")));
                const FileReport report = check.of(files);
                EXPECT_EQ(count(report, FileFault::Unreadable), 1) << shownIn(report);
                EXPECT_EQ(report.findings.value(0).file, f.name);
                EXPECT_EQ(count(report, FileFault::NoFile), 0) << shownIn(report); // it is there, and broken
                ++made["cut short"];
                break;
            }
            case 6: { // something is there that should not be
                BoardFile& f = file(files, board.d.layout.stack.copper.size() > 1 ? "-copper-bottom.gbr" : "-copper-top.gbr");
                const Point p = at(static_cast<double>(whole(1, 19)), static_cast<double>(whole(1, 19))) - board.d.layout.origin;
                const Area before = readArtwork(f).image;
                addAtEnd(f.bytes, pen(400 * um) + coordinates(p) + "D03*");
                const Area more = readArtwork(f).image.subtract(before);
                const FileReport report = check.of(files);
                EXPECT_EQ(count(report, FileFault::Copper) > 0, !more.offset(-read::kSame / 2).empty()) << shownIn(report);
                ++made["too much"];
                break;
            }
            case 7: { // a hole is not plated, or of another size
                if (drilled.isEmpty()) break;
                BoardFile& f = files[static_cast<std::size_t>(drilled.front())];
                static const QRegularExpression tool("T(\\d+)C([0-9.]+)");
                const auto match = tool.match(QString::fromLatin1(f.bytes));
                ASSERT_TRUE(match.hasMatch());
                f.bytes.replace(match.captured(0).toLatin1(), "T" + match.captured(1).toLatin1() + "C" + QByteArray::number(match.captured(2).toDouble() + 0.1, 'f', 6));
                const FileReport report = check.of(files);
                EXPECT_GE(count(report, FileFault::Hole), 1) << shownIn(report);
                EXPECT_TRUE(told(report).find("Of another size") != std::string::npos) << shownIn(report);
                ++made["hole size"];
                break;
            }
            case 8: { // a file is not there
                const auto k = static_cast<std::size_t>(whole(0, std::ssize(files) - 1));
                files.erase(files.begin() + static_cast<std::ptrdiff_t>(k));
                const FileReport report = check.of(files);
                EXPECT_EQ(count(report, FileFault::NoFile), 1) << shownIn(report);
                EXPECT_EQ(report.findings.size(), 1) << shownIn(report);
                ++made["no file"];
                break;
            }
            default: { // a layer is moved
                if (drawn.isEmpty()) break;
                BoardFile& f = files[static_cast<std::size_t>(drawn[whole(0, drawn.size() - 1)])];
                insertLine(f.bytes, afterFormat(f.bytes), "%OFA0.3B0*%");
                const FileReport report = check.of(files);
                ASSERT_EQ(count(report, FileFault::Lies), 1) << shownIn(report);
                EXPECT_TRUE(told(report).find("moved by 0.3 mm in X") != std::string::npos) << shownIn(report);
                ++made["moved layer"];
                break;
            }
            }
            if (HasFailure()) return;
        }
    }
    EXPECT_GE(made.size(), rounds > 3 ? 9u : 5u);
}
INSTANTIATE_TEST_SUITE_P(Boards, BoardFileCheckMistakes, ::testing::Range(0, 10)); // 250 in all; with BL_FUZZ_ROUNDS=4 a thousand

// --- one by one, on a board made for it --------------------------------------------------------------------

// Two parts with two pads, joined on top by A and on the bottom, through vias, by B.
struct Small {
    Design d;
    QRandomGenerator ids{188};
    Small() {
        d.layout.stack = stackOf(2);
        const Point corners[]{at(0, 0), at(30, 0), at(30, 20), at(0, 20)};
        for (int i = 0; i < 4; ++i) {
            d.layout.drawings.put({idOf(ids), {Layer{LayerKind::Outline}, PrintLine{corners[i], corners[(i + 1) % 4], 100 * um}}});
        }
        followForm(d);
        for (const char* name : {"A", "B"}) d.circuit.nets.append(Net{.id = idOf(ids), .name = name, .given = true});
        Footprint f{.name = "two"};
        f.pads = {{.number = "1", .at = at(0, 2), .size = at(1, 1)}, {.number = "2", .at = at(0, -2), .size = at(1, 1)}};
        d.keep(f);
        int i = 0;
        for (const char* reference : {"R1", "R2"}) {
            const Component c{.id = idOf(ids), .reference = reference, .value = i ? "4k7" : "100n", .footprint = f.name};
            d.circuit.components.append(c);
            d.circuit.nets[0].pins.append({{}, c.id, "1"});
            d.circuit.nets[1].pins.append({{}, c.id, "2"});
            d.layout.placements.put({.id = idOf(ids), .component = c.id, .place = {at(5 + 20 * i++, 10), 0}});
        }
        const QUuid a = d.circuit.nets[0].id, b = d.circuit.nets[1].id;
        track(a, {}, at(5, 12), at(25, 12));
        track(b, {}, at(5, 8), at(8, 8));
        track(b, {LayerKind::Copper, true}, at(8, 8), at(22, 8));
        track(b, {}, at(22, 8), at(25, 8));
        for (const double x : {8.0, 22.0}) d.layout.vias.put({.id = idOf(ids), .net = b, .at = at(x, 8), .size = 800 * um, .hole = 400 * um});
        takeAll(d);
        fillAll(d);
    }
    void track(const QUuid& net, Layer layer, Point from, Point to) {
        d.layout.tracks.put({.id = idOf(ids), .net = net, .layer = layer, .width = 250 * um, .from = from, .to = to});
    }
};

TEST(BoardFileCheck, ACutNet) {
    const Small board;
    Files files = filesOf(board.d);
    QByteArray& bottom = file(files, "-copper-bottom.gbr").bytes;
    removeLine(bottom, linesWith(bottom.split('\n'), "D01*").front());
    const FileReport report = FileCheck(board.d, {.own = true}).of(files);
    EXPECT_EQ(kinds(report), (Kinds{"cut", "copper"})) << told(report);
    const auto cut = std::ranges::find(report.findings, FileFault::Cut, &FileFinding::fault);
    ASSERT_NE(cut, report.findings.end());
    EXPECT_TRUE(cut->text.contains("pad 2 of R1 (B)") && cut->text.contains("pad 2 of R2 (B)")) << cut->text.toStdString();
    ASSERT_TRUE(cut->at);
    EXPECT_NEAR(planar::toMm(cut->at->x), 15, 7); // on the track that is gone
    EXPECT_NEAR(planar::toMm(cut->at->y), 8, 0.2);
}

TEST(BoardFileCheck, TwoNetsJoined) {
    const Small board;
    Files files = filesOf(board.d, {.origin = Point{}});
    QByteArray& top = file(files, "-copper-top.gbr").bytes;
    addAtEnd(top, pen(200 * um) + coordinates(at(5, 12)) + "D02*\n" + coordinates(at(5, 8)) + "D01*");
    const FileReport report = FileCheck(board.d, {.origin = Point{}, .own = true}).of(files);
    ASSERT_EQ(count(report, FileFault::Joined), 1) << told(report);
    const FileFinding& joined = report.findings.front();
    EXPECT_TRUE(joined.text.contains("(A)") && joined.text.contains("(B)")) << joined.text.toStdString();
    EXPECT_NEAR(planar::toMm(joined.at->x), 5, 0.2); // where the bridge is
    EXPECT_NEAR(planar::toMm(joined.at->y), 10, 1.6);
}

TEST(BoardFileCheck, AViaWithoutItsHoleJoinsNothing) {
    const Small board;
    Files files = filesOf(board.d);
    QByteArray& holes = file(files, "-holes-plated.drl").bytes;
    QList<QByteArray> lines = holes.split('\n');
    for (qsizetype i = 0; i < lines.size(); ++i) {
        if (lines[i].startsWith('X')) {
            lines.removeAt(i);
            break;
        }
    }
    holes = lines.join('\n');
    const FileReport report = FileCheck(board.d, {.own = true}).of(files);
    EXPECT_EQ(kinds(report), (Kinds{"cut", "hole"})) << told(report);
    EXPECT_TRUE(told(report).find("Missing: the hole of the via at") != std::string::npos) << told(report);
}

TEST(BoardFileCheck, MaskOverAPad) {
    const Small board;
    Files files = filesOf(board.d);
    QByteArray& mask = file(files, "-mask-top.gbr").bytes;
    removeLine(mask, linesWith(mask.split('\n'), "D03*").front());
    const FileReport report = FileCheck(board.d, {.own = true}).of(files);
    ASSERT_EQ(report.findings.size(), 1) << told(report);
    EXPECT_EQ(report.findings.front().fault, FileFault::Mask);
    EXPECT_TRUE(report.findings.front().text.contains("The solder mask covers pad ")) << told(report);
    EXPECT_FALSE(report.findings.front().item.isNull());
}

TEST(BoardFileCheck, AFileWithTheWrongName) { // and nothing in it that says what it is
    const Small board;
    Files files = filesOf(board.d);
    static const QRegularExpression says("%T[FAO]\\.[^\\n]*\\n");
    for (BoardFile& f : files) {
        if (!f.name.endsWith(".drl")) f.bytes = QString::fromUtf8(f.bytes).remove(says).toUtf8();
    }
    const FileCheck check(board.d);
    EXPECT_TRUE(check.of(files).findings.isEmpty()) << told(check.of(files));
    std::swap(file(files, "-copper-top.gbr").bytes, file(files, "-copper-bottom.gbr").bytes);
    const FileReport report = check.of(files);
    EXPECT_EQ(kinds(report), Kinds{"other-layer"}) << told(report);
    EXPECT_EQ(report.findings.size(), 2);
}

TEST(BoardFileCheck, TheEdge) {
    const Small board;
    const FileCheck check(board.d, {.own = true});
    Files files = filesOf(board.d);
    QByteArray& edge = file(files, "-outline.gbr").bytes;
    const QByteArray right = edge;
    removeLine(edge, linesWith(edge.split('\n'), "D01*").at(1));
    FileReport report = check.of(files);
    EXPECT_EQ(kinds(report), Kinds{"edge"}) << told(report);
    EXPECT_TRUE(told(report).find("not closed") != std::string::npos);

    Small larger;
    larger.d.layout.drawings = {}, larger.d.form = {};
    const Point corners[]{at(0, 0), at(30, 0), at(30, 20.3), at(0, 20)};
    for (int i = 0; i < 4; ++i) {
        larger.d.layout.drawings.put({idOf(larger.ids), {Layer{LayerKind::Outline}, PrintLine{corners[i], corners[(i + 1) % 4], 100 * um}}});
    }
    followForm(larger.d);
    edge = file(*std::make_unique<Files>(filesOf(larger.d)), "-outline.gbr").bytes;
    report = check.of(files);
    ASSERT_EQ(kinds(report), Kinds{"edge"}) << told(report);
    EXPECT_TRUE(told(report).find("larger than in the layout") != std::string::npos);
}

TEST(BoardFileCheck, WrongNamesOfNets) {
    const Small board;
    Files files = filesOf(board.d);
    QByteArray& top = file(files, "-copper-top.gbr").bytes;
    ASSERT_TRUE(top.contains("%TO.N,A*%"));
    top.replace("%TO.N,A*%", "%TO.N,C*%");
    EXPECT_EQ(kinds(FileCheck(board.d, {.own = true}).of(files)), Kinds{"net-name"});
    EXPECT_TRUE(FileCheck(board.d).of(files).findings.isEmpty()); // others may call them what they like
}

TEST(BoardFileCheck, FilesOfAnotherBoard) {
    Small other;
    for (const Placement* p : other.d.layout.placements.sorted()) {
        other.d.layout.placements.edit(p->id, [](Placement& now) { now.place.angle = 90; });
    }
    takeAll(other.d);
    const FileReport report = FileCheck(Small().d).of(filesOf(other.d));
    EXPECT_TRUE(count(report, FileFault::Copper) > 0 && count(report, FileFault::Mask) > 0 && count(report, FileFault::Paste) > 0) << told(report);
    EXPECT_EQ(count(report, FileFault::Lies), 0) << told(report);
}

TEST(BoardFileCheck, FewerDecimalsAreNoDifference) { // as in files of others: whole micrometres
    const Design d = everything();
    Files files = filesOf(d, {.made = QDateTime({2027, 1, 2}, {12, 0}, QTimeZone::UTC)});
    static const QRegularExpression number("([XYIJ])([-+]?\\d+)");
    for (BoardFile& f : files) {
        if (f.name.endsWith(".drl")) continue;
        QList<QByteArray> lines = f.bytes.split('\n');
        for (QByteArray& line : lines) {
            if (line.startsWith("%FSLAX")) {
                line = "%FSLAX33Y33*%";
            } else if (line.contains("D01*") || line.contains("D02*") || line.contains("D03*")) {
                QString text = QString::fromLatin1(line), out;
                qsizetype last = 0;
                for (auto it = number.globalMatch(text); it.hasNext();) {
                    const auto match = it.next();
                    out += text.mid(last, match.capturedStart() - last) + match.captured(1) + QString::number(std::llround(match.captured(2).toDouble() / 1000));
                    last = match.capturedEnd();
                }
                line = (out + text.mid(last)).toLatin1();
            }
        }
        f.bytes = lines.join('\n');
    }
    const FileReport report = FileCheck(d, {.made = madeOf(files)}).of(files);
    EXPECT_TRUE(report.findings.isEmpty()) << told(report);
}

TEST(BoardFileCheck, TheDayOnTheBoardIsThatOfTheFiles) {
    const Design d = everything(); // {date} is printed on it
    const Files files = filesOf(d, {.made = QDateTime({2026, 11, 3}, {12, 0}, QTimeZone::UTC)});
    EXPECT_EQ(madeOf(files).date(), QDate(2026, 11, 3));
    EXPECT_TRUE(FileCheck(d, {.made = madeOf(files)}).of(files).findings.isEmpty());
    const FileReport today = FileCheck(d).of(files);
    EXPECT_EQ(kinds(today), Kinds{"print"}) << told(today);
    EXPECT_TRUE(std::ranges::all_of(today.findings, [](const FileFinding& f) { return f.weight == FindingWeight::Warning; }));
}

TEST(BoardFileCheck, StopsWhenAsked) {
    const Small board;
    const Files files = filesOf(board.d);
    int asked = 0;
    EXPECT_THROW(FileCheck(board.d).of(files, [&](int, int) { return ++asked < 2; }), std::runtime_error);
    int last = 0, total = 0;
    FileCheck(board.d).of(files, [&](int done, int of) {
        EXPECT_GE(done, last);
        last = done, total = of;
        return true;
    });
    EXPECT_EQ(last, total);
}

// --- tables -----------------------------------------------------------------------------------------------

FileReport tableOnly(const Design& d, const QByteArray& table) {
    Files files = filesOf(d);
    files.push_back({"table.csv", table, {}});
    return FileCheck(d).of(files);
}

TEST(BoardFileCheck, PlacementFile) {
    Small board;
    Design& d = board.d;
    d.layout.placements.edit(d.layout.placements.sorted().back()->id, [](Placement& p) { p.place.bottom = true, p.place.angle = 30; });
    takeAll(d);
    using namespace fabrication;
    for (const PlacementTable& form : {referenceValuePackage(), designatorMidLayer()}) {
        for (const BottomAngle angle : {BottomAngle::FromTop, BottomAngle::FaceOn}) {
            PlacementTable table = form;
            table.bottom = angle;
            table.origin = at(3, 4);
            auto parts = placementsOf(d);
            const auto text = [&] { return QByteArray::fromStdString(writePlacements(parts, table)); };
            EXPECT_TRUE(tableOnly(d, text()).findings.isEmpty()) << told(tableOnly(d, text()));
            EXPECT_TRUE(tableOnly(d, text()).compared.contains("table.csv"));
            parts[0].angle += 90;
            EXPECT_TRUE(told(tableOnly(d, text())).starts_with("placement: R1 is turned by 90")) << told(tableOnly(d, text()));
            parts = placementsOf(d);
            parts[1].bottom = !parts[1].bottom;
            EXPECT_TRUE(told(tableOnly(d, text())).find("R2 is on the top in the placement file") != std::string::npos) << told(tableOnly(d, text()));
            parts = placementsOf(d);
            parts.pop_back();
            EXPECT_TRUE(told(tableOnly(d, text())).find("placement: R2 is not in the placement file.") != std::string::npos) << told(tableOnly(d, text()));
            parts = placementsOf(d);
            parts.push_back({.reference = "R9", .at = at(1, 1), .angle = 0, .bottom = false});
            EXPECT_EQ(told(tableOnly(d, text())), "placement: The placement file has a part R9 that is not on the board.\n");
        }
    }
    // Two parts cannot outvote each other about the origin: then it is that of the layout.
    auto parts = placementsOf(d);
    parts[0].at.x += mm / 2;
    EXPECT_EQ(told(tableOnly(d, QByteArray::fromStdString(writePlacements(parts, referenceValuePackage())))), "placement: R1 is 0.5 mm away from its place in the placement file.\n");
}

TEST(BoardFileCheck, PartsListFile) {
    Small board;
    Design& d = board.d;
    EXPECT_TRUE(tableOnly(d, partsCsv(d, d.list)).findings.isEmpty()) << told(tableOnly(d, partsCsv(d, d.list)));
    d.circuit.components[0].reference = "C1";
    const char* written = "Qty;Ref;Value\n1;C1;0.1 µF\n1;R2;4.7k\n"; // in other words
    EXPECT_TRUE(tableOnly(d, written).findings.isEmpty()) << told(tableOnly(d, written));
    d.circuit.components[0].reference = "R1";
    EXPECT_TRUE(tableOnly(d, "Designator,Comment\n\"R1-R2\",any\n").others.contains("table.csv")); // it says nothing that can be compared
    EXPECT_EQ(told(tableOnly(d, "Qty,Ref,Value\n3,\"R1-R2\",100n\n")),
              "parts-list: The parts list asks for 3 of R1, and names 2 of them.\nparts-list: The parts list has \"100n\" for R2, and the circuit \"4k7\".\n");
    EXPECT_EQ(told(tableOnly(d, "Ref,Value\nR1,100n\nR7,1k\n")),
              "parts-list: The parts list has a part R7 that the circuit does not have.\nparts-list: R2 is not in the parts list.\n");
    d.circuit.components[1].doNotFit = true;
    takeAll(d);
    EXPECT_TRUE(tableOnly(d, partsCsv(d, d.list)).findings.isEmpty()) << told(tableOnly(d, partsCsv(d, d.list)));
    EXPECT_EQ(told(tableOnly(d, "Ref,Value\nR1,100n\nR2,4k7\n")), "parts-list: R2 is in the parts list, and is not to be fitted.\n");
}

// --- from the disk ------------------------------------------------------------------------------------------

TEST(BoardFileCheck, AFolderWithOtherThingsInIt) {
    BoardDocument document("Sensor", everything());
    QTemporaryDir folder;
    writeFactoryFiles(document, folder.path());
    const auto put = [&](const char* name, const QByteArray& bytes) {
        QFile f(folder.filePath(QLatin1String(name)));
        ASSERT_TRUE(f.open(QIODevice::WriteOnly));
        f.write(bytes);
    };
    put("readme.txt", "Please make ten of them.\n");
    put("costs.csv", "What,Costs\nBoards,12\n");
    put("photo.png", QByteArray("\x89PNG\0\0", 6));
    const Files files = boardFilesIn({folder.path()});
    EXPECT_EQ(files.size(), 14u); // 13, and the table, which may be a parts list
    const FileReport report = FileCheck(document.design(), {.made = madeOf(files)}).of(files);
    EXPECT_TRUE(report.findings.isEmpty()) << told(report);
    EXPECT_EQ(report.others, QStringList{"costs.csv"});
    EXPECT_EQ(summaryOf(report), "13 files show the board as it is in the layout");
    QTemporaryDir none;
    EXPECT_THROW(boardFilesIn({none.path()}), std::runtime_error);
    EXPECT_THROW(boardFilesIn({none.filePath("nothing")}), std::runtime_error);
}

// --- independence -------------------------------------------------------------------------------------------

TEST(BoardFileCheck, SharesNothingWithWhatWritesTheFiles) {
    const QDir src(QDir::cleanPath(QStringLiteral(BL_GOLDEN "/../../src")));
    const auto includes = [&](const QString& path) {
        QFile f(src.filePath(path));
        EXPECT_TRUE(f.open(QIODevice::ReadOnly)) << path.toStdString();
        QStringList out;
        static const QRegularExpression line("^#include \"([^\"]+)\"", QRegularExpression::MultilineOption);
        for (auto it = line.globalMatch(QString::fromUtf8(f.readAll())); it.hasNext();) out << it.next().captured(1);
        return out;
    };
    int readers = 0, writers = 0;
    for (QDirIterator it(src.filePath("fabrication"), {"*.h", "*.cpp"}, QDir::Files, QDirIterator::Subdirectories); it.hasNext();) {
        const QString path = src.relativeFilePath(it.next());
        const bool reads = path.startsWith("fabrication/read/");
        ++(reads ? readers : writers);
        for (const QString& other : includes(path)) {
            if (other.startsWith("fabrication/")) {
                EXPECT_EQ(other.startsWith("fabrication/read/"), reads) << path.toStdString() << " includes " << other.toStdString();
            }
        }
    }
    EXPECT_TRUE(readers > 5 && writers > 2);
    for (const char* path : {"board/FileCheck.h", "board/FileCheck.cpp", "board/FileTables.h", "board/FileTables.cpp"}) {
        for (const QString& other : includes(QLatin1String(path))) {
            EXPECT_TRUE(other != "board/FactoryFiles.h" && other != "board/PadFace.h" && (!other.startsWith("fabrication/") || other.startsWith("fabrication/read/")))
                << path << " includes " << other.toStdString();
        }
    }
}

} // namespace
} // namespace bl::board

// --- plain geometry ------------------------------------------------------------------------------------------

namespace bl::fabrication::read {
namespace {

using planar::Ring;
constexpr Length um = 1000, mm = planar::kPerMm;

TEST(FabricationCompare, StripsThatCount) {
    const Area square = Area::rectangle({0, 0}, {10 * mm, 10 * mm});
    EXPECT_TRUE(isSame(square, Area::rectangle({0, 0}, {10 * mm + 1900, 10 * mm})));
    const Patches more = patchesBetween(square, Area::rectangle({0, 0}, {10 * mm + 50 * um, 10 * mm}));
    ASSERT_EQ(more.all.size(), 1u);
    EXPECT_FALSE(more.all[0].missing);
    EXPECT_NEAR(static_cast<double>(more.all[0].width), 50e3, 600);
    const Patches less = patchesBetween(square, square.subtract(Area::circle({5 * mm, 5 * mm}, mm)));
    ASSERT_EQ(less.all.size(), 1u);
    EXPECT_TRUE(less.all[0].missing);
    EXPECT_NEAR(static_cast<double>(less.all[0].width), 2e6, 5e3);
    EXPECT_NEAR(static_cast<double>(less.all[0].at.x), 5e6, 2e5);
    EXPECT_NEAR(static_cast<double>(less.all[0].at.y), 5e6, 2e5);
}

TEST(FabricationCompare, HowAPictureLies) {
    const std::vector<Ring> rings{{{0, 0}, {10 * mm, 0}, {10 * mm, 2 * mm}, {2 * mm, 2 * mm}, {2 * mm, 7 * mm}, {0, 7 * mm}}};
    const Area wanted = Area::clean(rings);
    for (const bool mirrored : {false, true}) {
        for (int quarters = 0; quarters < 4; ++quarters) {
            for (const Point by : {Point{}, Point{3 * mm, -4 * mm}}) {
                Ring ring = rings[0];
                for (Point& p : ring) {
                    if (mirrored) p.x = -p.x;
                    for (int i = 0; i < quarters; ++i) p = {-p.y, p.x};
                    p = p + by;
                }
                const auto lie = lieOf(wanted, Area::clean(std::vector<Ring>{ring}));
                ASSERT_TRUE(lie) << mirrored << quarters;
                EXPECT_EQ(lie->mirrored, mirrored);
                EXPECT_EQ(lie->quarters, quarters);
                EXPECT_EQ(lie->by, by);
            }
        }
    }
    EXPECT_FALSE(lieOf(wanted, Area::rectangle({0, 0}, {10 * mm, 3 * mm})));
}

TEST(FabricationCompare, Holes) {
    using Kind = BoreFault::Kind;
    const std::vector<Bore> wanted{{{0, 0}, {0, 0}, mm, true}, {{5 * mm, 0}, {5 * mm, 0}, mm, true}, {{9 * mm, 0}, {9 * mm, 2 * mm}, mm, false}};
    EXPECT_TRUE(boreFaults(wanted, wanted).empty());
    auto made = wanted;
    std::swap(made[2].from, made[2].to); // a slot may begin at either end
    EXPECT_TRUE(boreFaults(wanted, made).empty());
    made[0].plated = false;
    made[1].from.x += 50 * um, made[1].to.x += 50 * um;
    made[2].size += 100 * um;
    made.push_back({{20 * mm, 0}, {20 * mm, 0}, mm, true});
    std::vector<Kind> kinds;
    for (const BoreFault& f : boreFaults(wanted, made)) {
        kinds.push_back(f.kind);
        if (f.kind == Kind::Moved) EXPECT_EQ(f.by, 50 * um);
    }
    EXPECT_EQ(kinds, (std::vector{Kind::Plating, Kind::Size, Kind::Moved, Kind::TooMany}));
}

} // namespace
} // namespace bl::fabrication::read
