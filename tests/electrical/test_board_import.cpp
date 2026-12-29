#include "assembly/AssemblyRebuild.h"
#include "assembly/MateGeometry.h"
#include "bench/BoardReload.h"
#include "doc/PartFile.h"
#include "kernel/Import.h"
#include "kernel/ShapeInfo.h"

#include <BRepPrimAPI_MakeBox.hxx>

#include <QTemporaryDir>

#include <gtest/gtest.h>

namespace bl::board {
namespace {

QByteArray revision(char letter) {
    QFile input(QFileInfo(__FILE__).absoluteDir().filePath(QStringLiteral("data/board-30-%1.board_pcb").arg(letter)));
    if (!input.open(QIODevice::ReadOnly)) throw std::runtime_error("Missing test board.");
    return input.readAll();
}

void write(const QString& path, const QByteArray& text) {
    QFile out(path);
    ASSERT_TRUE(out.open(QIODevice::WriteOnly));
    ASSERT_EQ(out.write(text), text.size());
}

kernel::FaceRef face(const doc::PartModel& part, const std::string& role) {
    for (const auto& body : part.bodies) {
        for (const auto& [surface, name] : body.named.faces) {
            if (kernel::boardRole(name) == role) return kernel::referenceTo(body.named, surface);
        }
    }
    ADD_FAILURE() << role;
    return {};
}

TEST(BoardImport, PreviewKeepsAllButTheLostMateAndUndoRestoresIt) {
    QTemporaryDir dir;
    const auto path = dir.filePath("card.board_pcb");
    write(path, revision('a'));
    doc::Document part(doc::DocumentType::Part, "Card");
    const auto id = applyBoard(part, fromFile(path));
    part.markSaved();
    auto old = std::make_shared<doc::PartModel>(part.model());
    const auto snapshot = old->feature(id)->board;
    ASSERT_EQ(snapshot->placements.size(), 28u);
    EXPECT_EQ(snapshot->holes.size(), 4u);
    ASSERT_EQ(snapshot->link->checksum.size(), 64);
    EXPECT_TRUE(messages(*previewReload(*old, id)).empty());
    assembly::AssemblyModel a;
    auto& card = a.components.emplace_back();
    card.part = old;
    card.fileId = old->fileId;
    card.fixed = true;
    const auto cardId = card.id;
    for (const auto& role : {"top", "J1/left", "U1", "R26"}) {
        auto& gauge = a.components.emplace_back();
        gauge.part = old;
        auto& m = a.mates.emplace_back();
        m.name = QStringLiteral("Gauge%1").arg(a.mates.size());
        m.refs[0].component = cardId;
        m.refs[0].face = face(*old, role);
        m.refs[1].component = gauge.id;
        m.refs[1].kind = assembly::MateRef::Kind::Plane;
        m.refs[1].plane = m.name == "Gauge2" ? 1 : 0;
        assembly::orient(a, m);
    }
    assembly::solve(a);
    for (const auto& m : a.mates) ASSERT_EQ(m.state, assembly::MateState::Ok) << m.message.toStdString();
    write(path, revision('b'));
    const auto preview = previewReload(part.model(), id, {&a});
    const QStringList expected{"J1 moved 3 mm", "U1 turned 90°",
                               "C1 added", "R26 removed", "Mate Gauge4 loses R26"};
    EXPECT_EQ(messages(*preview), expected) << messages(*preview).join(", ").toStdString();
    EXPECT_FALSE(part.isModified());
    EXPECT_EQ(part.model().features[0].board, snapshot);
    EXPECT_NE(preview->link->checksum, snapshot->link->checksum);
    applyBoard(part, preview, id);
    a.components[0].part = std::make_shared<doc::PartModel>(part.model());
    assembly::solve(a);
    for (int i = 0; i < 3; ++i) EXPECT_EQ(a.mates[i].state, assembly::MateState::Ok);
    EXPECT_EQ(a.mates[3].state, assembly::MateState::Broken);
    const auto output = dir.filePath("card.blpart");
    ASSERT_TRUE(doc::savePart(part.model(), output));
    auto loaded = doc::loadPart(output);
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_EQ(messages(*loaded.model.feature(id)->board), expected);
    part.undo();
    EXPECT_FALSE(part.isModified());
    EXPECT_EQ(part.model().features[0].board, snapshot);
    a.components[0].part = std::make_shared<doc::PartModel>(part.model());
    assembly::solve(a);
    for (const auto& m : a.mates) EXPECT_EQ(m.state, assembly::MateState::Ok);
    part.redo();
    EXPECT_EQ(part.model().feature(id)->board, preview);
}

TEST(BoardImport, ReportsLostSketchAndLink) {
    QTemporaryDir dir;
    const auto path = dir.filePath("card.board_pcb");
    write(path, revision('a'));
    doc::Document d(doc::DocumentType::Part, "Card");
    const auto id = applyBoard(d, fromFile(path));
    auto part = d.model();
    auto& sketch = part.sketches.emplace_back();
    sketch.name = "Seat";
    sketch.face = face(part, "R26");
    auto other = std::make_shared<doc::PartModel>();
    auto& f = other->features.emplace_back();
    f.name = "Limit";
    auto& link = other->external.emplace_back();
    link.feature = f.id;
    link.sourceFile = part.fileId;
    link.face = *sketch.face;
    assembly::AssemblyModel context;
    auto& c = context.components.emplace_back();
    c.name = "Lid";
    c.part = other;
    write(path, revision('b'));
    const auto rows = messages(*previewReload(part, id, {&context}));
    EXPECT_TRUE(rows.contains("Sketch Seat loses R26"));
    EXPECT_TRUE(rows.contains("Link Limit in Lid loses R26"));
}

TEST(BoardImport, IdBeforeReferenceAndGeometryChanges) {
    QTemporaryDir dir;
    const auto path = dir.filePath("card.board_pcb");
    auto text = revision('a');
    write(path, text);
    doc::Document d(doc::DocumentType::Part, "Card");
    const auto id = applyBoard(d, fromFile(path));
    text.replace("\"J1\"", "\"J9\"").replace("Trial:Header2", "Trial:Header3").replace("\"Input\"", "\"Output\"");
    text.replace("(thickness 1.6)", "(thickness 2)").replace("(drill 3)", "(drill 3.5)");
    text.replace("90 60", "91 60");
    write(path, text);
    const auto next = previewReload(d.model(), id);
    const auto rows = messages(*next);
    for (const auto& line : {"J1 renamed to J9", "J9 kind changed from Trial:Header2 to Trial:Header3",
                              "J9 value changed from Input to Output", "H1 hole changed to 3.5 mm, unplated",
                              "Thickness changed from 1.6 to 2 mm", "Outline changed"}) {
        EXPECT_TRUE(rows.contains(line)) << line;
    }
    applyBoard(d, next, id);
    EXPECT_TRUE(d.model().body(doc::boardPartId(id, "J1")));
    EXPECT_EQ(next->placements.front().reference, "J9");
    EXPECT_TRUE(messages(*previewReload(d.model(), id)).empty());
}

TEST(BoardImport, StepModelsBoxesFiltersAndMissingFile) {
    QTemporaryDir dir;
    const auto path = dir.filePath("card.board_pcb");
    write(path, revision('a'));
    doc::BoardOptions options;
    options.heights["Trial:Header2"] = 8'000'000;
    options.minimumHeight = 3'000'000;
    options.bottomUp = true;
    const auto simple = fromFile(path, options);
    ASSERT_EQ(simple->placements.size(), 1u);
    EXPECT_TRUE(simple->placements.front().bottom);
    EXPECT_EQ(simple->placements.front().angle, -90);
    EXPECT_EQ(simple->placements.front().at.y, 30'000'000);
    EXPECT_TRUE(simple->models.empty());
    const auto model = dir.filePath("Header2.step");
    ASSERT_TRUE(kernel::exportStep(BRepPrimAPI_MakeBox(2., 3., 7.).Shape(), model.toStdWString()));
    options.modelFolder = dir.path().toStdString();
    const auto detailed = fromFile(path, options);
    ASSERT_EQ(detailed->models.size(), 1u);
    ASSERT_EQ(detailed->placements.size(), 1u);
    EXPECT_NEAR(double(detailed->placements.front().height), 7'000'000., 2.);
    saveBoardPart(detailed, newBoardFile(path));
    EXPECT_THROW(saveBoardPart(detailed, path), std::runtime_error);
    options.withParts = false;
    const auto plate = fromFile(path, options);
    EXPECT_TRUE(plate->placements.empty());
    EXPECT_EQ(plate->holes.size(), 4u);
    doc::Document d(doc::DocumentType::Part, "Card");
    const auto id = applyBoard(d, plate);
    {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::ReadWrite));
        ASSERT_TRUE(file.setFileTime(QDateTime::currentDateTimeUtc().addSecs(60), QFile::FileModificationTime));
    }
    EXPECT_TRUE(sourceStatus(*plate).isEmpty()); // written again as it was
    write(path, revision('a').replace("(end 90 0)", "(end 80 0)"));
    {
        QFile file(path);
        ASSERT_TRUE(file.open(QIODevice::ReadWrite));
        ASSERT_TRUE(file.setFileTime(QDateTime::currentDateTimeUtc().addSecs(120), QFile::FileModificationTime));
    }
    EXPECT_TRUE(sourceStatus(*plate).contains("newer"));
    EXPECT_THROW(previewReload(d.model(), id), std::exception);
    ASSERT_TRUE(QFile::remove(path));
    EXPECT_FALSE(sourceStatus(*plate).isEmpty());
    EXPECT_THROW(previewReload(d.model(), id), std::runtime_error);
    EXPECT_EQ(d.model().feature(id)->board, plate);
}

// What boards made in practice have: models below a library folder, screw holes joined to ground, the same reference
// more than once, vias.
const QByteArray usual = R"((board_pcb (version 20240108) (general (thickness 1.6))
    (gr_rect (start 0 0) (end 30 40) (layer "Edge.Cuts")) (net 1 "GND") (net 2 "A")
    (footprint "Lib:Plug" (layer "F.Cu") (at 10 10) (property "Reference" "J1")
      (pad "1" thru_hole oval (at 0 0) (size 3 2) (drill oval 2 1) (layers "*.Cu") (net 2 "A"))
      (pad "2" thru_hole circle (at 0 3) (size 2 2) (drill 1) (layers "*.Cu") (net 1 "GND"))
      (model "${MODELS}/Plug.shapes/Plug.wrl" (offset (xyz 0 0 0)) (scale (xyz 1 1 1)) (rotate (xyz 0 0 90))))
    (footprint "MountingHole:Hole_Pad_Via" (layer "F.Cu") (at 20 20) (property "Reference" "H1")
      (pad "1" thru_hole circle (at 1.9 0) (size 0.8 0.8) (drill 0.5) (layers "*.Cu") (net 1 "GND"))
      (pad "1" thru_hole circle (at 0 0) (size 6 6) (drill 3.2) (layers "*.Cu") (net 1 "GND")))
    (footprint "Lib:Mark" (layer "F.Cu") (at 5 30) (property "Reference" "REF**")
      (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu")))
    (footprint "Lib:Mark" (layer "F.Cu") (at 25 30) (property "Reference" "REF**")
      (pad "1" smd circle (at 0 0) (size 1 1) (layers "F.Cu")))
    (via (at 15 5) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))
    (via (at 16 5) (size 0.8) (drill 0.4) (layers "F.Cu" "B.Cu") (net 1))))";

TEST(BoardImport, ABoardAsTheyAreMade) {
    QTemporaryDir dir;
    const auto path = dir.filePath("usual.board_pcb");
    write(path, usual);
    ASSERT_TRUE(QDir(dir.path()).mkpath("models/Plug.shapes"));
    ASSERT_TRUE(kernel::exportStep(BRepPrimAPI_MakeBox(gp_Pnt(0, 0, -3), gp_Pnt(8, 2, 5)).Shape(),
                                   dir.filePath("models/Plug.shapes/Plug.step").toStdWString()));
    doc::BoardOptions options;
    options.modelFolder = dir.filePath("models").toStdString();
    const auto board = fromFile(path, options);
    ASSERT_EQ(board->placements.size(), 3u); // the hole for a screw is no part
    EXPECT_EQ(board->placements[0].height, 5'000'000); // above the board
    ASSERT_EQ(board->models.size(), 1u);
    const auto bounds = kernel::shapeBounds(board->models.begin()->second); // a quarter turn clockwise
    EXPECT_NEAR(bounds[0], 0, 0.01);
    EXPECT_NEAR(bounds[1], -8, 0.01);
    EXPECT_NEAR(bounds[3], 2, 0.01);
    EXPECT_NEAR(bounds[4], 0, 0.01);
    EXPECT_EQ(board->placements[1].key, "REF**");
    EXPECT_EQ(board->placements[2].key, "REF**.2");
    ASSERT_EQ(board->holes.size(), 2u); // without the small ones in its ring
    EXPECT_EQ(board->holes[1].name, "H1");
    EXPECT_EQ(board->holes[1].diameter, 3'200'000);
    options.vias = true;
    doc::Document d(doc::DocumentType::Part, "Card");
    const auto id = applyBoard(d, fromFile(path, options));
    EXPECT_EQ(d.model().feature(id)->board->holes.size(), 5u);
    EXPECT_TRUE(d.model().bodies[0].color && d.model().bodies[2].color); // the plate and a box
    EXPECT_EQ(d.model().bodies.size(), 4u);

    auto text = usual;
    text.replace("(at 10 10)", "(at 12 10)").replace("(at 15 5)", "(at 14 5)").replace("(at 16 5)", "(at 13 5)");
    write(path, text);
    EXPECT_EQ(messages(*previewReload(d.model(), id)).join("; ").toStdString(), "2 via(s) moved; J1 moved 2 mm");
    text.replace("(at 0 3)", "(at 0 4)").replace("REF**", "FID");
    write(path, text);
    const auto next = previewReload(d.model(), id);
    EXPECT_TRUE(messages(*next).contains("J1 pins or nets changed"));
    EXPECT_NO_THROW(applyBoard(d, next, id));
}

TEST(BoardImport, ReloadFiveHundredWithProgress) {
    QTemporaryDir dir;
    bench::LinkedBoard board(dir.filePath("parts.board_pcb"));
    board.reload();
    EXPECT_TRUE(board.correct());
}

} // namespace
} // namespace bl::board
