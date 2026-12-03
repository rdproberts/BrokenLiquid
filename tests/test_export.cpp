#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Export.h"
#include "kernel/Import.h"
#include "kernel/ShapeInfo.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRep_Builder.hxx>
#include <BinTools.hxx>
#include <Quantity_Color.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <XCAFDoc_ColorTool.hxx>
#include <gp.hxx>
#include <gp_Ax2.hxx>

#include <nlohmann/json.hpp>

#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <numbers>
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
    EXPECT_FALSE(importFormatFor("part.stl").has_value());
    EXPECT_FALSE(isMeshFormat(ExportFormat::Iges));
    EXPECT_FALSE(isMeshFormat(ExportFormat::Brep));
    EXPECT_FALSE(exportFormatFor("part.gltf").has_value());
    EXPECT_FALSE(exportFormatFor("part").has_value());
    EXPECT_STREQ(exportExtension(ExportFormat::Glb), "glb");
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
    if (const char* user = std::getenv("USERNAME")) {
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
    EXPECT_NEAR(doc::exportColor(plain, QColor(255, 0, 0))[0], 1.0, 1e-6);
    plain.color = QColor(0, 255, 0);
    EXPECT_NEAR(doc::exportColor(plain, QColor(255, 0, 0))[0], 0.0, 1e-6);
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
