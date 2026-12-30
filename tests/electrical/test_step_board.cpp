#include "assembly/AssemblyRebuild.h"
#include "assembly/MateGeometry.h"
#include "bench/StepBoard.h"
#include "board/StepBoard.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/ShapeInfo.h"

#include <BRepAlgoAPI_Cut.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>

#include <QTemporaryDir>
#include <numbers>

#include <gtest/gtest.h>

namespace bl::board {
namespace {
using bench::boardPosition;

TopoDS_Shape drill(const TopoDS_Shape& plate, double x, double z = -1) {
    auto cutter = BRepPrimAPI_MakeCylinder(gp_Ax2(gp_Pnt(x, 5, z), gp::DZ()), 1.5, 4).Shape();
    return BRepAlgoAPI_Cut(plate, cutter).Shape();
}

void writeCard(const QString& file, bool revised, bool names = true) {
    auto plate = BRepPrimAPI_MakeBox(60, 40, 1.6).Shape();
    if (revised) plate = drill(plate, 4);
    plate = drill(plate, 52);
    const auto socket = BRepPrimAPI_MakeBox(gp_Pnt(-3, -2, 0), 6, 4, 7).Shape();
    std::vector<kernel::ExportPart> parts{
        {"Plate", {{"Plate", plate}}}, {"Socket", {{"Plug", socket}}},
        {"Resistor", {{"Resistor", BRepPrimAPI_MakeCylinder(1, 2).Shape()}}}};
    std::vector<kernel::StepInstance> instances{
        {0, "Board", {}}, {1, names ? "J1" : "Socket", boardPosition(revised ? 23 : 20, 10, 1.6)}};
    if (revised) parts.pop_back();
    else instances.push_back({2, names ? "R12:0603" : "Resistor", boardPosition(30, 20, -2)});
    const auto out = kernel::exportAssembly("Card", parts, instances, file.toStdWString(), kernel::ExportFormat::Step);
    ASSERT_TRUE(out.ok) << out.error;
}

kernel::FaceRef surfaceOf(const doc::PartModel& part, const std::string& role) {
    for (const auto& body : part.bodies) {
        for (const auto& [face, name] : body.named.faces) {
            if (kernel::boardRole(name).starts_with(role)) return kernel::referenceTo(body.named, face);
        }
    }
    ADD_FAILURE() << role;
    return {};
}

TEST(BoardStep, KeepsMatesToPlateHoleAndConnectorAcrossRevisions) {
    QTemporaryDir dir;
    const auto path = dir.filePath("card.step");
    writeCard(path, false);
    doc::Document part(doc::DocumentType::Part, "Card");
    const auto id = applyBoard(part, fromFile(path));
    const auto old = std::make_shared<doc::PartModel>(part.model());
    const auto& board = *old->feature(id)->board;
    ASSERT_EQ(board.placements.size(), 2u);
    EXPECT_EQ(board.placements[0].reference, "J1");
    EXPECT_EQ(board.placements[1].reference, "R12");
    EXPECT_TRUE(board.placements[1].bottom);
    EXPECT_NEAR(kernel::shapeVolume(old->bodies.at(2).named.shape), 2 * std::numbers::pi, 1e-6);
    ASSERT_EQ(board.holes.size(), 1u);
    EXPECT_EQ(board.holes[0].diameter, 3'000'000);
    EXPECT_TRUE(messages(*previewReload(*old, id)).empty());
    assembly::AssemblyModel a;
    auto& card = a.components.emplace_back();
    card.part = old;
    card.fileId = old->fileId;
    card.fixed = true;
    const auto cardId = card.id;
    for (const auto& role : {"top", "H1", "J1/", "outline.", "R12/"}) {
        auto& gauge = a.components.emplace_back();
        gauge.part = old;
        auto& m = a.mates.emplace_back();
        m.name = QStringLiteral("Gauge%1").arg(a.mates.size());
        m.refs[0].component = cardId;
        m.refs[0].face = surfaceOf(*old, role);
        m.refs[1].component = gauge.id;
        m.refs[1].face = m.refs[0].face;
        if (m.name == "Gauge2" || m.name == "Gauge5") m.type = assembly::MateType::Concentric;
        assembly::orient(a, m);
    }
    assembly::solve(a);
    for (const auto& m : a.mates) ASSERT_EQ(m.state, assembly::MateState::Ok) << m.message.toStdString();
    writeCard(path, true);
    const auto preview = previewReload(part.model(), id, {&a});
    const auto changes = messages(*preview).join(", ").toStdString();
    EXPECT_NE(changes.find("J1 moved 3 mm"), std::string::npos) << changes;
    EXPECT_NE(changes.find("H2 added"), std::string::npos) << changes;
    EXPECT_NE(changes.find("R12 removed"), std::string::npos) << changes;
    EXPECT_NE(changes.find("Gauge5 loses R12"), std::string::npos) << changes;
    EXPECT_EQ(changes.find("shape changed"), std::string::npos) << changes;
    applyBoard(part, preview, id);
    const auto saved = dir.filePath("card.blpart");
    ASSERT_TRUE(doc::savePart(part.model(), saved));
    ASSERT_TRUE(QFile::remove(path));
    auto opened = doc::loadPart(saved);
    ASSERT_TRUE(opened.ok) << opened.error.toStdString();
    doc::rebuild(opened.model);
    ASSERT_EQ(opened.model.bodies.size(), 2u);
    EXPECT_NEAR(kernel::shapeVolume(opened.model.bodies.front().named.shape),
                (2400 - 4.5 * std::numbers::pi) * 1.6, 1e-6);
    a.components.front().part = std::make_shared<doc::PartModel>(opened.model);
    assembly::solve(a);
    for (int i = 0; i < 4; ++i) EXPECT_EQ(a.mates[i].state, assembly::MateState::Ok) << i;
    EXPECT_EQ(a.mates.back().state, assembly::MateState::Broken);
    part.undo();
    EXPECT_EQ(part.model().bodies.size(), 3u);
}

TEST(BoardStep, GuessesOnlyWhenNamesAreMissing) {
    QTemporaryDir dir;
    const auto file = dir.filePath("unnamed.stp");
    writeCard(file, false, false);
    doc::Document part(doc::DocumentType::Part, "Card");
    const auto id = applyBoard(part, fromFile(file));
    const auto& first = part.model().feature(id)->board->placements.front();
    EXPECT_TRUE(first.guessed) << first.reference;
    writeCard(file, true, false);
    const auto next = previewReload(part.model(), id);
    ASSERT_EQ(next->placements.size(), 1u);
    EXPECT_EQ(next->placements.front().identity(), first.identity());
    EXPECT_TRUE(messages(*next).join(", ").contains("Guessed match"));
    EXPECT_TRUE(messages(*next).join(", ").contains("moved 3 mm"));
    doc::BoardOptions options;
    options.bottomUp = true;
    const auto flipped = fromFile(file, options);
    EXPECT_TRUE(flipped->placements.at(0).bottom);
    EXPECT_EQ(flipped->placements.at(0).at.y, -10'000'000);
    options.withParts = false;
    EXPECT_TRUE(fromFile(file, options)->placements.empty());
}

TEST(BoardStep, FusedPartsAndBlindPocketsStayInTheExactSolid) {
    QTemporaryDir dir;
    const auto file = dir.filePath("joined.step");
    auto plate = drill(BRepPrimAPI_MakeBox(60, 40, 1.6).Shape(), 5, 0.6);
    const auto boss = BRepPrimAPI_MakeBox(gp_Pnt(30, 20, 1.6), 6, 4, 7).Shape();
    const auto joined = BRepAlgoAPI_Fuse(plate, boss).Shape();
    ASSERT_TRUE(kernel::exportBodies({{"Joined", joined}}, file.toStdWString(), kernel::ExportFormat::Step).ok);
    const auto snapshot = fromFile(file);
    EXPECT_TRUE(snapshot->holes.empty());
    EXPECT_EQ(snapshot->thickness, 1'600'000);
    EXPECT_TRUE(snapshot->placements.empty());
    EXPECT_TRUE(messages(*snapshot).join(", ").contains("One solid"));
    doc::Document part(doc::DocumentType::Part, "Card");
    applyBoard(part, snapshot);
    ASSERT_EQ(part.model().bodies.size(), 1u);
    EXPECT_NEAR(kernel::shapeVolume(part.model().bodies[0].named.shape), kernel::shapeVolume(joined), 1e-6);
}

TEST(BoardStep, AsksAboutEqualPlatesAndRejectsACube) {
    QTemporaryDir dir;
    const auto file = dir.filePath("pair.step");
    auto plate = BRepPrimAPI_MakeBox(60, 40, 1.6).Shape();
    const std::vector<kernel::ExportPart> parts{{"Plate", {{"Plate", plate}}}};
    const std::vector<kernel::StepInstance> copies{{0, "Lower", {}}, {0, "Upper", boardPosition(0, 0, 10)}};
    ASSERT_TRUE(kernel::exportAssembly("Pair", parts, copies, file.toStdWString(), kernel::ExportFormat::Step).ok);
    EXPECT_THROW(fromFile(file), ChoosePlate);
    doc::BoardOptions options;
    options.plate = 2;
    EXPECT_EQ(fromFile(file, options)->placements.size(), 1u);
    auto cube = BRepPrimAPI_MakeBox(10, 10, 10).Shape();
    ASSERT_TRUE(kernel::exportBodies({{"Cube", cube}}, file.toStdWString(), kernel::ExportFormat::Step).ok);
    try {
        fromFile(file);
        FAIL();
    } catch (const std::runtime_error& e) {
        EXPECT_NE(std::string(e.what()).find("No board plate"), std::string::npos);
    }
}

// A chip as many solids of one definition, and one as an assembly of a body and its pins.
TEST(BoardStep, BodyAndPinsAreOnePart) {
    QTemporaryDir dir;
    const auto file = dir.filePath("chips.step");
    const auto pin = BRepPrimAPI_MakeBox(gp_Pnt(-0.2, -0.2, 0), 0.4, 0.4, 0.5).Shape();
    const auto body = BRepPrimAPI_MakeBox(gp_Pnt(-3, -2, 0.5), 6, 4, 1).Shape();
    kernel::ExportPart chip{"SOIC-8", {{"Body", body}}};
    for (int i = 0; i < 4; ++i) chip.bodies.push_back({"Pin" + std::to_string(i + 1), pin.Moved(TopLoc_Location(boardPosition(i - 1.5, 2.3, 0)))});
    const std::vector<kernel::ExportPart> parts{
        {"Plate", {{"Plate", drill(BRepPrimAPI_MakeBox(60, 40, 1.6).Shape(), 52)}}}, chip, {"Case", {{"Case", body}}}, {"Pin1", {{"Pin1", pin}}}};
    using Use = kernel::StepGroup::Use;
    std::vector<kernel::StepGroup> groups{
        {"TO-92", {{false, 2, "Case1", {}}, {false, 3, "Pin1", boardPosition(-1, 2.3, 0)}, {false, 3, "Pin2", boardPosition(1, 2.3, 0)}}},
        {"Card", {{false, 0, "PCB1", {}}, Use{false, 1, "U1", boardPosition(10, 10, 1.6)}, Use{false, 1, "U2", boardPosition(20, 10, 1.6)},
                  Use{true, 0, "Q1", boardPosition(40, 20, 1.6)}, Use{true, 0, "Q2", boardPosition(40, 30, 1.6)}}}};
    std::vector<kernel::StepInstance> placed{{0, "PCB1", {}}, {1, "U1", boardPosition(10, 10, 1.6)}, {1, "U2", boardPosition(20, 10, 1.6)}};
    for (double y : {20., 30.}) placed.insert(placed.end(), {{2, "Case1", boardPosition(40, y, 1.6)}, {3, "Pin1", boardPosition(39, y + 2.3, 1.6)}, {3, "Pin2", boardPosition(41, y + 2.3, 1.6)}});
    const auto out = kernel::exportAssembly("Card", parts, placed, file.toStdWString(), kernel::ExportFormat::Step, {}, groups);
    ASSERT_TRUE(out.ok) << out.error;
    const auto snapshot = fromFile(file);
    std::vector<std::string> names;
    for (const auto& p : snapshot->placements) {
        names.push_back(p.reference);
        EXPECT_FALSE(p.guessed) << p.reference;
    }
    EXPECT_EQ(names, (std::vector<std::string>{"U1", "U2", "Q1", "Q2"}));
    EXPECT_EQ(snapshot->models.size(), 3u); // the plate and each kind once
    doc::Document part(doc::DocumentType::Part, "Card");
    const auto id = applyBoard(part, snapshot);
    ASSERT_EQ(part.model().bodies.size(), 5u);
    EXPECT_NEAR(kernel::shapeVolume(part.model().bodies[1].named.shape), 24 + 4 * 0.08, 1e-6);
    EXPECT_NEAR(kernel::shapeVolume(part.model().bodies[3].named.shape), 24 + 2 * 0.08, 1e-6);
    EXPECT_TRUE(messages(*previewReload(part.model(), id)).empty());
}

TEST(BoardStep, ThreeHundredParts) {
    QTemporaryDir dir;
    const auto file = dir.filePath("parts.step");
    bench::writeStepBoard(file);
    doc::Document part(doc::DocumentType::Part, "Card");
    applyBoard(part, fromFile(file));
    EXPECT_TRUE(bench::stepBoardCorrect(part.model()));
}

} // namespace
} // namespace bl::board
