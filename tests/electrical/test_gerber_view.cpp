#include "bench/LayerSample.h"
#include "doc/Archive.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace bl::board {
namespace {
const QByteArray header = "%FSLAX46Y46*%%MOMM*%";
const QByteArray pad = "%ADD10R,2X2*%D10*X0Y0D03*M02*";
const QByteArray drill = "M48\nMETRIC\nT1C0.8\n%\nT1\nX0.0Y0.0\nM30\n";

QString sample() { return QFileInfo(__FILE__).absoluteDir().filePath("data/plots"); }

void put(const QString& path, const QByteArray& bytes) {
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::WriteOnly));
    ASSERT_EQ(file.write(bytes), bytes.size());
}

QByteArray get(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) throw std::runtime_error("Missing sample.");
    return file.readAll();
}

TEST(BoardGerberView, FileNamesAndPrecedence) {
    const std::vector<std::pair<QString, QString>> names{
        {"top.gtl", "Copper,Top"}, {"rear.gbl", "Copper,Bot"}, {"card.gts", "Soldermask,Top"},
        {"rear.gbs", "Soldermask,Bot"}, {"top.gto", "Legend,Top"}, {"card.gbo", "Legend,Bot"},
        {"card.gtp", "Paste,Top"}, {"card.gbp", "Paste,Bot"}, {"perimeter.gko", "Profile"},
        {"card.gm1", "Profile"}, {"board.g2", "Copper,L3"}, {"card-in3.gbr", "Copper,L4"}, {"board-L2.gbr", "Copper,L2"},
        {"board.gp1", "Copper,Plane1"}, {"card-unplated.drl", "NonPlated"},
        {"card-B_Cu.gbr", "Copper,Bot"}, {"top-copper.ger", "Copper,Top"},
        {"F_SilkS.gbr", "Legend,Top"}, {"board-B-Mask.art", "Soldermask,Bot"},
        {"edge-cuts.pho", "Profile"}, {"back_paste.gbr", "Paste,Bot"},
        {"holes.drl", "Drill"}, {"Holes-NPTH.xln", "NonPlated"}};
    for (const auto& [name, role] : names) {
        SCOPED_TRACE(name.toStdString());
        QTemporaryDir dir;
        put(dir.filePath(name), role == "Drill" || role == "NonPlated" ? drill : header + pad);
        put(dir.filePath("other.gbl"), header + "%TF.FileFunction,Copper,L1,Top*%" + pad);
        put(dir.filePath("odd.gbr"), header + pad);
        put(dir.filePath("job.gbrjob"), R"({"FilesAttributes":[{"Path":"other.gbl","FileFunction":"Profile"},
                                                             {"Path":"odd.gbr","FileFunction":"Legend,Bot"}]})");
        auto view = openGerber({dir.path()});
        ASSERT_EQ(view->files.size(), 3u) << view->summary().toStdString();
        for (const auto& file : view->files) {
            if (file.name == name) EXPECT_EQ(file.role, role);
            if (file.name == "other.gbl") EXPECT_EQ(file.role, "Copper,L1,Top");
            if (file.name == "odd.gbr") EXPECT_EQ(file.role, "Legend,Bot");
        }
    }
}

TEST(BoardGerberView, ReadOnlyFolderZipAndPictures) {
    QTemporaryDir dir;
    const auto archive = dir.filePath("board.zip");
    doc::ArchiveEntries entries;
    for (const auto& name : QDir(sample()).entryList(QDir::Files))
        entries.emplace_back("panel/" + name, get(QDir(sample()).filePath(name)));
    ASSERT_TRUE(doc::writeArchive(archive, entries));
    const auto bytes = get(archive);
    auto zip = openGerber({archive});
    auto folder = openGerber({sample()});
    EXPECT_EQ(zip->summary(), folder->summary());
    EXPECT_EQ(zip->files.size(), 3u);
    EXPECT_EQ(zip->nets.size(), 2);
    EXPECT_EQ(zip->scene.size(), 13u);
    zip->light("Return");
    EXPECT_TRUE(zip->scene.anyLit());
    zip->light({});
    const auto png = dir.filePath("top.png"), svg = dir.filePath("bottom.svg");
    zip->picture(png);
    QImage image(png);
    ASSERT_FALSE(image.isNull());
    EXPECT_EQ(image.dotsPerMeterX(), 20000);
    EXPECT_EQ(image.size(), QSize(640, 400));
    zip->look.fromBelow = true;
    zip->picture(svg);
    EXPECT_TRUE(get(svg).contains("width=\"32mm\""));
    EXPECT_TRUE(get(svg).contains("height=\"20mm\""));
    EXPECT_EQ(get(archive), bytes);
    EXPECT_THROW(zip->picture(png, 1e9), std::runtime_error);
    EXPECT_FALSE(doc::readArchive(archive, nullptr, 1));
}

TEST(BoardGerberView, CanvasMatchesComposedPolygonsAndKeepsAttributes) {
    QTemporaryDir dir;
    const auto path = dir.filePath("tracks.gtl");
    put(path, header + "%ADD10R,4X4*%%ADD11R,2X2*%D10*X0Y0D03*%LPC*%D11*D03*%LPD*%"
                       "%TO.N,Gate*%%TO.P,J4,7*%X1000000D03*%ZZfuture*%M02*");
    const auto view = openGerber({path});
    ASSERT_FALSE(view->warnings.empty());
    std::vector<planar::Area> parts;
    for (auto n : view->scene.meeting(view->scene.bounds()))
        parts.push_back(planar::Area::clean(std::get<Filled>(view->scene.shape(n).figure).rings));
    EXPECT_EQ(planar::Area::join(parts), view->files.front().plot.polygons());
    EXPECT_TRUE(view->hits({-500'000, 0}, 0).empty());
    const auto hits = view->hits({500'000, 0}, 0);
    ASSERT_EQ(hits.size(), 1);
    const auto id = hits.front();
    const auto& item = view->items.value(id);
    EXPECT_EQ(item.net, "Gate");
    EXPECT_EQ(item.part, "J4");
    EXPECT_EQ(item.pin, "7");
    EXPECT_EQ(view->snap(id, {500'000, 0}, true), (Point{1'000'000, 0}));
    EXPECT_EQ(view->snap(id, {500'000, 0}, false), Point{});
    view->assign(0, "Legend,Bot");
    EXPECT_EQ(view->files.front().role, "Legend,Bot");
    view->look.layers.front().visible = false;
    EXPECT_TRUE(view->hits({500'000, 0}, 0).empty());
}

TEST(BoardGerberView, CompareByPaintNotByCommands) {
    QTemporaryDir a, b;
    put(a.filePath("one.gtl"), header + pad);
    put(b.filePath("other.gtl"), header + "%ADD10R,1X2*%D10*X-500000Y0D03*X500000D03*M02*");
    auto before = openGerber({a.path()});
    auto after = openGerber({b.path()});
    EXPECT_FALSE(compareGerber(*before, *after)->differs());
    put(b.filePath("other.gtl"), header + "%ADD10R,2X2*%D10*X1000000Y0D03*M02*");
    put(b.filePath("other.gbl"), header + pad);
    after = openGerber({b.path()});
    auto diff = compareGerber(*before, *after);
    EXPECT_TRUE(diff->differs());
    QMap<QString, double> areas;
    for (const auto& f : diff->files) areas[f.role] += f.image.area();
    EXPECT_EQ(areas, (QMap<QString, double>{{"Added", 6e12}, {"Removed", 2e12}, {"Unchanged", 2e12}}));
}

TEST(BoardGerberView, OtherTextFilesStayOut) {
    QTemporaryDir dir;
    put(dir.filePath("README.txt"), "Thank you for ordering.\nX marks the spot.\nTotal 12\n");
    EXPECT_FALSE(gerberFile(dir.filePath("README.txt")));
    EXPECT_FALSE(gerberFile(dir.path()));
    EXPECT_THROW(openGerber({dir.path()}), std::runtime_error);
    put(dir.filePath("holes.txt"), "METRIC\nT1C0.8\n%\nT1\nX1.0Y2.0\nM30\n");
    EXPECT_TRUE(gerberFile(dir.filePath("holes.txt")));
    EXPECT_TRUE(gerberFile(dir.path()));
    const auto view = openGerber({dir.path()});
    EXPECT_EQ(view->files.size(), 1u);
    EXPECT_TRUE(view->warnings.isEmpty()) << view->warnings.join('\n').toStdString();
}

TEST(BoardGerberView, TwoThousandShapes) {
    GerberView view;
    bench::viewerSample(view);
    view.build();
    EXPECT_TRUE(bench::viewerReady(view));
}
} // namespace
} // namespace bl::board
