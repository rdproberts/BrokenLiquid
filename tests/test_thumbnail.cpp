// The small pictures in native files (doc/Thumbnail.h).

#include "assembly/AssemblyExchange.h"
#include "bench/BenchAssemblies.h"
#include "doc/Archive.h"
#include "doc/PartFile.h"
#include "doc/Thumbnail.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepTools.hxx>

#include <QFile>
#include <QImage>
#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <algorithm>
#include <cstdint>
#include <vector>

using namespace bl;

namespace {

constexpr int kSize = 64;

const std::uint8_t* at(const std::vector<std::uint8_t>& picture, int x, int y) {
    return picture.data() + static_cast<size_t>(4 * (y * kSize + x));
}

} // namespace

TEST(Thumbnail, ABoxFillsThePicture) {
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 10.0, 10.0).Shape();
    const std::vector<std::uint8_t> picture = kernel::drawThumbnail({{.shape = box}}, kSize);
    ASSERT_EQ(picture.size(), static_cast<size_t>(4 * kSize * kSize));
    EXPECT_EQ(at(picture, 0, 0)[3], 0); // the corners show what is behind
    EXPECT_EQ(at(picture, kSize - 1, kSize - 1)[3], 0);
    EXPECT_EQ(at(picture, kSize / 2, kSize / 3)[3], 255);
    int top = kSize, bottom = 0;
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            if (at(picture, x, y)[3] > 0) {
                top = std::min(top, y);
                bottom = std::max(bottom, y);
            }
        }
    }
    EXPECT_LT(top, kSize / 10);
    EXPECT_GT(bottom, kSize - kSize / 10);
    // Its three faces are lit differently.
    const int upper = at(picture, kSize / 2, kSize / 4)[1];
    const int left = at(picture, kSize / 4, kSize * 5 / 8)[1];
    const int right = at(picture, kSize * 3 / 4, kSize * 5 / 8)[1];
    EXPECT_NE(upper, left);
    EXPECT_NE(upper, right);
    EXPECT_NE(left, right);
}

TEST(Thumbnail, SeenFromEachSide) {
    // 40 long in X, 10 in Y, 20 in Z: each view shows the two sizes across it, the longer filling it.
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(gp_Pnt(-20, -5, -10), gp_Pnt(20, 5, 10)).Shape();
    const auto extent = [&](const kernel::ViewDirection& view) {
        const std::vector<std::uint8_t> picture = kernel::drawThumbnail({{.shape = box}}, kSize, view);
        int left = kSize, right = -1, top = kSize, bottom = -1;
        for (int y = 0; y < kSize; ++y) {
            for (int x = 0; x < kSize; ++x) {
                if (at(picture, x, y)[3] > 128) {
                    left = std::min(left, x), right = std::max(right, x);
                    top = std::min(top, y), bottom = std::max(bottom, y);
                }
            }
        }
        return std::pair(right - left + 1, bottom - top + 1);
    };
    const auto [frontWide, frontHigh] = extent({{0, 0, 1}, {0, 1, 0}}); // X across, Y up
    EXPECT_NEAR(static_cast<double>(frontWide) / frontHigh, 4.0, 0.6);
    const auto [topWide, topHigh] = extent({{0, 1, 0}, {0, 0, -1}}); // X across, Z up the page
    EXPECT_NEAR(static_cast<double>(topWide) / topHigh, 2.0, 0.3);
    const auto [sideWide, sideHigh] = extent({{1, 0, 0}, {0, 1, 0}}); // Z across, Y up
    EXPECT_NEAR(static_cast<double>(sideWide) / sideHigh, 2.0, 0.3);
    EXPECT_GT(frontWide, kSize * 8 / 10); // the longer side fills it
}

TEST(Thumbnail, LeavesTheShapeAsItWas) {
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 10.0, 10.0).Shape();
    EXPECT_FALSE(kernel::drawThumbnail({{.shape = box}}, kSize).empty());
    EXPECT_FALSE(BRepTools::Triangulation(box, 1.0)); // not meshed by it
}

TEST(Thumbnail, HasColoursAndPlaces) {
    const TopoDS_Shape box = BRepPrimAPI_MakeBox(10.0, 10.0, 10.0).Shape();
    gp_Trsf away;
    away.SetTranslation(gp_Vec(60.0, 0.0, -60.0)); // to the right, as the isometric view has it
    const std::vector<std::uint8_t> picture =
        kernel::drawThumbnail({{.shape = box, .color = {1.0, 0.0, 0.0}}, {.shape = box, .color = {0.0, 0.0, 1.0}, .placement = away}}, kSize);
    ASSERT_FALSE(picture.empty());
    int redAt = 0, reds = 0, blueAt = 0, blues = 0;
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const std::uint8_t* p = at(picture, x, y);
            if (p[3] == 255 && p[0] > p[2] + 60) {
                redAt += x;
                ++reds;
            } else if (p[3] == 255 && p[2] > p[0] + 60) {
                blueAt += x;
                ++blues;
            }
        }
    }
    ASSERT_GT(reds, 0);
    ASSERT_GT(blues, 0);
    EXPECT_LT(redAt / reds, blueAt / blues);
}

TEST(Thumbnail, NothingToSeeIsNoPicture) {
    EXPECT_TRUE(kernel::drawThumbnail({}, kSize).empty());
    EXPECT_TRUE(doc::thumbnailOf(doc::PartModel{}).isEmpty());
}

TEST(Thumbnail, IsInSavedFiles) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QStringList parts = bench::tutorialParts(dir.path());
    ASSERT_EQ(parts.size(), 2);
    for (const QString& part : parts) {
        const QImage picture = doc::thumbnailIn(part);
        EXPECT_EQ(picture.size(), QSize(doc::kThumbnailSize, doc::kThumbnailSize)) << part.toStdString();
        EXPECT_TRUE(doc::loadPart(part).ok) << part.toStdString();
    }
    // One without (older versions wrote none), one that is no archive, one that is not there.
    const doc::LoadedPart loaded = doc::loadPart(parts.front());
    const QString without = dir.filePath(QStringLiteral("without.blpart"));
    ASSERT_TRUE(doc::savePart(loaded.model, without, nullptr));
    EXPECT_TRUE(doc::thumbnailIn(without).isNull());
    const QString broken = dir.filePath(QStringLiteral("broken.blpart"));
    {
        QFile file(broken);
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write("not a part");
    }
    EXPECT_TRUE(doc::thumbnailIn(broken).isNull());
    EXPECT_TRUE(doc::thumbnailIn(dir.filePath(QStringLiteral("none.blpart"))).isNull());
}
