// Malformed native files must fail cleanly, never crash (PLAN.md 11.1, fuzz). A part, an assembly
// and a drawing with a bit of everything are saved, their model.json damaged in many seeded ways
// (values of the wrong kind, extreme numbers, missing keys, ids swapped for other ids, bytes
// flipped or cut off), and each damaged file opened: it either fails with a reason, or opens,
// rebuilds and saves again (a drawing is also exported).

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/Bom.h"
#include "bench/BenchAssemblies.h"
#include "bench/CircuitFixture.h"
#include "board/BoardDocument.h"
#include "board/DesignFile.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "drawing/AutoDrawing.h"
#include "drawing/Display.h"
#include "drawing/DrawingFile.h"
#include "drawing/DrawingRebuild.h"
#include "drawing/Output.h"
#include "electrical/WiringDocument.h"
#include "kernel/Naming.h"
#include "sketch/Geometry.h"

#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QTemporaryDir>
#include <QtCore/private/qzipreader_p.h>
#include <QtCore/private/qzipwriter_p.h>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <functional>
#include <iterator>
#include <random>
#include <string>
#include <vector>

using namespace bl;
using nlohmann::json;

namespace {

// A plate with a hole patterned along it, a reference plane, a fillet and an equation.
doc::PartModel samplePart() {
    doc::PartModel m;
    auto addSketch = [&m](const QString& name, const std::function<void(sketch::Sketch&)>& draw) {
        doc::SketchFeature s;
        s.name = s.planeName = name;
        s.plane = doc::standardPlane(0);
        draw(s.sketch);
        doc::Feature entry;
        entry.id = s.id;
        entry.type = doc::FeatureType::Sketch;
        m.features.push_back(entry);
        m.sketches.push_back(std::move(s));
        return entry.id;
    };
    const QUuid base = addSketch(QStringLiteral("Sketch1"), [](sketch::Sketch& s) {
        const auto lines = sketch::addRectangle(s, {0, 0}, {80, 30});
        s.addDimension(sketch::ConstraintType::Distance, {lines[0]});
    });
    doc::Feature plate;
    plate.type = doc::FeatureType::Extrude;
    plate.name = QStringLiteral("Extrude1");
    plate.body = QUuid::createUuid();
    plate.extrude.sketch = base;
    plate.extrude.depth = 8.0;
    m.features.push_back(plate);

    const QUuid hole = addSketch(QStringLiteral("Sketch2"), [](sketch::Sketch& s) { s.addCircle(10, 15, 3); });
    doc::Feature cut;
    cut.type = doc::FeatureType::Extrude;
    cut.name = QStringLiteral("ExtrudeCut1");
    cut.extrude.sketch = hole;
    cut.extrude.cut = true;
    cut.extrude.end = doc::EndCondition::ThroughAll;
    m.features.push_back(cut);

    doc::Feature pattern;
    pattern.type = doc::FeatureType::Pattern;
    pattern.name = QStringLiteral("LinearPattern1");
    pattern.pattern.features = {cut.id};
    pattern.pattern.direction.standard = 0;
    pattern.pattern.spacing = 15.0;
    pattern.pattern.count = 4;
    m.features.push_back(pattern);

    doc::Feature plane;
    plane.type = doc::FeatureType::Plane;
    plane.name = QStringLiteral("Plane1");
    m.features.push_back(plane);

    doc::rebuild(m);
    doc::Feature fillet;
    fillet.type = doc::FeatureType::Fillet;
    fillet.name = QStringLiteral("Fillet1");
    fillet.fillet.radius = 1.0;
    for (TopExp_Explorer it(m.bodies.front().shape, TopAbs_EDGE); it.More() && fillet.fillet.edges.size() < 2; it.Next()) {
        const kernel::EdgeRef ref = kernel::edgeReferenceTo(m.bodies.front().named, TopoDS::Edge(it.Current()));
        if (!ref.face1.empty() && ref.face1.find("Side") != std::string::npos && ref.face2.find("Side") != std::string::npos) {
            fillet.fillet.edges.push_back(ref);
        }
    }
    m.features.push_back(fillet);

    doc::Equation eq;
    eq.target = QStringLiteral("Sketch1.D1");
    eq.expression = QStringLiteral("80 mm");
    m.equations.push_back(eq);
    doc::rebuild(m);
    return m;
}

struct Container {
    std::vector<std::pair<QString, QByteArray>> files; // everything but model.json
    json model;
};

Container read(const QString& path) {
    Container c;
    QZipReader zip(path);
    for (const QZipReader::FileInfo& info : zip.fileInfoList()) {
        if (!info.isFile) {
            continue;
        }
        if (info.filePath == QLatin1String("model.json")) {
            c.model = json::parse(zip.fileData(info.filePath).toStdString());
        } else {
            c.files.emplace_back(info.filePath, zip.fileData(info.filePath));
        }
    }
    return c;
}

void write(const QString& path, const Container& c, const QByteArray& model) {
    QZipWriter zip(path);
    for (const auto& [name, bytes] : c.files) {
        zip.addFile(name, bytes);
    }
    zip.addFile(QStringLiteral("model.json"), model);
    zip.close();
}

void collect(json& j, std::vector<json*>& out) {
    out.push_back(&j);
    if (j.is_object()) {
        for (auto& item : j.items()) {
            collect(item.value(), out);
        }
    } else if (j.is_array()) {
        for (json& v : j) {
            collect(v, out);
        }
    }
}

// One structural change at a random place in the tree.
void damage(json& root, std::mt19937& rng) {
    std::vector<json*> nodes;
    collect(root, nodes);
    auto pick = [&rng](size_t n) { return std::uniform_int_distribution<size_t>(0, n - 1)(rng); };
    json& n = *nodes[1 + pick(nodes.size() - 1)];
    static const double numbers[] = {0.0, -1.0, 1.0, -1e9, 1e9, 1e300, -1e300, 0.5, 1e-300, 2147483647.0, -2147483648.0, 4294967296.0};
    switch (pick(10)) {
    case 0: n = nullptr; break;
    case 1: n = numbers[pick(std::size(numbers))]; break;
    case 2: n = "x"; break;
    case 3: n = json::array(); break;
    case 4: n = json::object(); break;
    case 5: n = true; break;
    case 6: // another value of the same tree (ids swapped for other ids, a sketch for a feature)
        n = *nodes[1 + pick(nodes.size() - 1)];
        break;
    case 7:
        if (n.is_array() && !n.empty()) {
            if (pick(2) == 0) {
                n.erase(pick(n.size()));
            } else {
                n.push_back(n[pick(n.size())]);
            }
        }
        break;
    case 8:
        if (n.is_object() && !n.empty()) {
            auto it = n.begin();
            std::advance(it, static_cast<long>(pick(n.size())));
            n.erase(it);
        }
        break;
    default:
        if (n.is_number()) {
            n = n.get<double>() * (pick(2) == 0 ? -1.0 : 1e6);
        }
        break;
    }
}

// Opens the file; what opens must rebuild and save again.
void openPart(const QString& path, const QString& again) {
    doc::LoadedPart loaded = doc::loadPart(path);
    if (!loaded.ok) {
        EXPECT_FALSE(loaded.error.isEmpty());
        EXPECT_FALSE(loaded.error.contains(QLatin1String("json.exception"))) << loaded.error.toStdString(); // words, not the library's
        return;
    }
    doc::rebuild(loaded.model);
    doc::rebuild(loaded.model); // and again, from what it built
    QString error;
    doc::savePart(loaded.model, again, &error);
}

// Opened as the app opens it: its parts read, its mates solved; then its bill of materials, saved again.
void openAssembly(const QString& path, const QString& again) {
    assembly::LoadedAssembly loaded = assembly::loadAssembly(path);
    if (!loaded.ok) {
        EXPECT_FALSE(loaded.error.isEmpty());
        EXPECT_FALSE(loaded.error.contains(QLatin1String("json.exception"))) << loaded.error.toStdString(); // words, not the library's
        return;
    }
    assembly::PartCache cache;
    const assembly::AssemblyDocument opened(QStringLiteral("damaged"), std::move(loaded.model), cache, path);
    assembly::AssemblyModel model = opened.model();
    assembly::solve(model);
    assembly::billOfMaterials(model, assembly::BomKind::TopLevel);
    assembly::billOfMaterials(model, assembly::BomKind::PartsOnly);
    QString error;
    assembly::saveAssembly(model, again, &error);
}

// Texts in drawings need the platform's fonts.
void needFonts() {
    if (!QCoreApplication::instance()) {
        static int argc = 1;
        static char name[] = "bl_tests";
        static char* argv[] = {name, nullptr};
        static auto* app = new QGuiApplication(argc, argv);
        (void)app;
    }
}

// Rebuilt twice, each sheet drawn for SVG and DXF, saved again.
void openDrawing(const QString& path, const QString& again) {
    drawing::LoadedDrawing loaded = drawing::loadDrawing(path);
    if (!loaded.ok) {
        EXPECT_FALSE(loaded.error.isEmpty());
        EXPECT_FALSE(loaded.error.contains(QLatin1String("json.exception"))) << loaded.error.toStdString(); // words, not the library's
        return;
    }
    assembly::PartCache cache;
    const QString folder = QFileInfo(path).absolutePath();
    drawing::rebuild(loaded.model, cache, folder);
    drawing::rebuild(loaded.model, cache, folder);
    for (const drawing::Sheet& sheet : loaded.model.sheets) {
        const drawing::Display display = drawing::displayOf(loaded.model, sheet, QStringLiteral("damaged"));
        drawing::svgOf(display);
        drawing::dxfOf(display);
    }
    QString error;
    drawing::saveDrawing(loaded.model, again, &error);
}

// Damages `good` in many seeded ways; `fuzz` does that to the model.json of `original` and has `use` open each copy
// (beside the original, so files it names by relative path are found). BL_FUZZ_ROUNDS and
// BL_FUZZ_SEED run a longer or different search locally.
void damageAll(const json& good, int defaultRounds, const std::function<void(const QByteArray&)>& use) {
    const QByteArray roundsEnv = qgetenv("BL_FUZZ_ROUNDS");
    const QByteArray seedEnv = qgetenv("BL_FUZZ_SEED");
    const int rounds = roundsEnv.isEmpty() ? defaultRounds : roundsEnv.toInt();
    std::mt19937 rng(seedEnv.isEmpty() ? 20261202u : seedEnv.toUInt());
    for (int round = 0; round < rounds; ++round) {
        json model = good;
        const int changes = 1 + static_cast<int>(rng() % 3);
        for (int k = 0; k < changes; ++k) {
            damage(model, rng);
        }
        SCOPED_TRACE("structural round " + std::to_string(round));
        use(QByteArray::fromStdString(model.dump()));
    }
    const std::string text = good.dump();
    for (int round = 0; round < rounds / 4; ++round) {
        std::string bytes = text;
        if (round % 2 == 0) {
            bytes.resize(rng() % bytes.size()); // cut off
        } else {
            for (int k = 0; k < 4; ++k) {
                bytes[rng() % bytes.size()] = static_cast<char>(rng() % 256); // flipped
            }
        }
        SCOPED_TRACE("byte round " + std::to_string(round));
        use(QByteArray::fromStdString(bytes));
    }
}

void fuzz(const QString& original, int defaultRounds, const std::function<void(const QString&, const QString&)>& use) {
    const Container c = read(original);
    ASSERT_TRUE(c.model.is_object());
    const QFileInfo info(original);
    const QString damaged = info.dir().filePath(QStringLiteral("damaged.") + info.suffix());
    const QString again = info.dir().filePath(QStringLiteral("again.") + info.suffix());
    damageAll(c.model, defaultRounds, [&](const QByteArray& model) {
        write(damaged, c, model);
        use(damaged, again);
    });
}

// A board: its nets worked out, its pages drawn, saved both ways.
void openBoard(const QString& path, const QString& again) {
    board::LoadedDesign loaded = board::loadDesign(path);
    if (!loaded.ok) {
        EXPECT_FALSE(loaded.error.isEmpty());
        EXPECT_FALSE(loaded.error.contains(QLatin1String("json.exception"))) << loaded.error.toStdString();
        return;
    }
    const board::BoardDocument opened(QStringLiteral("damaged"), std::move(loaded.design));
    board::thumbnailOf(opened.design());
    QString error;
    EXPECT_TRUE(board::saveDesign(opened.design(), again, &error)) << error.toStdString();
    EXPECT_TRUE(board::loadDesign(again).ok) << board::loadDesign(again).error.toStdString(); // what opens can be opened again
}

} // namespace

TEST(FileFuzz, DamagedModelsFailCleanly) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QString original = dir.filePath(QStringLiteral("part.blpart"));
    const doc::PartModel part = samplePart();
    for (const doc::Feature& f : part.features) {
        ASSERT_EQ(f.state, doc::FeatureState::Ok) << f.name.toStdString() << ": " << f.message.toStdString();
    }
    ASSERT_TRUE(doc::savePart(part, original));
    fuzz(original, 150, openPart);
}

// The ten benchmark parts: every kind of feature (chamfers of two distances, shells, drafts, lofts,
// sweeps, holes, mirrors, patterns, an imported body), each damaged a few times. A chamfer of 0.25
// and 1e300 crashed the modelling library before sizes were limited to the largest model.
TEST(FileFuzz, DamagedBenchmarkPartsFailCleanly) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const QFileInfoList parts = QDir(QStringLiteral(BL_BENCH_PARTS)).entryInfoList({QStringLiteral("*.blpart")});
    ASSERT_EQ(parts.size(), 10);
    for (const QFileInfo& part : parts) {
        SCOPED_TRACE(part.fileName().toStdString());
        const QString original = dir.filePath(part.fileName());
        ASSERT_TRUE(QFile::copy(part.filePath(), original));
        fuzz(original, 12, openPart);
    }
}

// The hinge: three components of two part files, mated.
TEST(FileFuzz, DamagedAssembliesFailCleanly) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const bench::BenchAssembly hinge = bench::hingeAssembly(dir.path());
    ASSERT_TRUE(hinge.problems.empty());
    const QString original = dir.filePath(QStringLiteral("hinge.blasm"));
    ASSERT_TRUE(assembly::saveAssembly(hinge.model, original));
    fuzz(original, 100, openAssembly);
}

// Two sheets: an Auto Drawing of a part (views, a section, dimensions, notes), and one of the hinge
// (its bill of materials and balloons).
TEST(FileFuzz, DamagedDrawingsFailCleanly) {
    needFonts();
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const bench::BenchAssembly hinge = bench::hingeAssembly(dir.path());
    ASSERT_TRUE(hinge.problems.empty());
    const QString assemblyFile = dir.filePath(QStringLiteral("hinge.blasm"));
    ASSERT_TRUE(assembly::saveAssembly(hinge.model, assemblyFile));
    assembly::PartCache cache;
    drawing::DrawingModel m;
    m.sheets.front().name = QStringLiteral("Sheet1");
    QString error;
    ASSERT_TRUE(drawing::autoDrawing(m, m.sheets.front(), QStringLiteral(BL_BENCH_PARTS "/l-bracket-with-holes-and-fillets.blpart"),
                                     cache, {}, &error))
        << error.toStdString();
    m.sheets.emplace_back().name = QStringLiteral("Sheet2");
    ASSERT_TRUE(drawing::autoDrawing(m, m.sheets.back(), assemblyFile, cache, {}, &error)) << error.toStdString();
    ASSERT_GE(m.sheets.front().views.size(), 3u);
    ASSERT_FALSE(m.sheets.back().annotations.empty()); // the bill of materials and balloons
    const QString original = dir.filePath(QStringLiteral("drawing.bldraw"));
    ASSERT_TRUE(drawing::saveDrawing(m, original));
    fuzz(original, 60, openDrawing);
}

TEST(FileFuzz, DamagedWiringProjectsFailCleanly) {
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    const auto path = dir.filePath("damaged.blelec"), again = dir.filePath("again.blelec");
    const auto kind = electrical::wiringKind();
    assembly::PartCache cache;
    electrical::Project p;
    auto& device = p.devices.emplaceBack();
    device.tag = "J1";
    auto& pin = device.pins.emplaceBack();
    pin.number = "1";
    auto& wire = p.wires.emplaceBack();
    wire.number = "24";
    wire.from = pin.id;
    electrical::WiringDocument source("Panel", p);
    source.setPlainText(true);
    QString error;
    ASSERT_TRUE(kind.write(source, path, &error)) << error.toStdString();
    QFile file(path);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    const auto original = json::parse(file.readAll().toStdString());
    file.close();
    damageAll(original, 200, [&](const QByteArray& bytes) {
        QFile out(path);
        ASSERT_TRUE(out.open(QIODevice::WriteOnly));
        out.write(bytes);
        out.close();
        error.clear();
        auto d = kind.read({path, "Project", path}, cache, &error);
        if (!d) {
            EXPECT_FALSE(error.isEmpty());
            return;
        }
        d->regenerate();
        d->setPlainText(false);
        ASSERT_TRUE(kind.write(*d, again, &error)) << error.toStdString();
        ASSERT_TRUE(kind.read({again, "Opened", again}, cache, &error)) << error.toStdString();
    });
}

// The text form of a board of 21 parts: circuit, symbols and footprints are all in it.
TEST(FileFuzz, DamagedBoardsFailCleanly) {
    needFonts();
    QTemporaryDir dir;
    ASSERT_TRUE(dir.isValid());
    board::Design design;
    design.circuit = bench::circuitOf(21);
    for (const char* name : {"resistor", "connector-16"}) {
        design.keep(*electrical::standardSymbols().find(QLatin1String(name)));
    }
    for (board::Component& c : design.circuit.components) {
        c.symbol = c.symbol == QLatin1String("two") ? QStringLiteral("resistor") : QStringLiteral("connector-16");
    }
    design.circuit.blocks.append({QUuid::createUuid(), QStringLiteral("Amplifier")});
    design.circuit.pages.append(board::Page{.id = QUuid::createUuid(), .name = QStringLiteral("Inside"), .block = design.circuit.blocks[0].id});
    design.circuit.pages[0].uses.append({.id = QUuid::createUuid(), .block = design.circuit.blocks[0].id, .name = QStringLiteral("Left"),
                                         .at = {0, 0}, .size = {25'400'000, 25'400'000}, .pins = {{QStringLiteral("IN"), {0, 2'540'000}}}});
    board::Footprint footprint;
    footprint.name = QStringLiteral("0603");
    footprint.pads = {{.number = QStringLiteral("1"), .at = {-800'000, 0}, .size = {800'000, 900'000}}};
    design.keep(footprint);
    board::settle(design);
    const QString original = dir.filePath(QStringLiteral("board.blpcb")), damaged = dir.filePath(QStringLiteral("damaged.blpcb"));
    QString error;
    ASSERT_TRUE(board::saveDesign(design, original, &error, {}, true)) << error.toStdString();
    ASSERT_TRUE(board::loadDesign(original).ok) << board::loadDesign(original).error.toStdString();
    QFile file(original);
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    int opened = 0;
    damageAll(json::parse(file.readAll().toStdString()), 400, [&](const QByteArray& bytes) {
        QFile out(damaged);
        ASSERT_TRUE(out.open(QIODevice::WriteOnly));
        out.write(bytes);
        out.close();
        opened += board::loadDesign(damaged).ok;
        openBoard(damaged, dir.filePath(QStringLiteral("again.blpcb")));
    });
    EXPECT_GT(opened, 20); // some damage makes another board, whose nets have to come out as well
}
