#include "assembly/AssemblyModel.h"
#include "bench/BenchModels.h"
#include "doc/Board.h"
#include "doc/PartFile.h"
#include "exchange/Slicer.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <QDataStream>
#include <QFile>
#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace bl {
namespace {

struct Manufacturing : testing::Test {
    QTemporaryDir dir;

    QString file(const QString& name, const QByteArray& data) {
        QFile f(dir.filePath(name));
        EXPECT_TRUE(f.open(QIODevice::WriteOnly));
        EXPECT_EQ(f.write(data), data.size());
        return f.fileName();
    }
};

TEST_F(Manufacturing, DesktopAndHandoff) {
    file("handler.desktop", "[Desktop Entry]\nName=Print utility\nType=Application\nMimeType=model/3mf;\n");
    file("other.desktop", "[Desktop Entry]\nName=Text utility\nType=Application\nMimeType=text/plain;\n");
    auto handlers = exchange::desktopHandlers({dir.path()});
    ASSERT_EQ(handlers.size(), 1);
    EXPECT_EQ(handlers.front().name, "Print utility");

    auto part = std::make_shared<doc::PartModel>();
    int calls = 0;
    handlers.front().open = [&](const QString& path) {
        ++calls;
        QFile f(path);
        EXPECT_TRUE(path.endsWith(".3mf"));
        EXPECT_TRUE(f.open(QIODevice::ReadOnly));
        EXPECT_EQ(f.read(2), "PK");
        return false; // A refused hand-off leaves the user's preference unchanged.
    };
    EXPECT_FALSE(exchange::sendToSlicer(part.get(), nullptr, handlers.front()).isEmpty());
    EXPECT_EQ(calls, 0);
    part->bodies.emplace_back().shape = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
    EXPECT_FALSE(exchange::sendToSlicer(part.get(), nullptr, handlers.front()).isEmpty());
    assembly::AssemblyModel a;
    a.components.emplace_back().part = part;
    EXPECT_FALSE(exchange::sendToSlicer(nullptr, &a, handlers.front()).isEmpty());
    EXPECT_EQ(calls, 2);
}

TEST_F(Manufacturing, ReadersAndPersistence) {
    const QByteArray row = "1 2 3 0 0 1 10 20 30\n";
    const QByteArray header = " 1.0\nelement vertex 1\nproperty float x\nproperty float y\nproperty float z\n"
                              "property float nx\nproperty float ny\nproperty float nz\nproperty uchar red\n"
                              "property uchar green\nproperty uchar blue\nend_header\n";
    QByteArray binary = "ply\nformat binary_little_endian" + header;
    QDataStream out(&binary, QIODevice::Append);
    out.setByteOrder(QDataStream::LittleEndian);
    out.setFloatingPointPrecision(QDataStream::SinglePrecision);
    out << 1.f << 2.f << 3.f << 0.f << 0.f << 1.f << quint8(10) << quint8(20) << quint8(30);
    for (const auto& path : {file("a.xyz", row), file("a.ply", "ply\nformat ascii" + header + row),
                             file("b.ply", binary), file("a.pcd", "FIELDS x y z normal_x normal_y normal_z r g b\n"
                                                                  "POINTS 1\nDATA ascii\n" + row)}) {
        doc::PartModel m;
        m.scan = doc::readCloud(path);
        const auto saved = dir.filePath("part.blpart");
        ASSERT_TRUE(doc::savePart(m, saved));
        auto part = doc::loadPart(saved);
        ASSERT_TRUE(part.ok && part.model.scan);
        ASSERT_EQ(part.model.scan->points.size(), 1);
        const auto& s = part.model.scan->points.front();
        EXPECT_NEAR(s.point.Distance(gp_Pnt(1, 2, 3)), 0, 1e-8);
        EXPECT_DOUBLE_EQ(s.normal.Z(), 1);
        EXPECT_EQ(s.color, QColor(10, 20, 30));
        EXPECT_TRUE(part.model.bodies.empty());
    }
    EXPECT_THROW(doc::readCloud(file("bad.xyz", "nan 2 3\n")), std::runtime_error);
    EXPECT_THROW(doc::readCloud(file("bad.ply", binary.chopped(2))), std::runtime_error);
}

TEST_F(Manufacturing, BoardUnitsAndArcs) {
    for (bool inch : {false, true}) {
        const auto outline = file("profile.gbr",
            QByteArray("%TF.FileFunction,Profile,NP*%%FSLAX24Y24*%%MO") + (inch ? "IN" : "MM") +
            "*%G75*X0Y0D02*G01X20000Y0D01*G03X20000Y20000I0J10000D01*G01X0Y20000D01*X0Y0D01*M02*");
        const auto drill = file("holes.drl", inch ? "M48\nINCH,LZ,00.0000\nT01C0.1\n%\nT01\nX01Y01\nM30\n"
                                                  : "M48\nMETRIC,TZ,000.000\nT01C0.1\n%\nT01\nX1000Y1000\nM30\n");
        EXPECT_EQ(doc::boardLayer(outline), "Profile,NP");
        const auto s = doc::readBoard(outline, drill);
        const auto& c = s.curves();
        ASSERT_EQ(c.size(), 5);
        const double unit = inch ? 25.4 : 1;
        EXPECT_EQ(c[1].type, sketch::CurveType::Arc);
        EXPECT_NEAR(s.point(c[1].center)->x, 2 * unit, 1e-7);
        EXPECT_EQ(c.back().type, sketch::CurveType::Circle);
        EXPECT_NEAR(s.point(c.back().center)->y, unit, 1e-7);
        EXPECT_NEAR(c.back().radius, 0.05 * unit, 1e-7);
    }
}

TEST_F(Manufacturing, Registration) {
    auto m = bench::scannedBlock();
    auto c = bench::fitBlock(m);
    EXPECT_EQ(c.distances.size(), 100000);
    EXPECT_LT(c.maximum, 1e-6);
    EXPECT_NEAR(m.scan->points.front().point.Distance(gp_Pnt(.2, .2, 0)), 0, 1e-7);

    auto shifted = std::make_shared<doc::PointCloud>();
    for (int i = 0; i < 6; ++i) {
        gp_Pnt p(20.1, 20, 20);
        p.SetCoord(1 + i % 3, (i < 3 ? 0 : 40) + (i % 3 == 0 ? 0.1 : 0));
        shifted->points.push_back({p});
    }
    m.scan = shifted;
    const auto error = doc::compareCloud(m);
    EXPECT_NEAR(error.mean, 0.1 / 3, 1e-8);
    EXPECT_NEAR(error.rms, 0.1 / std::sqrt(3.), 1e-8);
    m.scan = doc::alignCloud(m, {}, 40);
    EXPECT_LT(doc::compareCloud(m).maximum, 1e-6);
}

TEST_F(Manufacturing, CurvedFaceAndInterior) {
    doc::PartModel model;
    model.bodies.emplace_back().shape = BRepPrimAPI_MakeCylinder(5, 20).Shape();
    auto cloud = std::make_shared<doc::PointCloud>();
    cloud->points.push_back({gp_Pnt(3, 4, 10)});
    cloud->points.push_back({gp_Pnt(0, 0, 10)});
    model.scan = cloud;
    const auto c = doc::compareCloud(model);
    EXPECT_NEAR(c.distances.front(), 0, 1e-7);
    EXPECT_NEAR(c.maximum, 5, 1e-7);
}

} // namespace
} // namespace bl
