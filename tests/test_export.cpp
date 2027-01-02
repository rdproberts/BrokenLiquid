#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Export.h"
#include "kernel/Import.h"
#include "kernel/ShapeInfo.h"
#include "kernel/StepAssembly.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <BinTools.hxx>
#include <Quantity_Color.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <gp.hxx>
#include <gp_Ax2.hxx>
#include <gp_Pln.hxx>

#include <QTemporaryDir>
#include <QXmlStreamReader>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <numbers>
#include <random>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace bl::kernel;
namespace doc = bl::doc;

namespace {

fs::path testDir() {
    const fs::path dir = fs::temp_directory_path() / "bl_tests" / "export";
    fs::create_directories(dir);
    return dir;
}

std::vector<char> readAll(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

std::uint32_t u32(const std::vector<char>& bytes, std::size_t offset) {
    std::uint32_t v = 0;
    std::memcpy(&v, bytes.data() + offset, 4);
    return v;
}

// A 40 x 20 x 10 block (red) and a pin of radius 3, height 12 (blue) beside it.
std::vector<ExportBody> sampleBodies(bool copies = false) {
    ExportBody block{"Block", BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape(), {0.8, 0.1, 0.1}};
    ExportBody pin{"Pin", BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(60, 10, 0), gp::DZ()), 3.0, 12.0).Shape(), {0.1, 0.2, 0.9}};
    if (copies) {
        block.shape = detachedCopy(block.shape);
        pin.shape = detachedCopy(pin.shape);
    }
    return {block, pin};
}

} // namespace

TEST(Export, FormatFromExtension) {
    EXPECT_EQ(exportFormatFor("a/part.STEP"), ExportFormat::Step);
    EXPECT_EQ(exportFormatFor("part.stp"), ExportFormat::Step);
    EXPECT_EQ(exportFormatFor("part.Stl"), ExportFormat::Stl);
    EXPECT_EQ(exportFormatFor("part.obj"), ExportFormat::Obj);
    EXPECT_EQ(exportFormatFor("part.glb"), ExportFormat::Glb);
    EXPECT_EQ(exportFormatFor("part.IGS"), ExportFormat::Iges);
    EXPECT_EQ(exportFormatFor("part.brep"), ExportFormat::Brep);
    EXPECT_EQ(importFormatFor("part.iges"), ImportFormat::Iges);
    EXPECT_EQ(importFormatFor("part.BRP"), ImportFormat::Brep);
    EXPECT_EQ(importFormatFor("part.stp"), ImportFormat::Step);
    EXPECT_EQ(importFormatFor("part.stl"), ImportFormat::Stl);
    EXPECT_EQ(importFormatFor("part.OBJ"), ImportFormat::Obj);
    EXPECT_EQ(importFormatFor("part.3mf"), ImportFormat::ThreeMf);
    EXPECT_FALSE(importFormatFor("part.glb").has_value());
    EXPECT_FALSE(isMeshFormat(ExportFormat::Iges));
    EXPECT_FALSE(isMeshFormat(ExportFormat::Brep));
    EXPECT_FALSE(exportFormatFor("part.gltf").has_value());
    EXPECT_FALSE(exportFormatFor("part").has_value());
    EXPECT_STREQ(exportExtension(ExportFormat::Glb), "glb");
    EXPECT_EQ(exportFormatFor("part.3MF"), ExportFormat::ThreeMf);
    EXPECT_STREQ(exportExtension(ExportFormat::ThreeMf), "3mf");
    EXPECT_TRUE(isMeshFormat(ExportFormat::ThreeMf));
    EXPECT_FALSE(isMeshFormat(ExportFormat::Step));
    EXPECT_TRUE(isMeshFormat(ExportFormat::Stl));
}

TEST(Export, NothingToExportFails) {
    const ExportResult r = exportBodies({}, testDir() / "empty.step", ExportFormat::Step);
    EXPECT_FALSE(r.ok);
    EXPECT_FALSE(r.error.empty());
}

TEST(Export, StepKeepsBodiesNamesAndColours) {
    const fs::path file = testDir() / "bodies.step";
    fs::remove(file);
    const ExportResult r = exportBodies(sampleBodies(), file, ExportFormat::Step);
    ASSERT_TRUE(r.ok) << r.error;

    const ImportResult back = importStep(file);
    ASSERT_TRUE(back.ok) << back.error;
    ASSERT_EQ(back.roots.size(), 2u);
    EXPECT_EQ(back.roots[0].name, "Block");
    EXPECT_EQ(back.roots[1].name, "Pin");
    EXPECT_NEAR(computeStats(back.roots[0].shape).volume, 8000.0, 1e-3);

    Quantity_Color color;
    ASSERT_TRUE(XCAFDoc_ColorTool::GetColor(back.roots[0].label, XCAFDoc_ColorSurf, color) ||
                XCAFDoc_ColorTool::GetColor(back.roots[0].label, XCAFDoc_ColorGen, color));
    double r_ = 0, g = 0, b = 0;
    color.Values(r_, g, b, Quantity_TOC_sRGB);
    EXPECT_NEAR(r_, 0.8, 0.01);
    EXPECT_NEAR(g, 0.1, 0.01);
    EXPECT_NEAR(b, 0.1, 0.01);
}

namespace {

// A block with a red top, a hole through it and a cavity inside, and a pin beside it.
std::vector<ExportBody> colouredBodies() {
    const TopoDS_Shape block = BRepPrimAPI_MakeBox(40.0, 20.0, 10.0).Shape();
    const TopoDS_Shape hole = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(20, 10, -1), gp::DZ()), 3.0, 12.0).Shape();
    const TopoDS_Shape cavity = BRepPrimAPI_MakeBox(gp_Pnt(4, 4, 3), 5.0, 5.0, 4.0).Shape();
    const TopoDS_Shape drilled = BRepAlgoAPI_Cut(block, hole).Shape();
    ExportBody body{"Block", TopExp_Explorer(BRepAlgoAPI_Cut(drilled, cavity).Shape(), TopAbs_SOLID).Current(), {0.2, 0.4, 0.6}, {}};
    for (TopExp_Explorer ex(body.shape, TopAbs_FACE); ex.More(); ex.Next()) {
        if (const auto plane = planeOfFace(TopoDS::Face(ex.Current())); plane && std::abs(plane->Location().Z() - 10.0) < 1e-9 && plane->Axis().Direction().Z() > 0.99) {
            body.faces.emplace_back(TopoDS::Face(ex.Current()), Rgb{0.9, 0.1, 0.1});
        }
    }
    const TopoDS_Shape pin = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(60, 0, 0), gp::DZ()), 5.0, 30.0).Shape();
    return {body, {"Pin", pin, {0.1, 0.7, 0.2}, {}}};
}

const double kBlockVolume = 40.0 * 20.0 * 10.0 - std::numbers::pi * 9.0 * 10.0 - 100.0;
const double kPinVolume = std::numbers::pi * 25.0 * 30.0;

void expectRgb(const Rgb& is, const Rgb& should) {
    for (size_t i = 0; i < 3; ++i) {
        EXPECT_NEAR(is[i], should[i], 0.01) << i;
    }
}

// What came back from a file with names and colours.
void expectColouredBodies(const ImportResult& back) {
    ASSERT_TRUE(back.ok) << back.error;
    ASSERT_EQ(back.roots.size(), 2u);
    const ImportedRoot& block = computeStats(back.roots[0].shape).volume < 3000.0 ? back.roots[1] : back.roots[0];
    const ImportedRoot& pin = &block == &back.roots[0] ? back.roots[1] : back.roots[0];
    EXPECT_EQ(block.shape.ShapeType(), TopAbs_SOLID);
    EXPECT_EQ(pin.shape.ShapeType(), TopAbs_SOLID);
    EXPECT_NEAR(computeStats(block.shape).volume, kBlockVolume, 0.01);
    EXPECT_NEAR(computeStats(pin.shape).volume, kPinVolume, 0.01);
    ASSERT_TRUE(block.colors.all.has_value());
    expectRgb(*block.colors.all, {0.2, 0.4, 0.6});
    ASSERT_EQ(block.colors.faces.size(), 1u);
    expectRgb(block.colors.faces[0].second, {0.9, 0.1, 0.1});
    EXPECT_NEAR(signatureOf(block.colors.faces[0].first).centroid.Z(), 10.0, 1e-6);
    ASSERT_TRUE(pin.colors.all.has_value());
    expectRgb(*pin.colors.all, {0.1, 0.7, 0.2});
}

} // namespace

TEST(Export, StepKeepsFaceColours) {
    const fs::path file = testDir() / "face colours.step";
    const ExportResult r = exportBodies(colouredBodies(), file, ExportFormat::Step);
    ASSERT_TRUE(r.ok) << r.error;
    expectColouredBodies(importFile(file));
}

TEST(Export, IgesComesBackAsSolidsWithColours) {
    const fs::path file = testDir() / fs::path(u8"gr\u00f6\u00dfe \u6d4b.igs"); // a name outside the code page
    const ExportResult r = exportBodies(colouredBodies(), file, ExportFormat::Iges);
    ASSERT_TRUE(r.ok) << r.error;
    ASSERT_TRUE(fs::exists(file));
    if (const std::string user = qEnvironmentVariable("USERNAME").toStdString(); !user.empty()) {
        const std::vector<char> bytes = readAll(file);
        const std::string head(bytes.begin(), bytes.begin() + static_cast<std::ptrdiff_t>(std::min<size_t>(bytes.size(), 640)));
        EXPECT_EQ(head.find(std::string("H") + user + ","), std::string::npos); // nobody's name goes out with a model
    }
    expectColouredBodies(importFile(file));
}

TEST(Export, BrepComesBackExactly) {
    for (const bool binary : {false, true}) {
        const fs::path file = testDir() / (binary ? "bodies.brp" : "bodies.brep");
        if (binary) {
            TopoDS_Compound all;
            BRep_Builder builder;
            builder.MakeCompound(all);
            for (const ExportBody& b : colouredBodies()) {
                builder.Add(all, b.shape);
            }
            std::ofstream out(file, std::ios::binary | std::ios::trunc);
            BinTools::Write(all, out);
        } else {
            ASSERT_TRUE(exportBodies(colouredBodies(), file, ExportFormat::Brep).ok);
        }
        const ImportResult back = importFile(file);
        ASSERT_TRUE(back.ok) << back.error;
        ASSERT_EQ(back.roots.size(), 2u);
        EXPECT_NEAR(computeStats(back.roots[0].shape).volume, kBlockVolume, 1e-6);
        EXPECT_NEAR(computeStats(back.roots[1].shape).volume, kPinVolume, 1e-6);
        EXPECT_TRUE(back.roots[0].colors.empty());
    }
}

TEST(Export, ImportedColoursStayWithThePart) {
    const fs::path file = testDir() / "kept.step";
    ASSERT_TRUE(exportBodies(colouredBodies(), file, ExportFormat::Step).ok);
    doc::PartModel m;
    ASSERT_EQ(doc::addImported(m, importFile(file), QString::fromStdWString(file.wstring())), 2);
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 2u);
    ASSERT_EQ(m.bodies[0].faceColors.size(), 1u);
    m.bodies[1].name = QStringLiteral("Axle");
    // A saved and opened part has them, also while the bodies are rolled back.
    m.rollback = 1;
    doc::rebuild(m);
    ASSERT_EQ(m.bodies.size(), 1u);
    const QString saved = QString::fromStdWString((testDir() / "kept.blpart").wstring());
    QString error;
    ASSERT_TRUE(doc::savePart(m, saved, &error)) << error.toStdString();
    doc::LoadedPart loaded = doc::loadPart(saved);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    loaded.model.rollback = -1;
    doc::rebuild(loaded.model);
    ASSERT_EQ(loaded.model.bodies.size(), 2u);
    EXPECT_EQ(loaded.model.bodies[1].name, QStringLiteral("Axle"));
    EXPECT_TRUE(loaded.model.awayBodies.empty());
    const doc::Body& block = loaded.model.bodies[0];
    ASSERT_TRUE(block.color.has_value());
    expectRgb(doc::exportColor(block, {}), {0.2, 0.4, 0.6});
    const auto faces = doc::coloredFaces(block);
    ASSERT_EQ(faces.size(), 1u);
    EXPECT_NEAR(signatureOf(faces[0].first).centroid.Z(), 10.0, 1e-6);
    ASSERT_TRUE(loaded.model.bodies[1].color.has_value());
    expectRgb(doc::exportColor(loaded.model.bodies[1], {}), {0.1, 0.7, 0.2});
}

TEST(Export, APartsColourIsExported) {
    doc::Body plain;
    doc::PartModel part;
    part.color = QColor(255, 0, 0);
    EXPECT_NEAR(doc::exportColor(plain, part)[0], 1.0, 1e-6);
    plain.color = QColor(0, 255, 0);
    EXPECT_NEAR(doc::exportColor(plain, part)[0], 0.0, 1e-6);
}

TEST(Export, BinaryStlHasEveryTriangle) {
    const fs::path file = testDir() / "box.stl";
    std::vector<ExportBody> box{{"Box", detachedCopy(BRepPrimAPI_MakeBox(10.0, 10.0, 10.0).Shape()), {}}};
    const ExportResult r = exportBodies(box, file, ExportFormat::Stl);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_EQ(r.triangles, 12u); // 6 faces x 2
    const std::vector<char> bytes = readAll(file);
    ASSERT_EQ(bytes.size(), 84u + 50u * 12u); // 80-byte header, count, 50 bytes a triangle
    EXPECT_EQ(u32(bytes, 80), 12u);
}

TEST(Export, AsciiStl) {
    const fs::path file = testDir() / "box_ascii.stl";
    std::vector<ExportBody> box{{"Box", detachedCopy(BRepPrimAPI_MakeBox(10.0, 10.0, 10.0).Shape()), {}}};
    ExportOptions options;
    options.stlAscii = true;
    ASSERT_TRUE(exportBodies(box, file, ExportFormat::Stl, options).ok);
    const std::vector<char> bytes = readAll(file);
    EXPECT_EQ(std::string(bytes.begin(), bytes.begin() + 5), "solid");
}

TEST(Export, MeshQualityChangesTriangleCount) {
    const TopoDS_Shape pin = BRepPrimAPI_MakeCylinder(10.0, 20.0).Shape();
    ExportOptions coarse, fine;
    coarse.quality = MeshQuality::Coarse;
    fine.quality = MeshQuality::Fine;
    const ExportResult a = exportBodies({{"Pin", detachedCopy(pin), {}}}, testDir() / "coarse.stl", ExportFormat::Stl, coarse);
    const ExportResult b = exportBodies({{"Pin", detachedCopy(pin), {}}}, testDir() / "fine.stl", ExportFormat::Stl, fine);
    ASSERT_TRUE(a.ok && b.ok);
    EXPECT_GT(b.triangles, a.triangles * 2);
    EXPECT_LT(meshTolerance(pin, MeshQuality::Fine).linear, meshTolerance(pin, MeshQuality::Coarse).linear);
}

TEST(Export, ObjWritesMaterials) {
    const fs::path file = testDir() / "bodies.obj";
    fs::remove(file);
    fs::remove(testDir() / "bodies.mtl");
    const ExportResult r = exportBodies(sampleBodies(true), file, ExportFormat::Obj);
    ASSERT_TRUE(r.ok) << r.error;
    EXPECT_GT(r.triangles, 12u);
    const std::vector<char> bytes = readAll(file);
    const std::string text(bytes.begin(), bytes.end());
    EXPECT_NE(text.find("\nv "), std::string::npos);
    EXPECT_NE(text.find("\nf "), std::string::npos);
    EXPECT_NE(text.find("mtllib"), std::string::npos);
    EXPECT_TRUE(fs::exists(testDir() / "bodies.mtl"));
}

// A 3MF file is a zip of a model in XML; each body is one closed mesh that a slicer takes as it is:
// every edge is shared by exactly two triangles, which run round it in opposite directions, and the
// triangles face outwards (the volume enclosed is positive).
TEST(Export, ThreeMfHasClosedMeshes) {
    const fs::path file = testDir() / "bodies.3mf";
    const ExportResult r = exportBodies(sampleBodies(true), file, ExportFormat::ThreeMf);
    ASSERT_TRUE(r.ok) << r.error;

    QZipReader zip(QString::fromStdU16String(file.u16string()));
    ASSERT_TRUE(zip.isReadable());
    EXPECT_FALSE(zip.fileData(QStringLiteral("[Content_Types].xml")).isEmpty());
    EXPECT_TRUE(zip.fileData(QStringLiteral("_rels/.rels")).contains("/3D/3dmodel.model"));
    const QByteArray model = zip.fileData(QStringLiteral("3D/3dmodel.model"));
    ASSERT_FALSE(model.isEmpty());

    struct Object {
        std::string name;
        int pindex = -1;
        std::vector<std::array<double, 3>> vertices;
        std::vector<std::array<int, 3>> triangles;
    };
    std::vector<Object> objects;
    std::vector<std::string> colours;
    QXmlStreamReader xml(model);
    std::string unit;
    while (!xml.atEnd()) {
        if (xml.readNext() != QXmlStreamReader::StartElement) {
            continue;
        }
        const auto a = xml.attributes();
        const auto name = xml.name();
        if (name == QLatin1String("model")) {
            unit = a.value("unit").toString().toStdString();
        } else if (name == QLatin1String("base")) {
            colours.push_back(a.value("displaycolor").toString().toStdString());
        } else if (name == QLatin1String("object")) {
            objects.push_back({a.value("name").toString().toStdString(), a.value("pindex").toInt(), {}, {}});
        } else if (name == QLatin1String("vertex")) {
            objects.back().vertices.push_back({a.value("x").toDouble(), a.value("y").toDouble(), a.value("z").toDouble()});
        } else if (name == QLatin1String("triangle")) {
            objects.back().triangles.push_back({a.value("v1").toInt(), a.value("v2").toInt(), a.value("v3").toInt()});
        }
    }
    ASSERT_FALSE(xml.hasError()) << xml.errorString().toStdString();
    EXPECT_EQ(unit, "millimeter");
    ASSERT_EQ(objects.size(), 2u);
    EXPECT_EQ(objects[0].name, "Block");
    EXPECT_EQ(objects[1].name, "Pin");
    ASSERT_EQ(colours.size(), 2u);
    EXPECT_EQ(colours[objects[0].pindex], "#CC1A1A");

    const double expected[] = {40.0 * 20.0 * 10.0, std::numbers::pi * 9.0 * 12.0};
    for (std::size_t o = 0; o < objects.size(); ++o) {
        const Object& object = objects[o];
        std::map<std::pair<int, int>, int> directed;
        double volume = 0.0;
        for (const auto& t : object.triangles) {
            for (int i = 0; i < 3; ++i) {
                ++directed[{t[i], t[(i + 1) % 3]}];
            }
            const auto& p = object.vertices[t[0]];
            const auto& q = object.vertices[t[1]];
            const auto& s = object.vertices[t[2]];
            volume += (p[0] * (q[1] * s[2] - q[2] * s[1]) - p[1] * (q[0] * s[2] - q[2] * s[0]) + p[2] * (q[0] * s[1] - q[1] * s[0])) / 6.0;
        }
        int open = 0;
        for (const auto& [edge, count] : directed) {
            const auto back = directed.find({edge.second, edge.first});
            if (count != 1 || back == directed.end() || back->second != 1) {
                ++open;
            }
        }
        EXPECT_EQ(open, 0) << object.name;
        EXPECT_NEAR(volume, expected[o], expected[o] * 0.02) << object.name;
    }
}

// Meshes come back as solids: the block's triangles in one plane make one face again, so the block has
// six; the pin is round, its many faces enclose about the same volume.
TEST(Export, MeshesComeBackAsSolids) {
    for (const ExportFormat format : {ExportFormat::Stl, ExportFormat::Obj, ExportFormat::ThreeMf}) {
        SCOPED_TRACE(exportExtension(format));
        const fs::path file = testDir() / (std::string("round-trip.") + exportExtension(format));
        ASSERT_TRUE(exportBodies(sampleBodies(true), file, format).ok);
        const ImportResult in = importFile(file);
        ASSERT_TRUE(in.ok) << in.error;
        std::vector<TopoDS_Shape> solids;
        for (const ImportedRoot& root : in.roots) {
            for (TopExp_Explorer ex(root.shape, TopAbs_SOLID); ex.More(); ex.Next()) {
                solids.push_back(ex.Current());
            }
        }
        // STL has the two bodies in one mesh, which falls apart into its two solids.
        ASSERT_EQ(solids.size(), 2u);
        std::sort(solids.begin(), solids.end(), [](const TopoDS_Shape& a, const TopoDS_Shape& b) {
            return massProperties(a, 0).volume > massProperties(b, 0).volume;
        });
        EXPECT_NEAR(massProperties(solids[0], 0).volume, 8000.0, 1.0);
        int faces = 0;
        for (TopExp_Explorer ex(solids[0], TopAbs_FACE); ex.More(); ex.Next()) {
            ++faces;
        }
        EXPECT_EQ(faces, 6);
        EXPECT_NEAR(massProperties(solids[1], 0).volume, std::numbers::pi * 9.0 * 12.0, 339.3 * 0.02);
        if (format != ExportFormat::Stl) {
            EXPECT_EQ(in.roots.front().name, "Block");
        }
        if (format == ExportFormat::ThreeMf) {
            ASSERT_TRUE(in.roots.front().colors.all.has_value());
            EXPECT_NEAR((*in.roots.front().colors.all)[0], 0.8, 0.01);
        }
    }
}

// A mesh that is not closed is still a body: a shell, not a solid.
TEST(Export, AnOpenMeshIsAShell) {
    const fs::path file = testDir() / "open.obj";
    std::ofstream(file) << "o Sheet\nv 0 0 0\nv 10 0 0\nv 10 10 0\nv 0 10 0\nf 1 2 3 4\n";
    const ImportResult in = importFile(file);
    ASSERT_TRUE(in.ok) << in.error;
    ASSERT_EQ(in.roots.size(), 1u);
    EXPECT_EQ(TopExp_Explorer(in.roots[0].shape, TopAbs_SOLID).More(), false);
    int faces = 0;
    for (TopExp_Explorer ex(in.roots[0].shape, TopAbs_FACE); ex.More(); ex.Next()) {
        ++faces;
    }
    EXPECT_EQ(faces, 1); // the two triangles of the square, as one face
}

TEST(Export, ADamagedMeshFailsWithAMessage) {
    const fs::path obj = testDir() / "damaged.obj";
    std::ofstream(obj) << "v 0 0 0\nv 1 0 0\nf 1 2 7\n";
    const ImportResult a = importFile(obj);
    EXPECT_FALSE(a.ok);
    EXPECT_NE(a.error.find("not a vertex"), std::string::npos) << a.error;
    const fs::path threeMf = testDir() / "damaged.3mf";
    std::ofstream(threeMf, std::ios::binary) << "PK this is not a zip";
    const ImportResult b = importFile(threeMf);
    EXPECT_FALSE(b.ok);
    EXPECT_FALSE(b.error.empty());
}

TEST(Export, GlbIsValidGltf) {
    const fs::path file = testDir() / "bodies.glb";
    const ExportResult r = exportBodies(sampleBodies(true), file, ExportFormat::Glb);
    ASSERT_TRUE(r.ok) << r.error;

    const std::vector<char> bytes = readAll(file);
    ASSERT_GE(bytes.size(), 28u);
    EXPECT_EQ(u32(bytes, 0), 0x46546C67u); // "glTF"
    EXPECT_EQ(u32(bytes, 4), 2u);
    EXPECT_EQ(u32(bytes, 8), bytes.size());
    const std::uint32_t jsonLength = u32(bytes, 12);
    EXPECT_EQ(u32(bytes, 16), 0x4E4F534Au); // "JSON"
    EXPECT_EQ(jsonLength % 4, 0u);
    const std::size_t binHeader = 20 + jsonLength;
    const std::uint32_t binLength = u32(bytes, binHeader);
    EXPECT_EQ(u32(bytes, binHeader + 4), 0x004E4942u); // "BIN"
    EXPECT_EQ(binHeader + 8 + binLength, bytes.size());

    const auto gltf = nlohmann::json::parse(std::string(bytes.data() + 20, jsonLength));
    EXPECT_EQ(gltf["asset"]["version"], "2.0");
    ASSERT_EQ(gltf["meshes"].size(), 2u);
    ASSERT_EQ(gltf["materials"].size(), 2u);
    EXPECT_EQ(gltf["nodes"][0]["children"].size(), 2u);
    EXPECT_EQ(gltf["nodes"][1]["name"], "Block");
    EXPECT_LE(gltf["buffers"][0]["byteLength"].get<std::size_t>(), binLength);

    // The block's positions span its size in millimetres (the root node scales to metres).
    const auto& block = gltf["accessors"][gltf["meshes"][0]["primitives"][0]["attributes"]["POSITION"].get<int>()];
    EXPECT_NEAR(block["max"][0].get<double>() - block["min"][0].get<double>(), 40.0, 1e-4);
    EXPECT_NEAR(block["max"][2].get<double>() - block["min"][2].get<double>(), 10.0, 1e-4);
    EXPECT_DOUBLE_EQ(gltf["nodes"][0]["scale"][0].get<double>(), 0.001);

    // Every index refers to a vertex of its mesh, and there are whole triangles.
    std::size_t triangles = 0;
    for (const auto& mesh : gltf["meshes"]) {
        const auto& primitive = mesh["primitives"][0];
        const auto& indices = gltf["accessors"][primitive["indices"].get<int>()];
        const auto& positions = gltf["accessors"][primitive["attributes"]["POSITION"].get<int>()];
        const auto& view = gltf["bufferViews"][indices["bufferView"].get<int>()];
        const std::size_t count = indices["count"];
        ASSERT_EQ(count % 3, 0u);
        triangles += count / 3;
        const std::size_t vertexCount = positions["count"];
        const std::size_t offset = binHeader + 8 + view["byteOffset"].get<std::size_t>();
        for (std::size_t i = 0; i < count; ++i) {
            ASSERT_LT(u32(bytes, offset + 4 * i), vertexCount);
        }
    }
    EXPECT_EQ(triangles, r.triangles);
}

namespace {

// A 3MF file of `model` (the XML), with the parts a 3MF file has besides.
void writeThreeMf(const fs::path& file, const QByteArray& model) {
    QZipWriter zip(QString::fromStdU16String(file.u16string()));
    zip.addFile(QStringLiteral("[Content_Types].xml"),
                "<?xml version=\"1.0\"?><Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\">"
                "<Default Extension=\"model\" ContentType=\"application/vnd.ms-package.3dmanufacturing-3dmodel+xml\"/></Types>");
    zip.addFile(QStringLiteral("3D/3dmodel.model"), model);
    zip.close();
}

QByteArray unzippedModel(const fs::path& file) {
    QZipReader zip(QString::fromStdU16String(file.u16string()));
    return zip.fileData(QStringLiteral("3D/3dmodel.model"));
}

// Two openings of one face with a corner in common. The writer has to part them, or the solid does not
// come back whole.
TEST(Export, OpeningsThatShareACorner) {
    const auto corner = [](double x, double y) { return BRepBuilderAPI_MakeVertex(gp_Pnt(x, y, 0)).Vertex(); };
    const TopoDS_Vertex shared = corner(10, 10);
    const auto wire = [](const std::vector<TopoDS_Vertex>& corners) {
        BRepBuilderAPI_MakePolygon polygon;
        for (const TopoDS_Vertex& v : corners) {
            polygon.Add(v);
        }
        polygon.Close();
        return polygon.Wire();
    };
    BRepBuilderAPI_MakeFace face(gp_Pln(gp::XOY()), wire({corner(0, 0), corner(20, 0), corner(20, 20), corner(0, 20)}));
    face.Add(wire({shared, corner(5, 5), corner(5, 15)}));
    face.Add(wire({shared, corner(15, 15), corner(15, 5)}));
    const TopoDS_Shape solid = BRepPrimAPI_MakePrism(face.Face(), gp_Vec(0, 0, 2)).Shape();
    ASSERT_NEAR(bl::kernel::shapeVolume(solid), 2 * (400 - 2 * 25), 1e-6);

    QTemporaryDir dir;
    const auto path = dir.filePath("corner.step").toStdWString();
    ASSERT_TRUE(bl::kernel::exportBodies({{.name = "Plate", .shape = solid}}, path, bl::kernel::ExportFormat::Step).ok);
    const auto back = bl::kernel::importFile(path);
    ASSERT_TRUE(back.ok) << back.error;
    const auto parts = bl::kernel::assemblyOf(back).parts;
    ASSERT_EQ(parts.size(), 1u);
    EXPECT_NEAR(bl::kernel::shapeVolume(parts.front().shape), 2 * (400 - 2 * 25), 1e-6);
}

} // namespace

// Objects made of copies of objects made of copies: the triangles they come to are counted, and
// too many fail at once.
TEST(Export, ThreeMfCopiesOfCopiesAreCounted) {
    QByteArray model = "<?xml version=\"1.0\"?><model unit=\"millimeter\" "
                       "xmlns=\"http://schemas.microsoft.com/3dmanufacturing/core/2015/02\"><resources>"
                       "<object id=\"1\" type=\"model\"><mesh><vertices><vertex x=\"0\" y=\"0\" z=\"0\"/>"
                       "<vertex x=\"1\" y=\"0\" z=\"0\"/><vertex x=\"0\" y=\"1\" z=\"0\"/></vertices><triangles>"
                       "<triangle v1=\"0\" v2=\"1\" v3=\"2\"/></triangles></mesh></object>";
    for (int level = 2; level <= 9; ++level) { // 10 copies of the one before, eight times over
        model += "<object id=\"" + QByteArray::number(level) + "\" type=\"model\"><components>";
        for (int i = 0; i < 10; ++i) {
            model += "<component objectid=\"" + QByteArray::number(level - 1) + "\" transform=\"1 0 0 0 1 0 0 0 1 " +
                     QByteArray::number(i * 2) + " 0 0\"/>";
        }
        model += "</components></object>";
    }
    model += "</resources><build><item objectid=\"9\"/></build></model>";
    const fs::path file = testDir() / "copies.3mf";
    writeThreeMf(file, model);
    const auto start = std::chrono::steady_clock::now();
    const ImportResult in = importFile(file);
    EXPECT_FALSE(in.ok);
    EXPECT_NE(in.error.find("triangles"), std::string::npos) << in.error;
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(5));
}

// Meshes damaged in many seeded ways: each is read, or refused with a message.
TEST(Export, DamagedMeshesFailCleanly) {
    std::vector<ExportBody> block = sampleBodies(true);
    block.resize(1); // a few triangles: each copy is quick to read
    const char* const values[] = {"nan", "inf", "-inf", "1e308", "-1e308", "1e13", "-1", "0", "",
                                  "x",   "7",   "-7",   "99999", "2147483648", "1e-300"};
    std::mt19937 rng(20261209u);
    const auto pick = [&rng](std::size_t n) { return std::uniform_int_distribution<std::size_t>(0, n - 1)(rng); };
    const auto start = std::chrono::steady_clock::now();
    int read = 0, refused = 0;
    for (const ExportFormat format : {ExportFormat::Obj, ExportFormat::Stl, ExportFormat::ThreeMf}) {
        SCOPED_TRACE(exportExtension(format));
        const fs::path original = testDir() / (std::string("whole.") + exportExtension(format));
        ASSERT_TRUE(exportBodies(block, original, format).ok);
        const std::vector<char> bytes = readAll(original);
        const QByteArray model = format == ExportFormat::ThreeMf ? unzippedModel(original) : QByteArray();
        for (int round = 0; round < 25; ++round) {
            SCOPED_TRACE(round);
            const fs::path file = testDir() / (std::string("damaged.") + exportExtension(format));
            if (format == ExportFormat::Stl) { // binary: bytes changed, or cut off
                std::vector<char> damaged = bytes;
                if (round % 5 == 0) {
                    damaged.resize(pick(damaged.size()));
                }
                for (std::size_t c = 1 + pick(8); c > 0 && !damaged.empty(); --c) {
                    damaged[pick(damaged.size())] = static_cast<char>(pick(256));
                }
                std::ofstream(file, std::ios::binary).write(damaged.data(), static_cast<std::streamsize>(damaged.size()));
            } else {
                // Text: a number or a word swapped for another, or a line dropped or doubled.
                std::string text = format == ExportFormat::Obj ? std::string(bytes.begin(), bytes.end()) : model.toStdString();
                for (std::size_t c = 1 + pick(3); c > 0; --c) {
                    std::vector<std::size_t> starts; // of numbers
                    for (std::size_t i = 0; i < text.size(); ++i) {
                        const bool digit = (text[i] >= '0' && text[i] <= '9') || text[i] == '-';
                        if (digit && (i == 0 || text[i - 1] == ' ' || text[i - 1] == '"' || text[i - 1] == '\n')) {
                            starts.push_back(i);
                        }
                    }
                    if (starts.empty()) {
                        break;
                    }
                    const std::size_t at = starts[pick(starts.size())];
                    const std::size_t end = text.find_first_of(" \"\n/", at);
                    if (pick(4) == 0) { // a whole line
                        const std::size_t from = text.rfind('\n', at) + 1;
                        const std::size_t to = text.find('\n', at);
                        const std::string line = text.substr(from, to == std::string::npos ? std::string::npos : to - from + 1);
                        text.replace(from, line.size(), pick(2) ? line + line : std::string());
                    } else {
                        text.replace(at, (end == std::string::npos ? text.size() : end) - at, values[pick(std::size(values))]);
                    }
                }
                if (format == ExportFormat::Obj) {
                    std::ofstream(file, std::ios::binary) << text;
                } else {
                    writeThreeMf(file, QByteArray::fromStdString(text));
                }
            }
            const ImportResult in = importFile(file);
            if (in.ok) {
                ++read;
                EXPECT_FALSE(in.roots.empty());
            } else {
                ++refused;
                EXPECT_FALSE(in.error.empty());
            }
        }
    }
    EXPECT_GT(read, 5);
    EXPECT_GT(refused, 5);
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(60));
}
