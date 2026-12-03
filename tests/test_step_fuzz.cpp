// Malformed STEP, IGES and BREP files must fail cleanly, never crash (PLAN.md 11.1, fuzz): a block with a hole is
// exported, the text damaged in seeded ways (bytes flipped, cut off, lines dropped or repeated,
// digits changed), and each damaged file imported. It imports, or fails with a reason.
//
// Some damage makes a reader fault; the import then fails, and later imports in the same
// run are refused (the reader may be left in a bad state). scripts/step-fuzz.ps1 runs a longer
// search with every file in a process of its own: BL_FUZZ_WRITE_DIR writes the damaged files
// instead of importing them, and BL_STEP_FILE imports one file (StepFuzz.OneFile).

#include "kernel/Export.h"
#include "kernel/Import.h"
#include "kernel/ShapeInfo.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <gp_Ax2.hxx>

#include <QByteArray>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <cctype>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <random>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

std::vector<std::string> linesOf(const std::string& text) {
    std::vector<std::string> out;
    std::istringstream in(text);
    for (std::string line; std::getline(in, line);) {
        out.push_back(line);
    }
    return out;
}

// The text damaged one way; `kind` says which (for the file names of a longer search).
std::string damaged(const std::string& text, std::mt19937& rng, int& kind) {
    std::vector<std::string> lines = linesOf(text);
    auto pick = [&rng](size_t n) { return std::uniform_int_distribution<size_t>(0, n - 1)(rng); };
    kind = static_cast<int>(pick(5));
    switch (kind) {
    case 0: { // bytes flipped
        std::string bytes = text;
        for (int k = 0; k < 6; ++k) {
            bytes[pick(bytes.size())] = static_cast<char>(pick(256));
        }
        return bytes;
    }
    case 1: // cut off
        return text.substr(0, pick(text.size()));
    case 2: // lines dropped
        for (int k = 0; k < 5 && lines.size() > 1; ++k) {
            lines.erase(lines.begin() + static_cast<long>(pick(lines.size())));
        }
        break;
    case 3: // a line repeated elsewhere (an entity defined twice, references crossed)
        for (int k = 0; k < 3; ++k) {
            lines.insert(lines.begin() + static_cast<long>(pick(lines.size())), lines[pick(lines.size())]);
        }
        break;
    default: { // digits changed: other references, other numbers
        std::string bytes = text;
        for (int k = 0; k < 20; ++k) {
            const size_t at = pick(bytes.size());
            if (std::isdigit(static_cast<unsigned char>(bytes[at]))) {
                bytes[at] = static_cast<char>('0' + pick(10));
            }
        }
        return bytes;
    }
    }
    std::string out;
    for (const std::string& line : lines) {
        out += line;
        out += '\n';
    }
    return out;
}

bool isReaderFault(const std::string& error) { return error.find("upset the ") != std::string::npos; }

} // namespace

class StepFuzz : public testing::TestWithParam<const char*> {};

TEST_P(StepFuzz, DamagedFilesFailCleanly) {
    const std::string extension = GetParam();
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const fs::path original = fs::path(dir.path().toStdWString()) / ("block." + extension);
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape();
    const TopoDS_Shape pin = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20, 10, -1), gp::DZ()), 3.0, 12.0).Shape();
    BRepAlgoAPI_Cut cut(box, pin);
    const bl::kernel::ExportResult made =
        bl::kernel::exportBodies({{"Block", cut.Shape()}}, original, *bl::kernel::exportFormatFor(original));
    ASSERT_TRUE(made.ok) << made.error;
    std::ifstream in(original, std::ios::binary);
    const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    ASSERT_FALSE(text.empty());

    const QByteArray roundsEnv = qgetenv("BL_FUZZ_ROUNDS");
    const QByteArray seedEnv = qgetenv("BL_FUZZ_SEED");
    const QByteArray writeDir = qgetenv("BL_FUZZ_WRITE_DIR");
    const int rounds = roundsEnv.isEmpty() ? 60 : roundsEnv.toInt();
    std::mt19937 rng(seedEnv.isEmpty() ? 20261202u : seedEnv.toUInt());
    const fs::path file = fs::path(dir.path().toStdWString()) / ("damaged." + extension);
    bool faulted = false;
    for (int round = 0; round < rounds; ++round) {
        int kind = 0;
        const std::string bytes = damaged(text, rng, kind);
        if (!writeDir.isEmpty()) {
            std::ofstream out(fs::path(writeDir.toStdString()) /
                                  ("r" + std::to_string(round) + "_k" + std::to_string(kind) + "." + extension),
                              std::ios::binary | std::ios::trunc);
            out << bytes;
            continue;
        }
        {
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            out << bytes;
        }
        SCOPED_TRACE("round " + std::to_string(round));
        const bl::kernel::ImportResult r = bl::kernel::importFile(file);
        if (faulted) {
            // After a fault, imports are refused until a restart.
            EXPECT_FALSE(r.ok);
            EXPECT_NE(r.error.find("restart"), std::string::npos) << r.error;
            continue;
        }
        if (!r.ok) {
            EXPECT_FALSE(r.error.empty());
            faulted = isReaderFault(r.error);
            continue;
        }
        for (const bl::kernel::ImportedRoot& root : r.roots) {
            bl::kernel::computeStats(root.shape); // what imported can be measured
        }
    }
}

INSTANTIATE_TEST_SUITE_P(Formats, StepFuzz, testing::Values("step", "iges", "brep"),
                         [](const testing::TestParamInfo<const char*>& info) { return std::string(info.param); });

TEST(StepFuzzFile, OneFile) {
    const QByteArray path = qgetenv("BL_STEP_FILE");
    if (path.isEmpty()) {
        GTEST_SKIP() << "BL_STEP_FILE names the file to import";
    }
    const bl::kernel::ImportResult r = bl::kernel::importFile(fs::path(path.toStdString()));
    std::fprintf(stderr, "IMPORT done ok=%d error=%s\n", r.ok ? 1 : 0, r.error.c_str());
    for (const bl::kernel::ImportedRoot& root : r.roots) {
        bl::kernel::computeStats(root.shape);
    }
    std::fprintf(stderr, "STATS done\n");
}
