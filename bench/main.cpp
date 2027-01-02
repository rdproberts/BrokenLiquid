// bl_bench: the benchmark runner (PLAN.md 11.3).
//
// Times named scenarios (rebuilds, sketch solving, files, meshing, the benchmark parts): one
// warm-up run, then the median of --repeat runs. Results are JSON: each metric's value, unit,
// which way is better and, where PLAN.md 11.2 sets one, its budget. A report merges result files
// (the median of each metric over them, as the app's --bench mode runs several times), compares
// them with a baseline, prints the table and appends them to a history file.
//
//   bl_bench [--filter text[,text...]] [--repeat n] [--parts dir] [--out results.json]
//   bl_bench --report results.json... [--baseline baseline.json] [--threshold 0.2]
//            [--out merged.json] [--history history.jsonl] [--label text]
//   bl_bench --list
//
// Exit code: 0; 1 when the report finds a regression against a baseline from the same machine,
// or a metric newly over its budget (one the baseline already missed is a known gap, PLAN.md
// 11.5); 2 on bad arguments or a failed scenario.

#include "assembly/AssemblyFile.h"
#include "spikes/board_view/Model.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/Bom.h"
#include "assembly/Motion.h"
#include "assembly/Interference.h"
#include "assembly/StandardParts.h"
#include "bench/BundleFixture.h"
#include "spikes/route-shape/Trial.h"
#include "spikes/flatten/Fixtures.h"
#include "drawing/HarnessView.h"
#include "drawing/HarnessArrange.h"
#include "drawing/Annotations.h"
#include "drawing/Arrange.h"
#include "bench/ProjectFixture.h"
#include "bench/WiringCheckFixture.h"
#include "electrical/BoardDevice.h"
#include "electrical/Reports.h"
#include "electrical/WiringDocument.h"
#include "electrical/ConnectionTable.h"
#include "electrical/HarnessText.h"
#include "bench/CanvasFixture.h"
#include "bench/CircuitFixture.h"
#include "bench/CheckFixture.h"
#include "bench/NetFixture.h"
#include "bench/ConnectorBoard.h"
#include "bench/ConnectorFixture.h"
#include "bench/PlugFixture.h"
#include "doc/FindPins.h"
#include "bench/RouteFixture.h"
#include "bench/MotionCableFixture.h"
#include "bench/AlongFixture.h"
#include "bench/HarnessFixture.h"
#include "doc/Fitting.h"
#include "electrical/SymbolEdit.h"
#include "bench/CopperBoard.h"
#include "bench/LayoutFixture.h"
#include "board/Marks.h"
#include "bench/UpdateFixture.h"
#include "bench/OutlineFixture.h"
#include "bench/RuleFixture.h"
#include "board/BoardDocument.h"
#include "board/Connectors.h"
#include "board/Continuity.h"
#include "board/DesignFile.h"
#include "board/Numbering.h"
#include "board/PackageForm.h"
#include "board/PartsTable.h"
#include "bench/PackageFixture.h"
#include "bench/SolidFixture.h"
#include "bench/ChosenFixture.h"
#include "board/Chosen.h"
#include "board/Find.h"
#include "board/FactoryFiles.h"
#include "board/FinishedBoard.h"
#include "bench/LibraryFixture.h"
#include "bench/LibraryReviewFixture.h"
#include "bench/Starter.h"
#include "bench/OutputFixture.h"
#include "bench/PartsFixture.h"
#include "bench/FootprintGrid.h"
#include "bench/ModelFootprintFixture.h"
#include "bench/SchematicFixture.h"
#include "kernel/Mesher.h"
#include "assembly/Urdf.h"
#include "bench/BenchAssemblies.h"
#include "bench/ClearanceFixture.h"
#include "spikes/copper/Fixture.h"
#include "bench/CheckBoard.h"
#include "bench/HandRouting.h"
#include "bench/FillBoard.h"
#include "spikes/shove/Verify.h"
#include "bench/Acceptance.h"
#include "bench/BenchModels.h"
#include "exchange/Share.h"
#include "doc/Board.h"
#include "bench/BoardRead.h"
#include "bench/BoardReload.h"
#include "bench/BoardHousing.h"
#include "bench/SharedOutline.h"
#include "bench/Controller.h"
#include "bench/StepBoard.h"
#include "bench/IdfModel.h"
#include "bench/DrillModel.h"
#include "bench/FactoryBoard.h"
#include "bench/GerberModel.h"
#include "bench/LayerSample.h"
#include "doc/PartFile.h"
#include "drawing/AutoDrawing.h"
#include "drawing/DrawingRebuild.h"
#include "drawing/Output.h"
#include "doc/Weld.h"
#include "doc/Rebuild.h"
#include "kernel/Analysis.h"
#include "kernel/Export.h"
#include "kernel/Fonts.h"
#include "kernel/Import.h"
#include "kernel/Naming.h"
#include "kernel/ShapeInfo.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"
#include "sketch/Svg.h"
#include "ui/board/LayoutPage.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <BRepTools.hxx>
#include <Prs3d_Drawer.hxx>
#include <StdPrs_ToolTriangulatedShape.hxx>
#include <TopoDS.hxx>
#include <TopExp_Explorer.hxx>

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QSysInfo>
#include <QTemporaryDir>

#include <nlohmann/json.hpp>
#include <spdlog/spdlog.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <tuple>
#include <fstream>
#include <functional>
#include <map>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

using namespace bl;
using nlohmann::json;

namespace {

using Clock = std::chrono::steady_clock;

// One run of a scenario: its setup is not timed, only what goes through time().
struct Run {
    double seconds = 0.0;
    std::string error;

    template <class Work> void time(Work&& work) {
        const auto start = Clock::now();
        work();
        seconds += std::chrono::duration<double>(Clock::now() - start).count();
    }
    void check(bool ok, const std::string& what) {
        if (!ok && error.empty()) {
            error = what;
        }
    }
};

struct Scenario {
    std::string name;
    std::string what;
    std::function<void(Run&)> run;
    double budgetMs = 0.0; // PLAN.md 11.2; 0: none
};

// Meshes a shape as the viewer does for display (relative deflection, render/OcctViewer.cpp's
// deviation angle).
void meshForDisplay(const TopoDS_Shape& shape) {
    Handle(Prs3d_Drawer) drawer = new Prs3d_Drawer();
    drawer->SetDeviationAngle(0.2);
    const double deflection = StdPrs_ToolTriangulatedShape::GetDeflection(shape, drawer);
    BRepMesh_IncrementalMesh mesh(shape, deflection, false, drawer->DeviationAngle(), true);
}

void meshScenario(Run& r, const doc::PartModel& built) {
    for (const doc::Body& b : built.bodies) {
        BRepTools::Clean(b.shape);
    }
    r.time([&] {
        for (const doc::Body& b : built.bodies) {
            meshForDisplay(b.shape);
        }
    });
}

bool allMated(const assembly::AssemblyModel& m) {
    return std::all_of(m.components.begin(), m.components.end(),
                       [](const assembly::Component& c) { return c.state == assembly::ComponentState::Ok; }) &&
           std::all_of(m.mates.begin(), m.mates.end(),
                       [](const assembly::Mate& mate) { return mate.state == assembly::MateState::Ok; });
}

// Auto Drawing of a saved part or assembly, opening it included.
void drawingScenario(Run& r, const QString& file, std::size_t views) {
    drawing::DrawingModel m;
    assembly::PartCache cache;
    bool ok = false;
    r.time([&] { ok = drawing::autoDrawing(m, m.sheets.front(), file, cache); });
    r.check(ok && m.sheets.front().views.size() >= views, "views are missing");
}

std::vector<Scenario> scenarios(const QString& partsDir) {
    std::vector<Scenario> all;
    auto add = [&all](std::string name, std::string what, std::function<void(Run&)> run, double budgetMs = 0.0) {
        all.push_back({std::move(name), std::move(what), std::move(run), budgetMs});
    };

#include "Electrical.cpp"

    add("manufacturing.scan", "Align and compare 100,000 measured points", [](Run& r) {
        auto m = bench::scannedBlock();
        doc::Comparison c;
        r.time([&] { c = bench::fitBlock(m); });
        r.check(c.distances.size() == 100000 && c.maximum < 1e-6, "scan differs from the block");
    });
    add("manufacturing.board", "Read a board outline and 4096 drill holes", [](Run& r) {
        QTemporaryDir dir;
        r.check(dir.isValid(), "cannot create scratch directory");
        const QString outline = dir.filePath(QStringLiteral("board.gko")), drills = dir.filePath(QStringLiteral("board.drl"));
        QByteArray holes = "M48\nMETRIC,TZ,000.000\nT01C1.0\n%\nT01\n";
        for (int i = 0; i < 64; ++i) {
            for (int j = 0; j < 64; ++j) {
                holes += "X" + QByteArray::number((10 * i + 5) * 1000) + "Y" + QByteArray::number((10 * j + 5) * 1000) + "\n";
            }
        }
        holes += "M30\n";
        const auto write = [](const QString& path, const QByteArray& data) {
            QFile file(path);
            return file.open(QIODevice::WriteOnly) && file.write(data) == data.size();
        };
        r.check(write(outline, "%TF.FileFunction,Profile,NP*%%FSLAX34Y34*%%MOMM*%G01*X0Y0D02*X6400000Y0D01*"
                               "X6400000Y6400000D01*X0Y6400000D01*X0Y0D01*M02*") &&
                    write(drills, holes),
                "cannot write the board files");
        sketch::Sketch s;
        r.time([&] {
            try {
                s = doc::readBoard(outline, drills);
            } catch (const std::exception& e) {
                r.check(false, e.what());
            }
        });
        r.check(s.curves().size() == 4100, "not 4 sides and 4096 holes");
    });

    for (const std::string name : bench::acceptanceNames) {
        add("acceptance." + name, "Build, edit and check the Phase 8 " + name + " model", [name](Run& r) {
            QTemporaryDir dir;
            r.check(dir.isValid(), "cannot create scratch directory");
            bench::AcceptanceResult result;
            r.time([&] { result = bench::acceptance(QString::fromStdString(name), dir.path()); });
            r.check(result.error.isEmpty(), result.error.toStdString());
        });
    }

    add("analysis.plate", "Draft and deviation of a plate with thirty holes", [](Run& r) {
        const auto [plate, stock] = bench::analysisPlate();
        kernel::DraftFaces groups;
        kernel::Field field;
        r.time([&] {
            groups = kernel::draftAnalysis(plate, gp_Dir(0, 0, 1), 3);
            field = kernel::deviation(plate, stock);
        });
        r.check(groups[2].size() == 34 && field.maximum > 1 && field.maximum <= 2.501,
                "unexpected draft groups or deviation from stock");
    });

    // --- Rebuilds -------------------------------------------------------------------------------
    add("rebuild.trimmed-sheets.full", "Trim and thicken six boundary surfaces", [](Run& r) {
        auto m = bench::trimmedSheets();
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 6 &&
                    std::all_of(m.bodies.begin(), m.bodies.end(), [](const auto& body) {
                        return std::abs(kernel::computeStats(body.shape).volume - 200) < 1e-5;
                    }), "a trimmed sheet failed");
    });
    add("rebuild.surfaces.full", "Eight extruded sheets and a loft through their profiles", [](Run& r) {
        auto m = bench::surfaceSheets();
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 9, "a surface failed");
    });
    add("sheet.flatten-enclosure", "Develop four flanges and four hems", [](Run& r) {
        auto m = bench::sheetEnclosure();
        doc::rebuild(m);
        r.check(bench::allBuilt(m) && m.bodies.size() == 1, "the enclosure failed");
        kernel::FlatPattern flat;
        r.time([&] { flat = kernel::develop(m.bodies.front().named, {}, {}, {}); });
        const auto s = kernel::computeStats(flat.blank.shape);
        r.check(flat.lines.size() == 8 && s.valid && s.solids == 1 &&
                    std::abs(s.bbox[5] - s.bbox[2] - 1) < 1e-5, "the enclosure did not flatten");
    });
    add("rebuild.sheet-enclosure.full", "Sheet enclosure with four flanges and four hems", [](Run& r) {
        auto m = bench::sheetEnclosure();
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 1 && m.bends.size() == 8, "the enclosure failed");
    });
    add("rebuild.weld-table.full", "Tube table with legs, rails, gussets and caps", [](Run& r) {
        auto m = bench::weldTable();
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 16 && doc::cutList(m).size() == 3,
                "the table frame did not build");
    });
    add("rebuild.plastic-housing.full", "A housing with a lip, four bosses and two snap hooks", [](Run& r) {
        auto m = bench::plasticHousing();
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 1 && m.features.size() == 6 &&
                    m.features.back().after->hooks.size() == 2, "the plastic housing failed");
    });
    add("rebuild.curve-fill.full", "Plate filled with bores and blocks along an arc", [](Run& r) {
        auto m = bench::curveFillPlate();
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 5, "the curve or fill pattern failed");
    });
    add("rebuild.thin.full", "Four open channels and four revolved hollow sections", [](Run& r) {
        doc::PartModel m;
        for (int i = 0; i < 8; ++i) {
            auto& s = m.sketches.emplace_back();
            const double x = 50.0 * i;
            auto& sk = m.features.emplace_back();
            sk.type = doc::FeatureType::Sketch;
            sk.id = s.id;
            auto& f = m.features.emplace_back();
            if (i % 2 == 0) {
                s.sketch.addLine(x, 10, x, 0);
                s.sketch.addLine(x, 0, x + 15, 0);
                s.sketch.addLine(x + 15, 0, x + 15, 10);
                f.type = doc::FeatureType::Extrude;
                f.extrude.sketch = s.id;
                f.extrude.merge = false;
                f.extrude.thin = {true, 2, doc::ThinSide::Both, false};
            } else {
                const auto axis = s.sketch.addLine(x, 0, x, 10);
                s.sketch.curve(axis)->construction = true;
                sketch::addRectangle(s.sketch, {x + 10, 0}, {x + 20, 12});
                f.type = doc::FeatureType::Revolve;
                f.revolve.sketch = s.id;
                f.revolve.merge = false;
                f.revolve.angle = 180;
                f.revolve.thin = {true, 2, doc::ThinSide::Second, true};
            }
        }
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 8, "a thin feature failed");
    });
    add("rebuild.face-edits.full", "Adjust six faces on imported stock", [](Run& r) {
        auto m = bench::editedImport();
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 1 &&
                    std::abs(kernel::computeStats(m.bodies.front().shape).volume - 42 * 32 * 12) < 1e-5,
                "a face edit failed");
    });
    add("rebuild.split-scale.full", "Divide the top face, split a block and stretch both halves", [](Run& r) {
        auto m = bench::splitScaleBlock();
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 2, "the split or scale failed");
    });
    add("rebuild.rib-web-dome.full", "Ribbed bracket with a web and a domed post", [](Run& r) {
        doc::PartModel m;
        const auto block = [&](double x, double width, double height) -> doc::Feature& {
            auto& f = m.features.emplace_back();
            f.type = doc::FeatureType::Primitive;
            f.primitive.x = x;
            f.primitive.width = width;
            f.primitive.height = height;
            return f;
        };
        block(0, 80, 5);
        block(-32, 4, 15);
        block(2, 4, 15);
        auto& post = block(24, 20, 18);
        post.primitive.kind = doc::PrimitiveKind::Cylinder;
        const auto key = doc::namingKey(post.id);
        doc::rebuild(m);
        const auto& body = m.bodies.front().named;
        const auto cap = kernel::referenceTo(body, body.find(key + "/EndCap").at(0));
        for (int i = -3; i <= 3; ++i) {
            auto& s = m.sketches.emplace_back();
            s.plane = doc::standardPlane(1);
            s.plane.SetLocation(gp_Pnt(0, 4 * i, 0));
            s.sketch.addLine(i ? -3 : 0, -14, i ? -27 : -30, -14);
            auto& sk = m.features.emplace_back();
            sk.type = doc::FeatureType::Sketch;
            sk.id = s.id;
            auto& rib = m.features.emplace_back();
            rib.type = doc::FeatureType::Rib;
            rib.rib.sketch = s.id;
            rib.rib.web = i == 0;
            rib.rib.draft = 2;
        }
        auto& dome = m.features.emplace_back();
        dome.type = doc::FeatureType::Dome;
        dome.dome.faces.push_back(cap);
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 1, "the bracket failed");
    });
    add("rebuild.curves.threaded-rod", "A rod with a curve projected onto it, where a plane cuts it, a thread cut "
        "along a 10-turn helix, and a 20-turn spring piped along another", [](Run& r) {
        doc::PartModel m;
        const auto sketch = [&](int plane, const std::function<void(sketch::Sketch&)>& draw) {
            auto& s = m.sketches.emplace_back();
            s.plane = doc::standardPlane(plane);
            draw(s.sketch);
            auto& f = m.features.emplace_back();
            f.type = doc::FeatureType::Sketch;
            f.id = s.id;
            return s.id;
        };
        const auto curve = [&](doc::CurveKind kind, const QUuid& on) -> doc::CurveParams& {
            auto& f = m.features.emplace_back();
            f.type = doc::FeatureType::Curve;
            f.curve.kind = kind;
            f.curve.sketch = on;
            return f.curve;
        };
        auto& rod = m.features.emplace_back();
        rod.type = doc::FeatureType::Primitive;
        rod.primitive.kind = doc::PrimitiveKind::Cylinder;
        rod.primitive.height = 30;
        const QUuid rodId = rod.id;
        doc::rebuild(m);
        const auto side = m.bodies.front().named.find(doc::namingKey(rodId) + "/Side");
        r.check(side.size() == 1, "the rod has no side");
        const auto sideRef = kernel::referenceTo(m.bodies.front().named, side.at(0));
        curve(doc::CurveKind::Projected, sketch(1, [](sketch::Sketch& s) { s.addLine(-3, -2, 3, -28); }))
            .faces.push_back(sideRef);
        auto& meet = curve(doc::CurveKind::Intersection, {});
        meet.faces.push_back(sideRef);
        meet.plane = doc::PlaneRef{2};
        auto& thread = curve(doc::CurveKind::Helix, sketch(0, [](sketch::Sketch& s) { s.addCircle(0, 0, 10); }));
        thread.pitch = 2.5;
        thread.turns = 10;
        const QUuid threadId = m.features.back().id;
        const QUuid tooth = sketch(1, [](sketch::Sketch& s) {
            s.addLine(8.6, 0, 10.6, 0.9);
            s.addLine(10.6, 0.9, 10.6, -0.9);
            s.addLine(10.6, -0.9, 8.6, 0);
        });
        auto& cut = m.features.emplace_back();
        cut.type = doc::FeatureType::Sweep;
        cut.sweep = {tooth, threadId, false, true, true};
        auto& coil = curve(doc::CurveKind::Helix, sketch(0, [](sketch::Sketch& s) { s.addCircle(50, 0, 12); }));
        coil.pitch = 4;
        coil.turns = 20;
        auto& spring = m.features.emplace_back();
        spring.type = doc::FeatureType::Primitive;
        spring.primitive.kind = doc::PrimitiveKind::Pipe;
        spring.primitive.path = m.features[m.features.size() - 2].id;
        spring.primitive.outerDiameter = 2;
        spring.primitive.merge = false;
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 2 && m.curves.size() == 4, "a curve or what follows it failed");
    });
    add("rebuild.emboss.labelled-rod", "Text and a frame wrapped round a 20 mm rod and raised, and a number "
        "engraved in a block, rebuilt from scratch", [](Run& r) {
        doc::PartModel m;
        auto& rod = m.features.emplace_back();
        rod.type = doc::FeatureType::Primitive;
        rod.primitive.kind = doc::PrimitiveKind::Cylinder;
        rod.primitive.diameter = 20;
        rod.primitive.height = 40;
        auto& block = m.features.emplace_back();
        block.type = doc::FeatureType::Primitive;
        block.primitive.x = 50;
        block.primitive.width = 40;
        block.primitive.depth = 20;
        block.primitive.height = 10;
        const QUuid rodId = rod.id, blockId = block.id;
        const auto sketchOf = [&](int plane, const std::string& words, sketch::P2 at) {
            auto& s = m.sketches.emplace_back();
            s.plane = doc::standardPlane(plane);
            sketch::Text text;
            text.text = words;
            text.height = 6;
            text.align = sketch::TextAlign::Middle;
            r.check(kernel::layoutText(text), "no font for the text");
            s.sketch.addText(text, at);
            auto& entry = m.features.emplace_back();
            entry.type = doc::FeatureType::Sketch;
            entry.id = s.id;
            return s.id;
        };
        const QUuid label = sketchOf(1, "BROKEN", {0, -22});
        sketch::addRectangle(m.sketches.back().sketch, {-19, -25}, {19, -14}); // a frame round it
        sketch::addRectangle(m.sketches.back().sketch, {-20, -26}, {20, -13});
        const QUuid number = sketchOf(0, "1234", {50, -3});
        doc::rebuild(m);
        const auto faceOf = [&](const QUuid& id, const std::string& role) {
            for (const auto& b : m.bodies) {
                if (const auto faces = b.named.find(doc::namingKey(id) + role); !faces.empty()) {
                    return std::optional(kernel::referenceTo(b.named, faces.front()));
                }
            }
            return std::optional<kernel::FaceRef>();
        };
        for (const auto& [sketch, face, engrave] :
             {std::tuple{label, faceOf(rodId, "/Side"), false}, std::tuple{number, faceOf(blockId, "/EndCap"), true}}) {
            r.check(face.has_value(), "a face to emboss is missing");
            auto& e = m.features.emplace_back();
            e.type = doc::FeatureType::Emboss;
            e.emboss.sketch = sketch;
            e.emboss.face = face;
            e.emboss.engrave = engrave;
            e.emboss.height = engrave ? 0.6 : 1.0;
        }
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 2, "an emboss failed");
    });
    add("rebuild.threads.bolt-and-nut", "An M10 bolt threaded 25 mm and a nut with an M10 thread through its 8 mm "
        "bore, rebuilt from scratch", [](Run& r) {
        doc::PartModel m;
        const auto cylinder = [&](double x, double diameter, double height, bool cut) -> doc::Feature& {
            auto& f = m.features.emplace_back();
            f.type = doc::FeatureType::Primitive;
            f.primitive.kind = doc::PrimitiveKind::Cylinder;
            f.primitive.x = x;
            f.primitive.diameter = diameter;
            f.primitive.height = height;
            f.primitive.cut = cut;
            return f;
        };
        const QUuid bolt = cylinder(0, 10, 40, false).id;
        auto& nut = m.features.emplace_back();
        nut.type = doc::FeatureType::Primitive;
        nut.primitive.x = 40;
        nut.primitive.width = nut.primitive.depth = 17;
        nut.primitive.height = 8;
        const QUuid bore = cylinder(40, 8.5, 8, true).id;
        doc::rebuild(m);
        for (const auto& [id, length] : {std::pair{bolt, 25.0}, std::pair{bore, 0.0}}) {
            const kernel::NamedShape* body = nullptr;
            for (const auto& b : m.bodies) {
                if (!b.named.find(doc::namingKey(id) + "/Side").empty()) {
                    body = &b.named;
                }
            }
            r.check(body != nullptr, "a cylinder has no side");
            auto& t = m.features.emplace_back();
            t.type = doc::FeatureType::Thread;
            t.thread.size = QStringLiteral("M10x1.5");
            t.thread.major = 10;
            t.thread.pitch = 1.5;
            t.thread.face = kernel::referenceTo(*body, body->find(doc::namingKey(id) + "/Side").at(0));
            t.thread.fullLength = length == 0;
            t.thread.length = length;
        }
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 2, "a thread failed");
    });
    add("rebuild.fillets.faces-and-variable", "A plate with six bosses rounded where they meet its top, and two "
        "long edges rounded from 1 to 3 mm, rebuilt from scratch", [](Run& r) {
        doc::PartModel m;
        auto& plate = m.features.emplace_back();
        plate.type = doc::FeatureType::Primitive;
        plate.primitive.kind = doc::PrimitiveKind::Box;
        plate.primitive.width = 120;
        plate.primitive.depth = 40;
        plate.primitive.height = 8;
        const QUuid base = plate.id;
        std::vector<QUuid> bosses;
        for (int i = 0; i < 6; ++i) {
            auto& f = m.features.emplace_back();
            f.type = doc::FeatureType::Primitive;
            f.primitive.kind = doc::PrimitiveKind::Cylinder;
            f.primitive.x = 20 * i - 50;
            f.primitive.diameter = 12;
            f.primitive.height = 20;
            bosses.push_back(f.id);
        }
        doc::rebuild(m);
        r.check(m.bodies.size() == 1, "the bosses did not merge");
        const kernel::NamedShape& body = m.bodies.front().named;
        const auto face = [&](const QUuid& id, const char* role) {
            const auto found = body.find(doc::namingKey(id) + role);
            r.check(!found.empty(), "a face is missing");
            return kernel::referenceTo(body, found.at(0));
        };
        auto& meet = m.features.emplace_back();
        meet.type = doc::FeatureType::Fillet;
        meet.fillet.radius = 2;
        meet.fillet.faceSet1 = {face(base, "/EndCap")};
        for (const QUuid& id : bosses) {
            meet.fillet.faceSet2.push_back(face(id, "/Side"));
        }
        auto& growing = m.features.emplace_back();
        growing.type = doc::FeatureType::Fillet;
        growing.fillet.radius = 1;
        growing.fillet.variable = true;
        growing.fillet.endRadius = 3;
        for (TopExp_Explorer it(body.shape, TopAbs_EDGE); it.More(); it.Next()) {
            const TopoDS_Edge& e = TopoDS::Edge(it.Current());
            const std::string name = kernel::edgeName(body, e);
            const std::string top = doc::namingKey(base) + "/EndCap";
            if (name.find(top) != std::string::npos &&
                (name.find(doc::namingKey(base) + "/Front") != std::string::npos ||
                 name.find(doc::namingKey(base) + "/Back") != std::string::npos) &&
                std::none_of(growing.fillet.edges.begin(), growing.fillet.edges.end(),
                             [&](const kernel::EdgeRef& ref) { return ref == kernel::edgeReferenceTo(body, e); })) {
                growing.fillet.edges.push_back(kernel::edgeReferenceTo(body, e));
            }
        }
        r.check(growing.fillet.edges.size() == 2, "the long top edges were not found");
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 1, "a fillet failed");
    });
    add("rebuild.fillets.setback-pocket", "A block with a pocket, every edge rounded and its sixteen corners "
        "(outside, inside and saddles) set back, rebuilt from scratch", [](Run& r) {
        doc::PartModel m;
        auto& block = m.features.emplace_back();
        block.type = doc::FeatureType::Primitive;
        block.primitive.kind = doc::PrimitiveKind::Box;
        block.primitive.width = 60;
        block.primitive.depth = 40;
        block.primitive.height = 20;
        block.primitive.reverse = true; // its top on the Front plane
        auto& pocket = m.features.emplace_back();
        pocket.type = doc::FeatureType::Primitive;
        pocket.primitive.kind = doc::PrimitiveKind::Box;
        pocket.primitive.width = 30;
        pocket.primitive.depth = 20;
        pocket.primitive.height = 8;
        pocket.primitive.reverse = true;
        pocket.primitive.cut = true;
        auto& round = m.features.emplace_back();
        round.type = doc::FeatureType::Fillet;
        round.fillet.radius = 1.5;
        round.fillet.features = {block.id, pocket.id};
        round.fillet.setback = true;
        round.fillet.setbackDistance = 3.5;
        const std::string patches = doc::namingKey(round.id) + "/Setback(";
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 1 &&
                    std::count_if(m.bodies.front().named.faces.begin(), m.bodies.front().named.faces.end(),
                                  [&](const auto& f) { return f.second.rfind(patches, 0) == 0; }) == 16,
                "the corners were not set back");
    });
    add("rebuild.joints.open-box",
        "An open box of five 6 mm plates joined at its eight edges with 5 fingers "
        "each, and the floor's slots relieved for a 6 mm tool",
        [](Run& r) {
            doc::PartModel m;
            std::vector<QUuid> plates;
            const auto plate = [&](double x, double y, double width, double depth, double height) {
                auto& f = m.features.emplace_back();
                f.type = doc::FeatureType::Primitive;
                f.primitive.kind = doc::PrimitiveKind::Box;
                f.primitive.x = x;
                f.primitive.y = y;
                f.primitive.width = width;
                f.primitive.depth = depth;
                f.primitive.height = height;
                f.primitive.merge = false;
                plates.push_back(f.id);
            };
            plate(0, 0, 200, 120, 6);  // floor
            plate(0, -57, 200, 6, 80); // front
            plate(0, 57, 200, 6, 80);  // back
            plate(-97, 0, 6, 120, 80); // left
            plate(97, 0, 6, 120, 80);  // right
            doc::rebuild(m);
            r.check(m.bodies.size() == 5, "the plates are not five bodies");
            const auto body = [&](size_t i) { return m.bodies.at(i).id; };
            const std::pair<size_t, size_t> edges[] = {{0, 1}, {0, 2}, {0, 3}, {0, 4},
                                                       {3, 1}, {3, 2}, {4, 1}, {4, 2}};
            for (const auto& [a, b] : edges) {
                auto& j = m.features.emplace_back();
                j.type = doc::FeatureType::Joint;
                j.joint.first = body(a);
                j.joint.second = body(b);
            }
            const auto top = m.bodies.front().named.find(doc::namingKey(plates.front()) + "/EndCap");
            r.check(!top.empty(), "the floor has no top");
            auto& bones = m.features.emplace_back();
            bones.type = doc::FeatureType::Dogbone;
            bones.dogbone.faces = {kernel::referenceTo(m.bodies.front().named, top.at(0))};
            r.time([&] { doc::rebuild(m); });
            r.check(bench::allBuilt(m) && m.bodies.size() == 5, "a joint failed");
        });
    add("rebuild.primitives.full", "Block with 18 bosses and 18 bores, rebuilt from scratch", [](Run& r) {
        doc::PartModel m;
        const auto make = [&](doc::PrimitiveKind kind) -> doc::PrimitiveParams& {
            auto& f = m.features.emplace_back();
            f.type = doc::FeatureType::Primitive;
            f.primitive.kind = kind;
            return f.primitive;
        };
        auto& base = make(doc::PrimitiveKind::Box);
        base.width = 120;
        base.depth = 60;
        base.height = 5;
        for (int i = 0; i < 18; ++i) {
            for (bool cut : {false, true}) {
                auto& boss = make(doc::PrimitiveKind::Cylinder);
                boss.x = 20 * (i % 6) - 50;
                boss.y = 20 * (i / 6) - 20;
                boss.diameter = cut ? 6 : 14;
                boss.height = cut ? 20 : 12;
                boss.cut = cut;
            }
        }
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 1, "the bosses or bores failed");
    });
    add("rebuild.holes-12x6.full", "Plate with a 12 x 6 pattern of holes, rebuilt from scratch", [](Run& r) {
        bench::Plate p = bench::platePattern(12, 6);
        r.time([&] { doc::rebuild(p.model); });
        r.check(bench::allBuilt(p.model), "a feature failed");
    });
    add("rebuild.holes-12x6.upstream-edit", "The same plate's depth changed: everything after it rebuilds", [](Run& r) {
        bench::Plate p = bench::platePattern(12, 6);
        doc::rebuild(p.model);
        const doc::PartModel before = p.model;
        p.model.feature(p.plate)->extrude.depth = 6.0;
        r.time([&] { doc::rebuild(p.model, &before); });
        r.check(bench::allBuilt(p.model), "a feature failed");
    });
    add("rebuild.pins-12x6.full", "Plate with a 12 x 6 pattern of pins, merged, rebuilt from scratch", [](Run& r) {
        bench::Plate p = bench::platePattern(12, 6, true);
        r.time([&] { doc::rebuild(p.model); });
        r.check(bench::allBuilt(p.model) && p.model.bodies.size() == 1, "the pins did not merge");
    });
    add("rebuild.fillet-72-rims.edit", "A fillet on the 72 hole rims of the plate, its radius changed", [](Run& r) {
        bench::Plate p = bench::platePattern(12, 6);
        doc::rebuild(p.model);
        std::size_t rims = 0;
        const QUuid fillet = bench::addRimFillet(p.model, 0.5, &rims);
        r.check(rims == 72, "the plate does not have 72 rims");
        const doc::PartModel before = p.model;
        p.model.feature(fillet)->fillet.radius = 0.6;
        r.time([&] { doc::rebuild(p.model, &before); });
        r.check(bench::allBuilt(p.model), "the fillet failed");
    });
    add("render.appearances", "Assign metal finishes to a perforated sheet and save", [](Run& r) {
        auto m = bench::perforatedSheet(10);
        doc::rebuild(m);
        QTemporaryDir dir;
        bool saved = false;
        r.time([&] { saved = bench::finishSheet(m, dir.filePath("finishes.blpart")); });
        r.check(saved, "fewer than 100 finishes or save failed");
    });
    add("rebuild.50-features.full", "PLAN.md 11.2: a 50-feature part, rebuilt from scratch", [](Run& r) {
        bench::FiftyFeatures f = bench::fiftyFeaturePart();
        r.time([&] { doc::rebuild(f.model); });
        r.check(bench::allBuilt(f.model), "a feature failed");
    }, 1000.0);
    add("rebuild.50-features.switch", "Switch a 50-feature part to a taller last pin and back", [](Run& r) {
        auto m = bench::fiftyFeaturePart().model;
        m.configurations.push_back({"Tall", {{"Feature24.Depth", "8mm"}}});
        doc::rebuild(m);
        auto tall = m;
        tall.activeConfiguration = "Tall";
        r.time([&] {
            doc::rebuild(tall, &m);
            m = tall;
            m.activeConfiguration = "Default";
            doc::rebuild(m, &tall);
        });
        r.check(bench::allBuilt(tall) && tall.features.back().extrude.depth == 8 &&
                    bench::allBuilt(m) && m.features.back().extrude.depth == 4, "the pin did not switch");
    });
    add("rebuild.50-features.last-edit", "The 50-feature part, its last feature edited", [](Run& r) {
        bench::FiftyFeatures f = bench::fiftyFeaturePart();
        doc::rebuild(f.model);
        const doc::PartModel before = f.model;
        f.model.features.back().extrude.depth = 6.0;
        r.time([&] { doc::rebuild(f.model, &before); });
        r.check(bench::allBuilt(f.model), "a feature failed");
    });
    add("rebuild.50-features.first-edit", "The 50-feature part, its first feature edited", [](Run& r) {
        bench::FiftyFeatures f = bench::fiftyFeaturePart();
        doc::rebuild(f.model);
        const doc::PartModel before = f.model;
        f.model.feature(f.plate)->extrude.depth = 6.0;
        r.time([&] { doc::rebuild(f.model, &before); });
        r.check(bench::allBuilt(f.model), "a feature failed");
    }, 1000.0);
    add("rebuild.sheet-1024-holes", "One sketch of 32 x 32 circles in an outline, extruded", [](Run& r) {
        doc::PartModel m = bench::perforatedSheet(32);
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 1, "the sheet failed");
    });

    // --- Sketches -------------------------------------------------------------------------------
    for (const bool joined : {false, true}) {
        const std::string which = joined ? "joined" : "apart";
        add("sketch.analyse.144-" + which, "144 rectangles (" + which + "), solved with the analysis every edit runs",
            [joined](Run& r) {
                sketch::Sketch s = bench::rectangleGrid(12, joined);
                sketch::SolveResult result;
                r.time([&] { result = sketch::solve(s); });
                r.check(result.converged && result.status == sketch::SketchStatus::FullyDefined, "not fully defined");
            });
    }
    add("sketch.solve.144-joined", "144 joined rectangles, solved without the analysis", [](Run& r) {
        sketch::Sketch s = bench::rectangleGrid(12, true);
        sketch::SolveOptions quick;
        quick.analyse = false;
        sketch::SolveResult result;
        r.time([&] { result = sketch::solve(s, quick); });
        r.check(result.converged, "did not converge");
    });
    add("sketch.clash.144-joined", "144 joined rectangles with one clashing dimension, found and named", [](Run& r) {
        sketch::Sketch s = bench::rectangleGrid(12, true);
        const sketch::Id clash = s.addDimension(sketch::ConstraintType::Distance, {s.curves().back().id}, 12.0);
        sketch::SolveResult result;
        r.time([&] { result = sketch::solve(s); });
        r.check(!result.converged && std::find(result.conflicting.begin(), result.conflicting.end(), clash) !=
                                         result.conflicting.end(),
                "the clash was not found");
    });
    add("sketch.regions.4000-outline", "The closed regions of a 4000-sided outline", [](Run& r) {
        const sketch::Sketch s = bench::polygonOutline(4000);
        sketch::Contours c;
        r.time([&] { c = sketch::findRegions(s); });
        r.check(c.regions.size() == 1, "not one region");
    });
    add("sketch.doctor.4000-outline", "Sketch doctor on a 4000-sided outline", [](Run& r) {
        const sketch::Sketch s = bench::polygonOutline(4000);
        std::vector<sketch::Issue> issues;
        r.time([&] { issues = sketch::diagnose(s, 0.1); });
        r.check(issues.empty(), "issues found");
    });
    add("sketch.regions.1024-squares", "The closed regions of 32 x 32 separate squares", [](Run& r) {
        const sketch::Sketch s = bench::squareGrid(32);
        sketch::Contours c;
        r.time([&] { c = sketch::findRegions(s); });
        r.check(c.regions.size() == 1024, "not 1024 regions");
    });
    add("sketch.doctor.1024-squares", "Sketch doctor on 32 x 32 separate squares", [](Run& r) {
        const sketch::Sketch s = bench::squareGrid(32);
        std::vector<sketch::Issue> issues;
        r.time([&] { issues = sketch::diagnose(s, 0.1); });
        r.check(issues.empty(), "issues found");
    });
    add("sketch.relations.1024-squares", "Add Relations to 32 x 32 squares drawn as bare lines", [](Run& r) {
        sketch::Sketch s = bench::bareSquares(32);
        std::vector<sketch::Id> added;
        r.time([&] { added = sketch::addFoundRelations(s); });
        r.check(added.size() == 8192, "not four joins and four levels a square");
    });
    // 32 x 32 cells, each a rounded square drawn as a path, a curve and a circle: 10 curves a cell.
    const auto svgCells = [] {
        std::string svg = R"~(<svg xmlns="http://www.w3.org/2000/svg" width="640mm" height="640mm" viewBox="0 0 640 640">)~";
        char cell[512];
        for (int i = 0; i < 32; ++i) {
            for (int j = 0; j < 32; ++j) {
                const double x = 20.0 * i + 2.0, y = 20.0 * j + 2.0;
                std::snprintf(cell, sizeof cell,
                              R"~(<g transform="translate(%g %g)"><path d="M3 0h10a3 3 0 0 1 3 3v10a3 3 0 0 1-3 3H3a3 3 0 0 1-3-3V3a3 3 0 0 1 3-3z"/>)~"
                              R"~(<path d="M4 8C6 4 10 12 12 8"/><circle cx="8" cy="12" r="1.5"/></g>)~",
                              x, y);
                svg += cell;
            }
        }
        return svg + "</svg>";
    };
    add("sketch.svg.import-1024-cells", "An SVG drawing of 32 x 32 rounded squares with a curve and a hole each "
        "(10 240 curves) read into a sketch, its ends joined", [svgCells](Run& r) {
        const std::string svg = svgCells();
        sketch::SvgImport result;
        r.time([&] {
            sketch::Sketch s;
            result = sketch::addSvg(s, svg);
        });
        r.check(result.error.empty() && result.curves() == 10240, "not 10 240 curves");
    });
    add("sketch.export.1024-cells", "That sketch written as DXF and as SVG", [svgCells](Run& r) {
        sketch::Sketch s;
        sketch::addSvg(s, svgCells());
        QByteArray dxf, svg;
        r.time([&] {
            dxf = drawing::dxfOf(s);
            svg = drawing::svgOf(s);
        });
        r.check(dxf.count("\r\nLINE\r\n") == 4096 && svg.count("<circle") == 1024, "not every curve written");
    });
    add("sketch.solve.4096-circles", "A sketch of 4096 dimensioned circles, solved with the analysis", [](Run& r) {
        sketch::Sketch s = bench::circlesSketchPart(64).sketches.front().sketch;
        sketch::SolveResult result;
        r.time([&] { result = sketch::solve(s); });
        r.check(result.converged, "did not converge");
    });

    add("sketch.analyse.32-spline-profiles", "32 profiles closed by curves through points, tangent at one end, "
        "solved with the analysis", [](Run& r) {
        sketch::Sketch s = bench::splineProfiles(32);
        sketch::SolveResult result;
        r.time([&] { result = sketch::solve(s); });
        r.check(result.converged, "did not converge");
    });
    add("sketch.analyse.32-ellipse-profiles", "32 profiles closed by conics with oval holes resting on lines, solved "
        "with the analysis", [](Run& r) {
        sketch::Sketch s = bench::ellipseProfiles(32);
        sketch::SolveResult result;
        r.time([&] { result = sketch::solve(s); });
        r.check(result.converged, "did not converge");
        r.check(sketch::findRegions(s).regions.size() == 64, "not 64 regions");
    });
    add("sketch.text.80-letters-in-a-plate", "Two lines of 40 letters laid out from a font, put in a plate, and "
        "the plate's regions found (the font opened beforehand)", [](Run& r) {
        sketch::Text spec;
        spec.text = "THE QUICK BROWN FOX JUMPS OVER 12345678\nthe lazy dog, quietly: 0987654321 & more?";
        spec.height = 5.0;
        kernel::layoutText(spec); // opens the font
        sketch::Contours c;
        r.time([&] {
            sketch::Sketch s;
            sketch::Text t = spec;
            kernel::layoutText(t);
            s.addText(t, {0, 0});
            const sketch::Id a = s.addLine(-5, -15, 140, -15), b = s.addLine(140, -15, 140, 10);
            const sketch::Id cc = s.addLine(140, 10, -5, 10), d = s.addLine(-5, 10, -5, -15);
            for (auto [p, q] : {std::pair{a, b}, {b, cc}, {cc, d}, {d, a}}) {
                s.addRelation(sketch::ConstraintType::Coincident, {s.curve(p)->p2, s.curve(q)->p1});
            }
            c = sketch::findRegions(s);
        });
        r.check(c.regions.size() > 80, "too few regions");
    });
    add("sketch.pattern.12x12-rectangles", "A dimensioned rectangle patterned 12 by 12 (572 lines), solved after "
        "its width changes", [](Run& r) {
        sketch::Sketch base;
        std::vector<sketch::Id> lines;
        const sketch::P2 c[4] = {{0, 0}, {6, 0}, {6, 3}, {0, 3}};
        for (int i = 0; i < 4; ++i) {
            lines.push_back(base.addLine(c[i].x, c[i].y, c[(i + 1) % 4].x, c[(i + 1) % 4].y));
        }
        for (int i = 0; i < 4; ++i) {
            base.addRelation(sketch::ConstraintType::Coincident, {base.curve(lines[i])->p2, base.curve(lines[(i + 1) % 4])->p1});
        }
        base.addRelation(sketch::ConstraintType::Horizontal, {lines[0]});
        base.addRelation(sketch::ConstraintType::Horizontal, {lines[2]});
        base.addRelation(sketch::ConstraintType::Vertical, {lines[1]});
        base.addRelation(sketch::ConstraintType::Vertical, {lines[3]});
        base.addRelation(sketch::ConstraintType::Coincident, {base.origin(), base.curve(lines[0])->p1});
        const sketch::Id width = base.addDimension(sketch::ConstraintType::Distance, {lines[0]});
        base.addDimension(sketch::ConstraintType::Distance, {lines[1]});
        sketch::Pattern grid;
        grid.seeds = lines;
        grid.count = grid.count2 = 12;
        grid.spacing = grid.spacing2 = 10.0;
        base.addPattern(grid);
        sketch::solve(base);
        sketch::SolveResult result;
        r.time([&] {
            sketch::Sketch s = base;
            s.constraint(width)->value = 8.0;
            result = sketch::solve(s);
        });
        r.check(result.converged && result.status == sketch::SketchStatus::FullyDefined, "not solved fully defined");
    });
    add("sketch.pattern.12x12-rectangles.drag", "The same grid's seed corner dragged (one drag step: no analysis)", [](Run& r) {
        sketch::Sketch base;
        const sketch::Id seed = base.addCircle(0, 0, 2);
        sketch::Pattern grid;
        grid.seeds = {seed};
        grid.count = grid.count2 = 24;
        grid.spacing = grid.spacing2 = 10.0;
        base.addPattern(grid);
        sketch::solve(base);
        sketch::SolveOptions drag;
        drag.dragPoint = base.curve(seed)->center;
        drag.dragX = 1.0;
        drag.dragY = 2.0;
        drag.analyse = false;
        sketch::SolveResult result;
        r.time([&] {
            sketch::Sketch s = base;
            result = sketch::solve(s, drag);
        });
        r.check(result.converged, "did not converge");
    });
    add("sketch.regions.12x12-spline-weave", "The closed regions between 12 wavy splines across and 12 down", [](Run& r) {
        const sketch::Sketch s = bench::splineWeave(12);
        sketch::Contours c;
        r.time([&] { c = sketch::findRegions(s); });
        r.check(c.regions.size() == 121, "not 121 regions");
    });
    add("rebuild.sheet-256-spline-holes", "One sketch of 16 x 16 closed splines in an outline, extruded", [](Run& r) {
        doc::PartModel m = bench::splineSheet(16);
        r.time([&] { doc::rebuild(m); });
        r.check(bench::allBuilt(m) && m.bodies.size() == 1, "the sheet failed");
    });

    // --- Files ----------------------------------------------------------------------------------
    add("file.save.4096-circles", "Save a part whose sketch has 4096 dimensioned circles", [](Run& r) {
        const doc::PartModel m = bench::circlesSketchPart(64);
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("large.blpart"));
        bool saved = false;
        r.time([&] { saved = doc::savePart(m, path); });
        r.check(saved, "the save failed");
    });
    add("file.open.4096-circles", "Open that part", [](Run& r) {
        const doc::PartModel m = bench::circlesSketchPart(64);
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("large.blpart"));
        r.check(doc::savePart(m, path), "the save failed");
        doc::LoadedPart loaded;
        r.time([&] { loaded = doc::loadPart(path); });
        r.check(loaded.ok, "the open failed");
    });

    add("file.save.text.4096-circles", "Save that part as plain text", [](Run& r) {
        const doc::PartModel m = bench::circlesSketchPart(64);
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("large.blpart"));
        bool saved = false;
        r.time([&] { saved = doc::savePart(m, path, nullptr, {}, true); });
        r.check(saved, "the save failed");
    });
    add("file.open.text.plate-import", "Open a plain-text part holding the plate of 12 x 6 holes as an imported body",
        [](Run& r) {
        static QTemporaryDir dir;
        static const QString path = [] {
            bench::Plate p = bench::platePattern(12, 6);
            doc::rebuild(p.model);
            doc::PartModel m;
            doc::addImport(m, p.model.bodies.front().shape, QStringLiteral("Plate"), QString());
            const QString file = dir.filePath(QStringLiteral("plate.blpart"));
            doc::savePart(m, file, nullptr, {}, true);
            return file;
        }();
        doc::LoadedPart loaded;
        r.time([&] { loaded = doc::loadPart(path); });
        r.check(loaded.ok && loaded.plainText && loaded.model.features.size() == 1, "the open failed");
    });

    add("file.import.stl-plate-72-holes", "Read the plate of 12 x 6 holes from STL: a solid with its 72 holes "
        "as cylinders again", [](Run& r) {
        static QTemporaryDir dir;
        static const QString path = [] {
            bench::Plate p = bench::platePattern(12, 6);
            doc::rebuild(p.model);
            const QString file = dir.filePath(QStringLiteral("plate.stl"));
            const std::filesystem::path out = file.toStdWString();
            kernel::exportBodies({kernel::ExportBody{"Plate", p.model.bodies.front().shape}}, out,
                                 *kernel::exportFormatFor(out), {});
            return file;
        }();
        kernel::ImportResult in;
        r.time([&] { in = kernel::importFile(path.toStdWString()); });
        int solids = 0, cylinders = 0;
        for (const kernel::ImportedRoot& root : in.roots) {
            for (TopExp_Explorer it(root.shape, TopAbs_SOLID); it.More(); it.Next()) {
                ++solids;
            }
            for (TopExp_Explorer it(root.shape, TopAbs_FACE); it.More(); it.Next()) {
                cylinders += BRepAdaptor_Surface(TopoDS::Face(it.Current())).GetType() == GeomAbs_Cylinder;
            }
        }
        r.check(in.ok && solids == 1 && cylinders >= 72, "the holes did not come back");
    });

    // --- Meshing for display ----------------------------------------------------------------------
    add("mesh.holes-12x6", "Mesh the plate of 12 x 6 holes for display", [](Run& r) {
        static const doc::PartModel built = [] {
            bench::Plate p = bench::platePattern(12, 6);
            doc::rebuild(p.model);
            return p.model;
        }();
        meshScenario(r, built);
    });

    // --- Assemblies -----------------------------------------------------------------------------
    add("assembly.share.200", "Write a browser view of 200 components", [](Run& r) {
        QTemporaryDir dir;
        auto fixture = bench::largeAssembly(dir.path(), 200);
        r.check(fixture.problems.empty(), "the assembly was not made");
        assembly::PartCache cache;
        assembly::rebuild(fixture.model, cache, dir.path());
        const auto path = dir.filePath(QStringLiteral("large.blview"));
        QString error;
        r.time([&] { error = exchange::share(fixture.model, path); });
        r.check(error.isEmpty(), error.toStdString());
        QFile file(path);
        r.check(file.open(QIODevice::ReadOnly), "missing browser view");
        const auto model = web::decode(file.readAll().toStdString());
        r.check(model.bodies.size() == 2 && model.nodes.size() == 400, "lost instances or duplicated shapes");
    });

    add("assembly.open.200", "PLAN.md 11.2: open an assembly of 200 components (497 mates): its parts built, its mates solved",
        [](Run& r) {
            QTemporaryDir dir;
            const QString path = dir.filePath(QStringLiteral("large.blasm"));
            const bench::BenchAssembly made = bench::largeAssembly(dir.path(), 200);
            r.check(made.problems.empty() && assembly::saveAssembly(made.model, path), "the assembly was not made");
            assembly::LoadedAssembly loaded;
            r.time([&] {
                loaded = assembly::loadAssembly(path);
                assembly::PartCache cache;
                assembly::rebuild(loaded.model, cache, dir.path());
            });
            r.check(loaded.ok && allMated(loaded.model), "a mate failed");
        },
        10000.0);
    add("assembly.drag.200", "One step of dragging a pin of that assembly (a frame while the mouse moves)", [](Run& r) {
        QTemporaryDir dir;
        assembly::AssemblyModel m = bench::largeAssembly(dir.path(), 200).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        const assembly::Component pin = m.components.at(101);
        const gp_Pnt grabbed(4, 15, 0);
        const gp_Pnt to = grabbed.Transformed(pin.placement.trsf()).Translated(gp_Vec(1, 1, 1));
        r.time([&] { assembly::solve(m, assembly::Drag{pin.id, grabbed, to}); });
        r.check(allMated(m), "a mate failed");
    });
    add("assembly.drag.vice-handle", "One step of swinging the bench vice's handle, the screw turning with it", [](Run& r) {
        QTemporaryDir dir;
        assembly::AssemblyModel m = bench::viceAssembly(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        const assembly::Component handle = m.components.at(3);
        const gp_Pnt grabbed(0, 0, 50);
        const gp_Pnt to = grabbed.Transformed(handle.placement.trsf()).Translated(gp_Vec(0, 5, 0));
        r.time([&] { assembly::solve(m, assembly::Drag{handle.id, grabbed, to}); });
        r.check(allMated(m), "a mate failed");
    });
    add("assembly.drag.vice-screw", "One step of swinging the handle of the vice whose screw drives its jaw", [](Run& r) {
        QTemporaryDir dir;
        assembly::AssemblyModel m = bench::screwVice(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        const assembly::Component handle = m.components.at(3);
        const gp_Pnt grabbed(0, 0, 50);
        const double x = m.components.at(1).placement.position.X();
        gp_Trsf step;
        step.SetRotation(gp_Ax1(gp_Pnt(0, 35, 0), gp::DX()), 0.2);
        int steps = 0;
        r.time([&] {
            const gp_Pnt now = grabbed.Transformed(m.components.at(3).placement.trsf());
            assembly::solve(m, assembly::Drag{handle.id, grabbed, now.Transformed(step)});
            ++steps;
        });
        r.check(allMated(m) && std::abs(m.components.at(1).placement.position.X() - x) > 1e-3 * steps, "the jaw did not move");
    });
    add("assembly.drag.gear-train", "One step of turning the first of three meshing gears, a rack driven by the last", [](Run& r) {
        QTemporaryDir dir;
        assembly::AssemblyModel m = bench::gearTrain(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        const assembly::Component first = m.components.at(1);
        const gp_Pnt rim(10, 0, 2.5);
        const double x = m.components.at(4).placement.position.X();
        gp_Trsf step;
        step.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp::DZ()), 0.1);
        r.time([&] {
            const gp_Pnt now = rim.Transformed(m.components.at(1).placement.trsf());
            assembly::solve(m, assembly::Drag{first.id, rim, now.Transformed(step)});
        });
        r.check(allMated(m) && std::abs(m.components.at(4).placement.position.X() - x) > 0.5, "the rack did not move");
    });
    add("assembly.context.chain", "Widen the first of ten linked plates", [](Run& r) {
        QTemporaryDir dir;
        auto m = bench::linkedPlates(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        bool ok = false;
        r.time([&] { ok = bench::changeFirstPlate(m, cache, 55); });
        r.check(ok, "the last plate did not change width");
    });
    add("assembly.motion.cam", "Drive three gears, a rack and a cam over 360 frames", [](Run& r) {
        QTemporaryDir dir;
        auto m = bench::drivenCam(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        std::shared_ptr<const assembly::Recording> result;
        r.time([&] { result = assembly::recordMotion(m, m.studies.front()); });
        r.check(result && result->stopped.isEmpty() && result->frames.size() == 360 &&
                    std::abs(result->frames.front().poses.back().position.Y() -
                             result->frames[180].poses.back().position.Y()) > 8,
                "the geared cam did not lift its follower");
    });
    add("assembly.drag.cam", "One step of turning a cam whose follower rides on it in a slot", [](Run& r) {
        QTemporaryDir dir;
        assembly::AssemblyModel m = bench::camFollower(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        const assembly::Component cam = m.components.at(1);
        const gp_Pnt rim(20, 0, 3);
        gp_Trsf step;
        step.SetRotation(gp_Ax1(gp_Pnt(0, 0, 0), gp::DZ()), 0.2);
        const double before = m.components.at(2).placement.position.Y();
        r.time([&] {
            const gp_Pnt now = rim.Transformed(m.components.at(1).placement.trsf());
            assembly::solve(m, assembly::Drag{cam.id, rim, now.Transformed(step)});
        });
        r.check(allMated(m) && std::abs(m.components.at(2).placement.position.Y() - before) > 0.01, "the follower did not move");
    });
    add("file.export.urdf-vice", "The bench vice as URDF: links, meshes and the joints its mates leave", [](Run& r) {
        QTemporaryDir dir;
        assembly::AssemblyModel m = bench::viceAssembly(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        assembly::UrdfResult result;
        r.time([&] { result = assembly::exportUrdf(m, QStringLiteral("vice"), dir.filePath(QStringLiteral("vice.urdf"))); });
        r.check(result.ok && result.links == 11 && result.moving == 6, "not the vice's 10 links with 6 moving joints");
    });
    // The vice's components copied by one pattern: an edit that rebuilds it (the parts are open already).
    const auto patterned = [](Run& r, assembly::ComponentPattern::Kind kind, int count, size_t copies) {
        QTemporaryDir dir;
        assembly::AssemblyModel m = bench::viceAssembly(dir.path()).model;
        assembly::ComponentPattern p;
        p.kind = kind;
        p.count = count;
        p.spacing = 300.0;
        p.direction = assembly::MateRef{.kind = assembly::MateRef::Kind::Plane, .plane = 2};
        for (const assembly::Component& c : m.components) {
            p.seeds.push_back(c.id);
        }
        m.patterns.push_back(p);
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        r.time([&] { assembly::rebuild(m, cache, dir.path()); });
        const auto made = std::count_if(m.components.begin(), m.components.end(), [](const assembly::Component& c) { return c.isCopy(); });
        r.check(static_cast<size_t>(made) == copies && allMated(m), "not every copy was made, or a mate failed");
    };
    add("assembly.pattern.vice-20", "Rebuild the bench vice copied 20 times in a row (190 copies, mates solved)",
        [patterned](Run& r) { patterned(r, assembly::ComponentPattern::Kind::Linear, 20, 190); });
    add("assembly.mirror.vice", "Rebuild the bench vice mirrored about a plane (each part checked for a plane it is the same on both sides of)",
        [patterned](Run& r) { patterned(r, assembly::ComponentPattern::Kind::Mirror, 2, 10); });
    add("assembly.standard.make", "Make every standard part of every size, 95 of them (a usual length each)", [](Run& r) {
        int made = 0, sizes = 0;
        r.time([&] {
            made = sizes = 0;
            for (const assembly::StandardFamily& f : assembly::standardFamilies()) {
                for (const QString& size : f.sizes) {
                    const std::vector<double> lengths = f.lengths(size);
                    ++sizes;
                    made += assembly::standardPart({f.id, size, lengths.empty() ? 0.0 : lengths[lengths.size() / 2]}) ? 1 : 0;
                }
            }
        });
        r.check(made == sizes && sizes >= 95, "a standard part could not be made");
    });
    add("assembly.standard.vice-hole", "Size a socket head screw for a hole of the bench vice and mate it in, mates solved", [](Run& r) {
        QTemporaryDir dir;
        assembly::AssemblyModel m = bench::viceAssembly(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        const assembly::Component& plate = m.components.at(7);
        std::optional<assembly::MateRef> face;
        for (const auto& [f, name] : plate.part->bodies.front().named.faces) {
            if (BRepAdaptor_Surface s(f); s.GetType() == GeomAbs_Cylinder && std::abs(s.Cylinder().Radius() - 3.0) < 1e-6) {
                face = assembly::MateRef{.kind = assembly::MateRef::Kind::Face, .component = plate.id,
                                         .face = kernel::referenceTo(plate.part->bodies.front().named, f)};
            }
        }
        const assembly::StandardFamily& screws = *assembly::standardFamily(QStringLiteral("ISO 4762"));
        const QString file = assembly::standardPartFile({screws.id, QStringLiteral("M6"), 12.0}, dir.filePath(QStringLiteral("Standard Parts")));
        const doc::PartModel screw = cache.get(file).part ? *cache.get(file).part : doc::PartModel{};
        const assembly::AssemblyModel before = m;
        r.time([&] {
            m = before;
            const std::optional<assembly::HoleFit> hole = assembly::holeAt(m, *face, std::nullopt);
            const std::optional<assembly::StandardPart> sized = assembly::partForHole(screws, *hole);
            assembly::Component c;
            c.file = file;
            c.name = assembly::numberedName(m, assembly::standardPartName(*sized));
            m.components.push_back(c);
            assembly::fitInHole(m, c.id, screw, screws, *hole);
            assembly::rebuild(m, cache, dir.path());
        });
        r.check(m.components.size() == 11 && m.mates.size() == before.mates.size() + 2 && allMated(m), "the screw was not mated in");
    });
    add("assembly.explode.vice", "Show the bench vice taken apart: four steps, eleven explode lines", [](Run& r) {
        QTemporaryDir dir;
        assembly::AssemblyModel m = bench::explodedVice(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        r.time([&] { assembly::explode(m); });
        r.check(m.explodeLines.size() == 11 && allMated(m), "not taken apart");
    });
    add("assembly.interference.vice", "Interference detection over the ten components of the bench vice", [](Run& r) {
        QTemporaryDir dir;
        assembly::AssemblyModel m = bench::viceAssembly(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        assembly::InterferenceResult result;
        r.time([&] { result = assembly::findInterferences(m); });
        r.check(result.failed == 0 && result.found.empty(), "the vice's parts run into each other");
    });

    // --- The benchmark parts (PLAN.md 12, saved by tests/test_benchmark_parts.cpp) -----------------
    QStringList files = QDir(partsDir).entryList({QStringLiteral("*.blpart")}, QDir::Files, QDir::Name);
    for (const QString& file : files) {
        const QString path = QDir(partsDir).filePath(file);
        const std::string stem = QFileInfo(file).completeBaseName().toStdString();
        add("parts." + stem + ".open", "Open the benchmark part " + stem, [path](Run& r) {
            doc::LoadedPart loaded;
            r.time([&] { loaded = doc::loadPart(path); });
            r.check(loaded.ok, "the open failed");
        });
        add("parts." + stem + ".rebuild", "Rebuild the benchmark part " + stem + " from scratch", [path](Run& r) {
            doc::LoadedPart loaded = doc::loadPart(path);
            r.check(loaded.ok, "the open failed");
            r.time([&] { doc::rebuild(loaded.model); });
            r.check(bench::allBuilt(loaded.model), "a feature failed");
        });
        add("parts." + stem + ".mesh", "Mesh the benchmark part " + stem + " for display", [path](Run& r) {
            static std::map<QString, doc::PartModel> built;
            if (!built.contains(path)) {
                doc::LoadedPart loaded = doc::loadPart(path);
                doc::rebuild(loaded.model);
                built[path] = std::move(loaded.model);
            }
            meshScenario(r, built[path]);
        });
        add("drawing.auto." + stem, "PLAN.md 11.2: Auto Drawing of the benchmark part " + stem,
            [path](Run& r) { drawingScenario(r, path, 3); }, 3000.0);
    }
    add("drawing.auto.vice", "Auto Drawing of the bench vice: ten components, bill of materials, balloons", [](Run& r) {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("vice.blasm"));
        assembly::AssemblyModel m = bench::viceAssembly(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(m, cache, dir.path());
        r.check(assembly::saveAssembly(m, path), "the assembly was not saved");
        drawingScenario(r, path, 4);
    });
    add("drawing.exploded.vice", "A front view of the bench vice taken apart, with its eleven explode lines", [](Run& r) {
        QTemporaryDir dir;
        const QString path = dir.filePath(QStringLiteral("vice.blasm"));
        assembly::AssemblyModel a = bench::explodedVice(dir.path()).model;
        assembly::PartCache cache;
        assembly::rebuild(a, cache, dir.path());
        r.check(assembly::saveAssembly(a, path), "the assembly was not saved");
        drawing::DrawingModel m;
        drawing::View v;
        v.file = path;
        v.exploded = a.exploded;
        v.at = {200, 150};
        const QUuid id = drawing::addView(m, m.sheets.front(), v);
        drawing::rebuild(m, cache, dir.path()); // the assembly is open already
        r.time([&] {
            drawing::View& shown = *m.sheets.front().view(id);
            shown.part.reset();
            shown.projection.reset();
            drawing::rebuild(m, cache, dir.path());
        });
        r.check(m.sheets.front().view(id)->explodeLines.size() == 11 && m.sheets.front().view(id)->projection,
                "not drawn with its explode lines");
    });
    return all;
}

// --- Results ----------------------------------------------------------------------------------------

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    const std::size_t n = v.size();
    return n == 0 ? 0.0 : n % 2 ? v[n / 2] : 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

json machine() {
    const QSettings cpu(QStringLiteral("HKEY_LOCAL_MACHINE\\HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0"),
                        QSettings::NativeFormat);
    return {{"cpu", cpu.value(QStringLiteral("ProcessorNameString")).toString().trimmed().toStdString()},
            {"threads", std::thread::hardware_concurrency()},
            {"os", QSysInfo::prettyProductName().toStdString()}};
}

json readJson(const std::string& path) {
    std::ifstream in(path);
    if (!in) {
        return json();
    }
    return json::parse(in, nullptr, false);
}

bool writeJson(const std::string& path, const json& j) {
    QDir().mkpath(QFileInfo(QString::fromStdString(path)).absolutePath());
    std::ofstream out(path);
    out << j.dump(2) << '\n';
    return static_cast<bool>(out);
}

// Whether `filter` is empty or one of its comma-separated texts is in the name.
bool wanted(const std::string& name, const std::string& filter) {
    std::istringstream texts(filter);
    bool any = false;
    for (std::string text; std::getline(texts, text, ',');) {
        any = any || !text.empty();
        if (!text.empty() && name.find(text) != std::string::npos) {
            return true;
        }
    }
    return !any;
}

int runScenarios(const std::string& filter, int repeat, const QString& partsDir, const std::string& outPath) {
    json metrics = json::object();
    bool failed = false;
    for (const Scenario& s : scenarios(partsDir)) {
        if (!wanted(s.name, filter)) {
            continue;
        }
        std::vector<double> ms;
        std::string error;
        for (int i = 0; i <= repeat && error.empty(); ++i) { // run 0 warms up
            Run r;
            s.run(r);
            error = r.error;
            if (i > 0) {
                ms.push_back(r.seconds * 1000.0);
            }
        }
        if (!error.empty()) {
            std::printf("%-58s FAILED: %s\n", s.name.c_str(), error.c_str());
            failed = true;
            continue;
        }
        const double value = median(ms);
        std::printf("%-58s %10.2f ms  (min %.2f)\n", s.name.c_str(), value, *std::min_element(ms.begin(), ms.end()));
        std::fflush(stdout);
        json m = {{"value", value}, {"unit", "ms"}, {"better", "lower"}, {"min", *std::min_element(ms.begin(), ms.end())},
                  {"runs", ms.size()}, {"what", s.what}};
        if (s.budgetMs > 0.0) {
            m["budget"] = s.budgetMs;
        }
        metrics[s.name] = m;
    }
    const json results = {{"schema", 1},
                          {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString()},
                          {"build", BL_BENCH_BUILD_TYPE},
                          {"machine", machine()},
                          {"metrics", metrics}};
    if (!outPath.empty() && !writeJson(outPath, results)) {
        std::fprintf(stderr, "cannot write %s\n", outPath.c_str());
        return 2;
    }
    return failed ? 2 : 0;
}

// The smallest change worth reporting, by unit: timer and allocator noise.
double noiseFloor(const std::string& unit) {
    if (unit == "ms") {
        return 2.0;
    }
    if (unit == "MB") {
        return 15.0;
    }
    if (unit == "fps") {
        return 3.0;
    }
    return 0.0;
}

std::string formatted(double value, const std::string& unit) {
    char text[64];
    std::snprintf(text, sizeof text, value >= 100.0 ? "%.0f %s" : "%.1f %s", value, unit.c_str());
    return text;
}

int report(const std::vector<std::string>& inputs, const std::string& baselinePath, double threshold,
           const std::string& outPath, const std::string& historyPath, const std::string& label) {
    // Merge: the median of each metric over the inputs; the machine description from all of them.
    std::map<std::string, std::vector<double>> values;
    json merged = {{"schema", 1},
                   {"label", label},
                   {"time", QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString()},
                   {"machine", json::object()},
                   {"metrics", json::object()}};
    for (const std::string& path : inputs) {
        const json in = readJson(path);
        if (!in.is_object() || !in.contains("metrics")) {
            std::fprintf(stderr, "cannot read results from %s\n", path.c_str());
            return 2;
        }
        for (const char* part : {"machine", "info"}) {
            const json section = in.value(part, json::object()); // not a temporary: items() refers to it
            for (const auto& [key, value] : section.items()) {
                merged[part][key] = value;
            }
        }
        if (in.contains("build")) {
            merged["build"] = in["build"];
        }
        for (const auto& [name, m] : in["metrics"].items()) {
            values[name].push_back(m.at("value").get<double>());
            json& out = merged["metrics"][name];
            const int runs = (out.is_object() ? out.value("runs", 0) : 0) + m.value("runs", 1);
            if (!out.is_object()) {
                out = m;
            }
            out["runs"] = runs;
        }
    }
    for (const auto& [name, v] : values) {
        merged["metrics"][name]["value"] = median(v);
        if (v.size() > 1) {
            merged["metrics"][name]["min"] = *std::min_element(v.begin(), v.end());
            merged["metrics"][name]["max"] = *std::max_element(v.begin(), v.end());
        }
    }

    const json baseline = baselinePath.empty() ? json() : readJson(baselinePath);
    const bool haveBaseline = baseline.is_object() && baseline.contains("metrics");
    const bool sameMachine = haveBaseline && baseline.value("machine", json::object()).value("cpu", "") ==
                                                 merged["machine"].value("cpu", "-");
    std::printf("\n%-58s %12s %12s %9s\n", "metric", "now", haveBaseline ? "baseline" : "", haveBaseline ? "change" : "");
    int slower = 0, faster = 0, overBudget = 0;
    std::vector<std::string> notes;
    for (const auto& [name, m] : merged["metrics"].items()) {
        const double now = m.at("value").get<double>();
        const std::string unit = m.value("unit", "");
        const bool lowerIsBetter = m.value("better", "lower") == "lower";
        std::string change, flag;
        if (haveBaseline && baseline["metrics"].contains(name)) {
            const double was = baseline["metrics"][name].at("value").get<double>();
            const double delta = now - was;
            const double relative = was != 0.0 ? delta / was : 0.0;
            char text[32];
            std::snprintf(text, sizeof text, "%+.1f%%", 100.0 * relative);
            change = text;
            // A metric can say how much it wanders by itself ("noise", in its unit).
            const double noise = std::max(noiseFloor(unit), m.value("noise", 0.0));
            if (std::abs(relative) > threshold && std::abs(delta) > noise) {
                const bool worse = lowerIsBetter ? delta > 0.0 : delta < 0.0;
                flag = worse ? "  SLOWER" : "  faster";
                (worse ? slower : faster)++;
            }
            std::printf("%-58s %12s %12s %9s%s\n", name.c_str(), formatted(now, unit).c_str(),
                        formatted(was, unit).c_str(), change.c_str(), flag.c_str());
        } else {
            std::printf("%-58s %12s %12s %9s\n", name.c_str(), formatted(now, unit).c_str(), haveBaseline ? "(new)" : "",
                        "");
        }
        if (m.contains("budget")) {
            const double budget = m["budget"].get<double>();
            auto meets = [&](double v) { return lowerIsBetter ? v < budget : v >= budget; };
            const bool within = meets(now);
            // A miss the baseline (same machine) already had is a known gap (PLAN.md 11.5), not news.
            const bool known = !within && sameMachine && baseline["metrics"].contains(name) &&
                               !meets(baseline["metrics"][name].at("value").get<double>());
            if (!within && !known) {
                ++overBudget;
            }
            notes.push_back(name + ": " + formatted(now, unit) + (lowerIsBetter ? " (budget < " : " (budget >= ") +
                            formatted(budget, unit) + ")" +
                            (within ? "" : known ? "  over budget, as in the baseline" : "  OVER BUDGET"));
        }
    }
    if (!notes.empty()) {
        std::printf("\nBudgets (PLAN.md 11.2; set for a mid-range laptop):\n");
        for (const std::string& note : notes) {
            std::printf("  %s\n", note.c_str());
        }
    }
    if (haveBaseline) {
        std::printf("\nAgainst the baseline (%s, %s): %d slower and %d faster by more than %.0f%%.\n",
                    baseline.value("label", "unlabelled").c_str(), baseline.value("time", "").c_str(), slower, faster,
                    100.0 * threshold);
        if (!sameMachine) {
            std::printf("The baseline is from another machine (%s): the changes are for information only.\n",
                        baseline.value("machine", json::object()).value("cpu", "unknown").c_str());
        }
    } else if (!baselinePath.empty()) {
        std::printf("\nNo baseline at %s yet.\n", baselinePath.c_str());
    }

    if (!outPath.empty() && !writeJson(outPath, merged)) {
        std::fprintf(stderr, "cannot write %s\n", outPath.c_str());
        return 2;
    }
    if (!historyPath.empty()) {
        // One line a run: when, what, where, and each metric's value.
        json line = {{"label", label}, {"time", merged["time"]}, {"machine", merged["machine"]}, {"values", json::object()}};
        for (const auto& [name, m] : merged["metrics"].items()) {
            line["values"][name] = m["value"];
        }
        QDir().mkpath(QFileInfo(QString::fromStdString(historyPath)).absolutePath());
        std::ofstream(historyPath, std::ios::app) << line.dump() << '\n';
    }
    return (sameMachine && slower > 0) || overBudget > 0 ? 1 : 0;
}

int usage() {
    std::fprintf(stderr,
                 "bl_bench [--filter text[,text...]] [--repeat n] [--parts dir] [--out results.json]\n"
                 "bl_bench --report results.json... [--baseline baseline.json] [--threshold 0.2]\n"
                 "         [--out merged.json] [--history history.jsonl] [--label text]\n"
                 "bl_bench --list\n");
    return 2;
}

} // namespace

int main(int argc, char* argv[]) {
    spdlog::set_level(spdlog::level::warn); // the models' own log lines (saved part ...) are noise here
    std::string filter, outPath, baselinePath, historyPath, label;
    QString partsDir = QStringLiteral(BL_BENCH_PARTS_DIR);
    int repeat = 5;
    double threshold = 0.2;
    bool list = false, reportMode = false;
    std::vector<std::string> inputs;
    for (int i = 1; i < argc; ++i) {
        const std::string arg = argv[i];
        auto value = [&]() -> std::string { return i + 1 < argc ? argv[++i] : std::string(); };
        if (arg == "--filter") {
            filter = value();
        } else if (arg == "--repeat") {
            repeat = std::max(1, std::atoi(value().c_str()));
        } else if (arg == "--parts") {
            partsDir = QString::fromStdString(value());
        } else if (arg == "--out") {
            outPath = value();
        } else if (arg == "--baseline") {
            baselinePath = value();
        } else if (arg == "--threshold") {
            threshold = std::atof(value().c_str());
        } else if (arg == "--history") {
            historyPath = value();
        } else if (arg == "--label") {
            label = value();
        } else if (arg == "--list") {
            list = true;
        } else if (arg == "--report") {
            reportMode = true;
        } else if (reportMode && !arg.starts_with("--")) {
            inputs.push_back(arg);
        } else {
            return usage();
        }
    }
    if (list) {
        for (const Scenario& s : scenarios(partsDir)) {
            std::printf("%-58s %s\n", s.name.c_str(), s.what.c_str());
        }
        return 0;
    }
    if (reportMode) {
        return inputs.empty() ? usage() : report(inputs, baselinePath, threshold, outPath, historyPath, label);
    }
    return runScenarios(filter, repeat, partsDir, outPath);
}
