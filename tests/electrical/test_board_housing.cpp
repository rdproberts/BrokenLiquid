#include "bench/BoardHousing.h"
#include "doc/Archive.h"
#include "doc/PartFile.h"
#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepBndLib.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTemporaryDir>
#include <gtest/gtest.h>

namespace bl::board {
namespace {

QString sample(QChar version) {
    return QFileInfo(__FILE__).absoluteDir().filePath(QStringLiteral("data/board-30-%1.board_pcb").arg(version));
}

// Measure the actual named walls and caps of the housing, independently of
// the position stored on the link.
gp_Pnt centre(const doc::PartModel& m, const std::string& role) {
    Bnd_Box box;
    for (const auto& body : m.bodies)
        for (const auto& [face, name] : body.named.faces)
            if (name.find(role) != std::string::npos) BRepBndLib::AddOptimal(face, box, false, false);
    if (box.IsVoid()) {
        ADD_FAILURE() << "No face with role " << role;
        return {};
    }
    return gp_Pnt((box.CornerMin().XYZ() + box.CornerMax().XYZ()) * 0.5);
}

void measure(const bench::BoardHousing& model, double x, double dx = 0, double z = 9) {
    const auto& m = model.result();
    EXPECT_LT(centre(m, "/Opening/J1/Through").Distance(gp_Pnt(x, -30, 19)), 0.01);
    EXPECT_LT(centre(m, "/Boss(H1)/EndCap").Distance(gp_Pnt(5 + dx, -5, z)), 0.01);
    EXPECT_LT(centre(m, "/Boss(H2)/EndCap").Distance(gp_Pnt(85 + dx, -55, z)), 0.01);
}

TEST(BoardHousing, ReloadAndUndoInABox) {
    QTemporaryDir dir;
    const auto file = dir.filePath("board.board_pcb");
    ASSERT_TRUE(QFile::copy(sample('a'), file));
    bench::BoardHousing model(fromFile(file));
    model.build();
    measure(model, 6);
    EXPECT_TRUE(model.result().feature(model.holes.id)->message.contains("J1"));
    ASSERT_TRUE(QFile::remove(file));
    ASSERT_TRUE(QFile::copy(sample('b'), file));
    applyBoard(model.card, previewReload(model.card.model(), model.board), model.board);
    auto update = [&] {
        model.assembly.components.front().part = std::make_shared<doc::PartModel>(model.card.model());
        assembly::refreshReferences(model.assembly);
    };
    update();
    measure(model, 9);
    auto path = dir.filePath("Enclosure.blpart");
    ASSERT_TRUE(doc::savePart(model.result(), path));
    const auto manifest = QJsonDocument::fromJson(doc::readArchiveEntry(path, QStringLiteral("manifest.json"))).object();
    EXPECT_EQ(manifest["schema"].toInt(), 2); // older programs would lose the link to the board
    auto read = doc::loadPart(path);
    ASSERT_TRUE(read.ok) << read.error.toStdString();
    doc::rebuild(read.model);
    EXPECT_NEAR(centre(read.model, "/Opening/J1/Through").X(), 9, 0.01);
    EXPECT_NEAR(centre(read.model, "/Boss(H1)/EndCap").Z(), 9, 0.01);
    model.card.undo();
    update();
    measure(model, 6);
}

TEST(BoardHousing, MoveLikeTheScenario) {
    bench::BoardHousing model(bench::housingBoard());
    model.build();
    measure(model, 6);
    model.move();
    EXPECT_TRUE(model.followed());
    measure(model, 9, 3, 10);
}

TEST(BoardHousing, InclinedOutsideWall) {
    bench::BoardHousing model(bench::housingBoard(), 0.08);
    model.build();
    const auto& m = model.result();
    ASSERT_NE(m.feature(model.holes.id)->state, doc::FeatureState::Error);
    EXPECT_NEAR(centre(m, "/Opening/J1/Through").X(), 6, 0.01);
    EXPECT_TRUE(kernel::isValid(m.bodies.back().shape));
}

TEST(BoardHousing, LostConnectorCanKeepOrRemoveTheCut) {
    for (bool keep : {true, false}) {
        QTemporaryDir dir;
        const auto file = dir.filePath("change.board_pcb");
        ASSERT_TRUE(QFile::copy(sample('a'), file));
        bench::BoardHousing model(fromFile(file), 0, "R26");
        auto fit = std::make_shared<doc::BoardFit>(*model.holes.boardFit);
        fit->keepMissing = keep;
        model.holes.boardFit = fit;
        model.build();
        auto after = std::make_shared<doc::PartModel>(model.card.model());
        ASSERT_TRUE(QFile::remove(file));
        ASSERT_TRUE(QFile::copy(sample('b'), file));
        const auto snapshot = previewReload(model.card.model(), model.board, {&model.assembly});
        EXPECT_TRUE(messages(*snapshot).join(' ').contains(keep ? "keeps the shape for R26" : "leaves out R26"));
        after->feature(model.board)->board = snapshot;
        doc::rebuild(*after);
        model.assembly.components.front().part = after;
        assembly::refreshReferences(model.assembly);
        const auto& m = model.result();
        const auto& f = *m.feature(model.holes.id);
        EXPECT_EQ(f.state, doc::FeatureState::Warning);
        EXPECT_TRUE(f.message.contains("R26")) << f.message.toStdString();
        EXPECT_TRUE(f.boardFit->places.front().missing);
        const auto volume = kernel::computeStats(m.bodies.back().shape).volume;
        if (keep) EXPECT_LT(volume, 14000 - 0.01);
        else EXPECT_NEAR(volume, 14000, 0.01);
    }
}

TEST(BoardHousing, OverlappingClearancesUseOriginalWallDepth) {
    auto board = std::make_shared<doc::BoardShape>(*bench::housingBoard());
    auto next = board->placements.front();
    next.reference = "J2";
    next.at.x += 5 * planar::kPerMm;
    board->placements.push_back(next);
    bench::BoardHousing model(board);
    auto fit = std::make_shared<doc::BoardFit>(*model.holes.boardFit);
    fit->places.emplace_back().label = "J2";
    fit->clearance = 4;
    model.holes.boardFit = fit;
    model.build();
    EXPECT_NEAR(kernel::computeStats(model.result().bodies.back().shape).volume, 14000 - 17 * 10 * 2, 0.01);
}

TEST(BoardHousing, OutlineKeepsNotch) {
    auto board = std::make_shared<doc::BoardShape>(*bench::housingBoard());
    auto& p = board->placements.front();
    p.body = "notched";
    const auto box = [](double x, double y, double w, double d) {
        return kernel::namedImport(BRepPrimAPI_MakeBox(gp_Pnt(x, y, 0), w, d, 8).Shape(), "Box");
    };
    board->models[p.body] = kernel::cut(box(-2, -2, 4, 4), box(0, 0, 3, 3)).shape;
    bench::BoardHousing model(board);
    auto fit = std::make_shared<doc::BoardFit>(*model.holes.boardFit);
    fit->profile = doc::BoardFit::Profile::Outline;
    fit->clearance = 0;
    model.holes.boardFit = fit;
    model.build();
    EXPECT_NEAR(kernel::computeStats(model.result().bodies.back().shape).volume, 14000 - 24, 0.01);
}

} // namespace
} // namespace bl::board
