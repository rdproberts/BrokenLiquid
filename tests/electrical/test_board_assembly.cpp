// A board design as a component: what is joined to it stays joined while the board is worked on, and everything that works with
// parts works with it.

#include "BoardHand.h"
#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/Bom.h"
#include "assembly/Interference.h"
#include "assembly/MateGeometry.h"
#include "assembly/SubAssembly.h"
#include "board/BoardDocument.h"
#include "board/DesignFile.h"
#include "board/SolidDocument.h"
#include "board/Taken.h"
#include "doc/Archive.h"
#include "doc/PartFile.h"
#include "doc/PartModel.h"
#include "doc/Rebuild.h"
#include "drawing/AutoDrawing.h"
#include "drawing/DrawingDocument.h"
#include "drawing/DrawingFile.h"
#include "drawing/DrawingRebuild.h"
#include "drawing/Annotations.h"
#include "drawing/Package.h"
#include "kernel/ShapeInfo.h"
#include "python/Host.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>

#include <gtest/gtest.h>

#include <array>
#include <set>

namespace bl::board {
namespace {

using namespace byhand;
using assembly::AssemblyModel;
using assembly::Mate;
using assembly::MateRef;
using assembly::MateState;
using assembly::MateType;

std::shared_ptr<doc::PartModel> partOf(const TopoDS_Shape& shape, const QString& name) {
    auto part = std::make_shared<doc::PartModel>();
    doc::addImport(*part, shape, name, {});
    doc::rebuild(*part);
    return part;
}

kernel::FaceRef faceWhere(const doc::PartModel& part, const std::function<bool(const TopoDS_Face&)>& pick) {
    for (const doc::Body& body : part.bodies) {
        for (const auto& [face, name] : body.named.faces) {
            if (pick(face)) {
                return kernel::referenceTo(body.named, face);
            }
        }
    }
    ADD_FAILURE() << "no such face";
    return {};
}
// The flat face that lies at `value` on an axis (0, 1, 2) and looks that way (`sign`).
auto flat(int axis, double value, int sign) {
    return [=](const TopoDS_Face& face) {
        const auto box = kernel::shapeBounds(face);
        const auto plane = kernel::planeOfFace(face);
        const gp_Dir way = plane ? plane->Axis().Direction() : gp_Dir(0, 0, 1);
        return plane && std::abs(box[axis] - value) < 1e-4 && std::abs(box[axis + 3] - value) < 1e-4 && way.Coord(axis + 1) * sign > 0.9;
    };
}
auto round(double radius) {
    return [=](const TopoDS_Face& face) {
        const BRepAdaptor_Surface surface(face);
        return surface.GetType() == GeomAbs_Cylinder && std::abs(surface.Cylinder().Radius() - radius) < 1e-6;
    };
}

// A card of 60 x 40 x 1.6 with a connector of 4 x 2 x 1 and a tower on it at (5, 5), and a hole of 3.2 for a screw at (50, 30). In
// the assembly a block of 10 x 10 x 10 stands against the connector's right side, and a pin through the hole.
class BoardAssembly : public ::testing::Test {
protected:
    QTemporaryDir dir;
    Hand card;
    Component connector, screw;
    QString cardFile, blockFile, pinFile, file;
    AssemblyModel a;
    assembly::PartCache cache;

    void SetUp() override {
        python::documentTypes(); // the readers of files belong to them
        const TopoDS_Shape plate = BRepPrimAPI_MakeBox(4., 2., 1.).Shape(), tower = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 1), gp_Pnt(1, 1, 3)).Shape();
        card.d.models.insert("tower.step", stepOf(BRepAlgoAPI_Fuse(plate, tower).Shape()));
        connector = card.add("J1", drilled("L", {{.at = at(1, 1), .size = at(1, 1)}, {.at = at(3, 1), .size = at(1, 1)}}), {at(5, 5), 0}, {.model = "tower.step"});
        screw = card.add("MH1", drilled("Screw", {hole(0, 0, 3.2, false)}), {at(50, 30), 0});
        cardFile = dir.filePath("card.blpcb"), blockFile = dir.filePath("block.blpart"), pinFile = dir.filePath("pin.blpart");
        file = dir.filePath("box.blasm");
        save();
        ASSERT_TRUE(doc::savePart(*partOf(BRepPrimAPI_MakeBox(10., 10., 10.).Shape(), "block"), blockFile));
        ASSERT_TRUE(doc::savePart(*partOf(BRepPrimAPI_MakeCylinder(1.5, 20.).Shape(), "pin"), pinFile));
        insert(cardFile).fixed = true;
        insert(blockFile).placement.position = gp_XYZ(12, 1, 7);
        insert(pinFile).placement.position = gp_XYZ(48, 28, 5);
        rebuild();
        ASSERT_TRUE(a.components[0].part) << a.components[0].message.toStdString();
        const doc::PartModel &board = *a.components[0].part, &block = *a.components[1].part, &pin = *a.components[2].part;
        mate(MateType::Coincident, 1, faceWhere(block, flat(0, 0, -1)), faceWhere(board, flat(0, 9, 1)));
        mate(MateType::Coincident, 1, faceWhere(block, flat(2, 0, -1)), faceWhere(board, flat(2, 1.6, 1)));
        mate(MateType::Coincident, 1, faceWhere(block, flat(1, 0, -1)), faceWhere(board, flat(1, 5, -1)));
        mate(MateType::Concentric, 2, faceWhere(pin, round(1.5)), faceWhere(board, round(1.6)));
        mate(MateType::Coincident, 2, faceWhere(pin, flat(2, 0, -1)), faceWhere(board, flat(2, 1.6, 1)));
        rebuild();
        expectJoined();
    }

    void save() {
        settle(card.d);
        QString error;
        ASSERT_TRUE(saveDesign(card.d, cardFile, &error)) << error.toStdString();
        QFile stamp(cardFile); // two saves of a test can fall into one tick of the clock
        ASSERT_TRUE(stamp.open(QIODevice::ReadWrite));
        stamp.setFileTime(QDateTime::currentDateTime().addSecs(++m_saves), QFileDevice::FileModificationTime);
    }
    assembly::Component& insert(const QString& path) {
        assembly::Component c;
        c.file = path;
        c.name = assembly::componentName(a, path);
        a.components.push_back(c);
        return a.components.back();
    }
    void mate(MateType type, int mover, const kernel::FaceRef& own, const kernel::FaceRef& on) {
        Mate m;
        m.type = type;
        m.name = assembly::mateName(a, type);
        m.refs = {MateRef{.kind = MateRef::Kind::Face, .component = a.components[static_cast<std::size_t>(mover)].id, .face = own},
                  MateRef{.kind = MateRef::Kind::Face, .component = a.components[0].id, .face = on}};
        assembly::orient(a, m);
        a.mates.push_back(m);
    }
    void rebuild() { assembly::rebuild(a, cache, dir.path()); }
    void expectAt(int component, double x, double y, double z) const {
        const gp_XYZ now = gp_Pnt(0, 0, 0).Transformed(a.components[static_cast<std::size_t>(component)].placement.trsf()).XYZ();
        EXPECT_NEAR(now.X(), x, 1e-5) << component;
        EXPECT_NEAR(now.Y(), y, 1e-5) << component;
        EXPECT_NEAR(now.Z(), z, 1e-5) << component;
    }
    void expectJoined(double dx = 0, double dy = 0) const {
        for (const Mate& m : a.mates) {
            EXPECT_EQ(m.state, MateState::Ok) << m.name.toStdString() << ": " << m.message.toStdString();
        }
        // The connector's right side is at 5 + 4, its front at 5, and the board is 1.6 thick.
        expectAt(1, 9 + dx, 5 + dy, 1.6);
        expectAt(2, 50, 30, 1.6);
    }
    void reopen() {
        QString error;
        ASSERT_TRUE(assembly::saveAssembly(a, file, &error)) << error.toStdString();
        assembly::LoadedAssembly loaded = assembly::loadAssembly(file);
        ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
        a = std::move(loaded.model);
        cache.clear();
        rebuild();
    }

private:
    int m_saves = 0;
};

TEST_F(BoardAssembly, WhatIsMatedToItFollowsTheLayout) {
    reopen();
    expectJoined();

    card.move(connector, {at(20, 12), 0});
    save();
    rebuild(); // the file is newer than what was read
    expectJoined(15, 7);
    reopen();
    expectJoined(15, 7);

    // Turned a quarter: its right side looks up in y now, at 12 + 4, and its front to the right, at 20 + 0.
    card.move(connector, {at(20, 12), 90});
    save();
    rebuild();
    for (const Mate& m : a.mates) {
        EXPECT_EQ(m.state, MateState::Ok) << m.message.toStdString();
    }
    expectAt(1, 20, 16, 1.6);

    // On the bottom, mirrored: what was its right side looks to the left, at 20 - 4.
    card.move(connector, {at(20, 12), 0, true});
    save();
    rebuild();
    const auto side = assembly::mateGeometry(a.mates[0].refs[1], a.components[0].part.get());
    ASSERT_EQ(side.status, kernel::RefStatus::Exact);
    EXPECT_NEAR(kernel::shapeBounds(kernel::resolve({&a.components[0].part->bodies.back().named}, a.mates[0].refs[1].face).face)[0], 16, 1e-4);
}

TEST_F(BoardAssembly, AHoleMovesWithItsPartAndAnotherReferenceChangesNothing) {
    card.move(screw, {at(45, 20), 0});
    for (board::Component& c : card.d.circuit.components) {
        c.reference = c.reference == "J1" ? "X7" : "MH4";
    }
    settle(card.d);
    takeAll(card.d);
    save();
    rebuild();
    EXPECT_EQ(a.components[0].part->bodies.back().name, "X7");
    for (const Mate& m : a.mates) {
        EXPECT_EQ(m.state, MateState::Ok) << m.message.toStdString();
    }
    expectAt(1, 9, 5, 1.6);
    expectAt(2, 45, 20, 1.6);
}

TEST_F(BoardAssembly, APartTakenOffTheBoardIsMissedInWords) {
    card.d.circuit.components.removeFirst();
    for (const Placement* p : card.d.layout.placements.sorted()) {
        if (p->component == connector.id) {
            card.d.layout.placements.remove(p->id);
            break;
        }
    }
    save();
    rebuild();
    EXPECT_EQ(a.mates[0].state, MateState::Broken);
    EXPECT_FALSE(a.mates[0].message.isEmpty());
    EXPECT_FALSE(a.mates[0].message.contains(connector.id.toString(QUuid::WithoutBraces))) << a.mates[0].message.toStdString();
    EXPECT_EQ(a.mates[1].state, MateState::Ok);
    EXPECT_EQ(a.mates[3].state, MateState::Ok);
}

TEST_F(BoardAssembly, ABoardThatHasMovedIsFoundByItsId) {
    ASSERT_TRUE(QDir(dir.path()).mkdir("electronics"));
    ASSERT_TRUE(assembly::saveAssembly(a, file));
    ASSERT_TRUE(QFile::rename(cardFile, dir.filePath("electronics/card v2.blpcb")));
    a = assembly::loadAssembly(file).model;
    cache.clear();
    rebuild();
    EXPECT_TRUE(a.components[0].file.endsWith("electronics/card v2.blpcb")) << a.components[0].file.toStdString();
    expectJoined();
}

TEST_F(BoardAssembly, AFileThatIsNoBoardSaysSo) {
    QFile broken(cardFile);
    ASSERT_TRUE(broken.open(QIODevice::WriteOnly | QIODevice::Truncate));
    broken.write("no board");
    broken.setFileTime(QDateTime::currentDateTime().addSecs(100), QFileDevice::FileModificationTime);
    broken.close();
    rebuild();
    EXPECT_EQ(a.components[0].state, assembly::ComponentState::Failed);
    EXPECT_FALSE(a.components[0].message.isEmpty());
    EXPECT_TRUE(assembly::partFileId(cardFile).isNull());
}

TEST_F(BoardAssembly, InASubAssemblyAndASecondOneBeside) {
    ASSERT_TRUE(assembly::saveAssembly(a, file));
    const AssemblyModel inner = a;
    a = {};
    insert(file).fixed = true;
    assembly::Component& other = insert(file);
    other.fixed = true;
    other.placement.position = gp_XYZ(100, 0, 0);
    insert(blockFile).placement.position = gp_XYZ(130, 22, 9);
    rebuild();
    ASSERT_TRUE(a.components[1].part);
    const doc::PartModel& whole = *a.components[1].part;
    EXPECT_EQ(whole.bodies.size(), 4u); // the plate, the connector, the block and the pin
    ASSERT_EQ(whole.prints.size(), 1u);
    EXPECT_FALSE(whole.prints.front().print->layers().empty());
    // A mate through the sub-assembly to the connector's right side.
    Mate m;
    m.type = MateType::Coincident;
    m.name = "Side";
    m.refs = {MateRef{.kind = MateRef::Kind::Face, .component = a.components[2].id, .face = faceWhere(*a.components[2].part, flat(0, 0, -1))},
              MateRef{.kind = MateRef::Kind::Face, .component = a.components[1].id, .face = faceWhere(whole, flat(0, 9, 1))}};
    assembly::orient(a, m);
    a.mates.push_back(m);
    rebuild();
    EXPECT_NEAR(a.components[2].placement.position.X(), 109, 1e-5);
    card.move(connector, {at(20, 12), 0});
    save();
    rebuild();
    EXPECT_EQ(a.mates[0].state, MateState::Ok) << a.mates[0].message.toStdString();
    EXPECT_NEAR(a.components[2].placement.position.X(), 124, 1e-5);
    EXPECT_TRUE(assembly::usesFile(a, cardFile));
}

TEST_F(BoardAssembly, PatternsShareItAndSuppressedOnesAreNotThere) {
    assembly::ComponentPattern row;
    row.kind = assembly::ComponentPattern::Kind::Linear;
    row.name = "Row";
    row.seeds = {a.components[0].id};
    row.direction = MateRef{.kind = MateRef::Kind::Plane, .plane = 0}; // upwards, off the front plane
    row.count = 3;
    row.spacing = 12;
    a.patterns.push_back(row);
    rebuild();
    ASSERT_EQ(a.components.size(), 5u);
    EXPECT_EQ(a.components[4].part, a.components[0].part);
    EXPECT_NEAR(std::abs(a.components[4].placement.position.Z()), 24, 1e-9);
    EXPECT_EQ(assembly::billOfMaterials(a).front().quantity, 3);
    a.components[1].suppressed = true;
    a.components[0].hidden = true;
    rebuild();
    EXPECT_EQ(assembly::billOfMaterials(a).size(), 2u); // hidden ones are bought all the same
}

TEST_F(BoardAssembly, OverlapsAreFound) {
    EXPECT_TRUE(assembly::findInterferences(a).found.empty()); // side by side, and the pin is thinner than its hole
    a.mates.clear();
    a.components[1].placement.position = gp_XYZ(8, 0, 1.6); // over the last millimetre of the connector's plate, 1 x 2 x 1
    rebuild();
    const auto result = assembly::findInterferences(a);
    ASSERT_EQ(result.found.size(), 1u);
    EXPECT_NEAR(result.found.front().volume, 2, 1e-3);
}

TEST_F(BoardAssembly, PartsListAsOneLineOrWithWhatIsOnIt) {
    Footprint chip;
    chip.name = "0603";
    chip.pads = {{.number = "1", .at = at(-1, 0), .size = at(1, 1)}, {.number = "2", .at = at(1, 0), .size = at(1, 1)}};
    for (int i = 1; i <= 3; ++i) {
        card.add(QStringLiteral("R%1").arg(i), chip, {at(10.0 * i, 20), 0}).value = "10k";
    }
    save();
    insert(cardFile).placement.position = gp_XYZ(0, 0, 50);
    a.components.back().fixed = true;
    rebuild();

    const auto top = assembly::billOfMaterials(a);
    ASSERT_EQ(top.size(), 3u);
    EXPECT_EQ(top[0].partNumber, "card");
    EXPECT_EQ(top[0].quantity, 2);
    const auto kinds = assembly::bomKinds(a);
    ASSERT_EQ(kinds.size(), 2u); // no sub-assemblies here
    EXPECT_EQ(kinds[1].first, assembly::BomKind::WithBoards);

    const auto all = assembly::billOfMaterials(a, assembly::BomKind::WithBoards);
    const auto resistors = std::ranges::find_if(all, [](const auto& item) { return item.note.contains("R2"); });
    ASSERT_NE(resistors, all.end());
    EXPECT_EQ(resistors->quantity, 6); // three on each of two
    EXPECT_TRUE(resistors->onBoard);
    EXPECT_TRUE(resistors->file.isEmpty());
    EXPECT_EQ(all.front().partNumber, "card");
    EXPECT_EQ(all.front().quantity, 2);
    for (std::size_t i = 0; i < all.size(); ++i) {
        EXPECT_EQ(all[i].number, int(i) + 1);
    }

    // Another board has an R1 of its own: then the list says on which.
    EXPECT_EQ(resistors->note, "R1, R2, R3");
    Hand other;
    other.add("R1", chip, {at(10, 10), 0}).value = "10k";
    settle(other.d);
    ASSERT_TRUE(saveDesign(other.d, dir.filePath("second.blpcb")));
    insert(dir.filePath("second.blpcb"));
    rebuild();
    const auto both = assembly::billOfMaterials(a, assembly::BomKind::WithBoards);
    const auto shared = std::ranges::find_if(both, [](const auto& item) { return item.note.contains("R2"); });
    ASSERT_NE(shared, both.end());
    EXPECT_EQ(shared->quantity, 7);
    EXPECT_EQ(shared->note, "card: R1, R2, R3\nsecond: R1");
    a.components.pop_back();
    rebuild();

    AssemblyModel plain = a;
    std::erase_if(plain.components, [&](const auto& c) { return c.file == cardFile; });
    EXPECT_EQ(assembly::bomKinds(plain).size(), 1u);
    EXPECT_EQ(assembly::billOfMaterials(plain, assembly::BomKind::WithBoards).size(), assembly::billOfMaterials(plain).size());
}

TEST_F(BoardAssembly, ADrawingOfTheBoardAndOfTheAssembly) {
    using namespace drawing;
    ASSERT_TRUE(assembly::saveAssembly(a, file));
    DrawingModel m;
    View view;
    view.name = "Board";
    view.file = cardFile;
    view.orientation = Orientation::Front; // looks at the board from above
    const QUuid boardView = addView(m, m.sheets.front(), view);
    view.id = QUuid::createUuid();
    view.name = "Box";
    view.file = file;
    const QUuid boxView = addView(m, m.sheets.front(), view);
    drawing::rebuild(m, cache, dir.path());
    const auto circleAt = [&](double x, double y) {
        const View& v = *m.sheets.front().view(boardView);
        return v.projection && std::ranges::any_of(v.projection->lines, [&](const ViewLine& l) {
            if (l.edge.IsNull()) {
                return false;
            }
            const auto box = kernel::shapeBounds(l.edge);
            return std::abs(box[0] - (x - 1.6)) < 1e-3 && std::abs(box[3] - (x + 1.6)) < 1e-3 && std::abs(box[1] - (y - 1.6)) < 1e-3 && std::abs(box[4] - (y + 1.6)) < 1e-3;
        });
    };
    ASSERT_EQ(m.sheets.front().view(boardView)->state, ViewState::Ok) << m.sheets.front().view(boardView)->message.toStdString();
    EXPECT_TRUE(circleAt(50, 30));
    EXPECT_FALSE(circleAt(45, 20));

    // Its parts list with what is on the board. The kind is written only where it is used.
    const auto modelText = [&] {
        const QString path = dir.filePath("sheet.bldraw");
        EXPECT_TRUE(saveDrawing(m, path));
        return doc::readArchiveEntry(path, "model.json");
    };
    ASSERT_EQ(m.sheets.front().view(boxView)->state, ViewState::Ok) << m.sheets.front().view(boxView)->message.toStdString();
    const QUuid table = addBom(m, m.sheets.front(), boxView);
    ASSERT_FALSE(table.isNull());
    EXPECT_FALSE(modelText().contains("boardParts"));
    const auto before = tableRows(m, m.sheets.front(), *m.sheets.front().annotation(table));
    m.sheets.front().annotation(table)->bomKind = assembly::BomKind::WithBoards;
    EXPECT_TRUE(modelText().contains("boardParts"));
    const auto rows = tableRows(m, m.sheets.front(), *m.sheets.front().annotation(table));
    EXPECT_GT(rows.size(), before.size());
    EXPECT_TRUE(rows.front().contains("REFERENCES"));
    EXPECT_FALSE(before.front().contains("REFERENCES"));
    EXPECT_TRUE(std::ranges::any_of(rows, [](const QStringList& row) { return row.contains("J1"); }));
    LoadedDrawing loaded = loadDrawing(dir.filePath("sheet.bldraw"));
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_EQ(loaded.model.sheets.front().annotation(table)->bomKind, assembly::BomKind::WithBoards);

    // The layout changes, and the drawing with it.
    card.move(screw, {at(45, 20), 0});
    save();
    m = std::move(loaded.model);
    drawing::rebuild(m, cache, dir.path());
    EXPECT_TRUE(circleAt(45, 20));
    EXPECT_FALSE(circleAt(50, 30));
}

TEST_F(BoardAssembly, AWholeDrawingAtOnce) {
    using namespace drawing;
    ASSERT_TRUE(assembly::saveAssembly(a, file));
    for (const QString& path : {cardFile, file}) {
        DrawingModel m;
        QString error;
        ASSERT_TRUE(autoDrawing(m, m.sheets.front(), path, cache, {}, &error)) << error.toStdString();
        EXPECT_GE(m.sheets.front().views.size(), 3u);
        EXPECT_TRUE(usesFile(m, cardFile));
    }
}

// The board is made and its parts are bought: a drawing dimensions the outline and the holes, and only shows the parts.
TEST_F(BoardAssembly, ADrawingSaysTheSizesOfTheBoardAlone) {
    using namespace drawing;
    const auto drawn = [&](const QString& path) {
        DrawingModel m;
        QString error;
        EXPECT_TRUE(autoDrawing(m, m.sheets.front(), path, cache, {}, &error)) << error.toStdString();
        return m;
    };
    // 60 x 40 x 1.6, with the hole at (50, 30): 10 from two of the edges. The connector is 4 x 2 x 3, at (5, 5).
    const DrawingModel m = drawn(cardFile);
    const auto valuesOf = [](const DrawingModel& of) {
        std::set<double> values;
        for (const Annotation& n : of.sheets.front().annotations) {
            if (n.type == AnnotationType::Dimension) {
                values.insert(std::round(n.value * 1e4) / 1e4);
            }
        }
        return values;
    };
    const auto values = valuesOf(m);
    for (const double value : {60.0, 40.0, 1.6}) {
        EXPECT_TRUE(values.contains(value)) << value;
    }
    for (const double value : values) {
        EXPECT_EQ(std::ranges::count(std::array{60.0, 40.0, 1.6, 50.0, 30.0, 10.0, 3.2}, value), 1) << value;
    }
    EXPECT_EQ(m.sheets.front().views.front().orientation, Orientation::Front); // the top, as in the layout

    // 42 parts in 7 rows of 6, 12 apart, and the board reaches 10 further: 80 x 92, with corners of 3. The holes for the pins of
    // the headers are where those stand, which a drawing need not say.
    Design many = bench::boardOf(36);
    bench::givePackage(many, QStringLiteral("0603"), QStringLiteral("Header"), bench::header(2));
    bench::givePackage(many, QStringLiteral("SO-16"), QStringLiteral("Driver"), bench::soic16());
    bench::dress(many);
    settle(many);
    ASSERT_EQ(many.circuit.components.size(), 42);
    const QString file = dir.filePath("many.blpcb");
    ASSERT_TRUE(saveDesign(many, file));
    DrawingModel crowd = drawn(file);
    drawing::Sheet& sheet = crowd.sheets.front();
    EXPECT_GE(sheet.scale, 0.5);
    const auto sizes = valuesOf(crowd);
    EXPECT_TRUE(sizes.contains(80.0) && sizes.contains(92.0) && sizes.contains(1.6)) << ::testing::PrintToString(sizes);
    for (const double value : sizes) {
        EXPECT_EQ(std::ranges::count(std::array{80.0, 92.0, 1.6, 3.0}, value), 1) << value;
    }

    // Who asks for a table of the holes gets all of them, also those a header stands on; and a pin in a hole does not close it.
    const QUuid holes = addHoleTable(crowd, sheet, sheet.views.front().id);
    ASSERT_FALSE(holes.isNull());
    const auto rows = tableRows(crowd, sheet, *sheet.annotation(holes));
    std::size_t expected = 1;
    for (const Placement& p : many.layout.placements) {
        if (component(many.circuit, p.component)->footprint != QLatin1String("0603")) {
            continue;
        }
        expected += 2; // each 1.27 from the middle of the header, counted from the corner of the board
        const double x = planar::toMm(p.place.at.x) + 10, y = planar::toMm(p.place.at.y) + 10;
        EXPECT_EQ(std::ranges::count_if(rows, [&](const QStringList& row) { return std::abs(std::hypot(row[1].toDouble() - x, row[2].toDouble() - y) - 1.27) < 0.006; }), 2) << x << ", " << y;
    }
    EXPECT_EQ(rows.size(), expected);
    for (std::size_t i = 1; i < rows.size(); ++i) {
        EXPECT_TRUE(rows[i].back().contains("THRU")) << rows[i].back().toStdString();
    }
}

TEST_F(BoardAssembly, ItGoesAlongWhenTheFilesArePacked) {
    ASSERT_TRUE(assembly::saveAssembly(a, file));
    QString error;
    const auto open = python::documentTypes().forFile(file)->read({file, "box", file}, cache, &error);
    ASSERT_TRUE(open) << error.toStdString();
    const auto used = drawing::usedFiles(*open);
    ASSERT_EQ(used.size(), 3u);
    EXPECT_EQ(QFileInfo(used.front().path), QFileInfo(cardFile));
    const QString copy = drawing::package(*open, dir.filePath("copy"), &error);
    ASSERT_FALSE(copy.isEmpty()) << error.toStdString();
    ASSERT_TRUE(QFile::remove(cardFile));
    a = assembly::loadAssembly(copy).model;
    cache.clear();
    assembly::rebuild(a, cache, QFileInfo(copy).absolutePath());
    EXPECT_TRUE(a.components[0].file.contains("/copy/"));
    expectJoined();
}

// What files without a board look like must not change at all.
TEST(BoardAssemblyFiles, OthersAreWrittenAsBefore) {
    python::documentTypes();
    QTemporaryDir dir;
    const QString part = dir.filePath("block.blpart"), file = dir.filePath("a.blasm");
    ASSERT_TRUE(doc::savePart(*partOf(BRepPrimAPI_MakeBox(1., 1., 1.).Shape(), "block"), part));
    AssemblyModel a;
    assembly::Component c;
    c.id = QUuid("{11111111-2222-3333-4444-555555555555}");
    c.file = part;
    c.name = "block<1>";
    a.components.push_back(c);
    assembly::PartCache cache;
    assembly::rebuild(a, cache, dir.path());
    ASSERT_TRUE(assembly::saveAssembly(a, file));
    const QByteArray first = doc::readArchiveEntry(file, "model.json");
    EXPECT_FALSE(first.contains("\"board")); // no such key; a folder may well be called that
    AssemblyModel again = assembly::loadAssembly(file).model;
    assembly::rebuild(again, cache, dir.path());
    ASSERT_TRUE(assembly::saveAssembly(again, file));
    EXPECT_EQ(doc::readArchiveEntry(file, "model.json"), first);
}

// --- the live document ------------------------------------------------------------------------------------------------

TEST(BoardSolidDocument, FollowsTheBoardWhileSomebodyLooks) {
    Hand hand;
    const Component c = hand.add("U1", bench::soic16(), {at(20, 20), 0});
    settle(hand.d);
    BoardDocument board("Card", hand.d);
    SolidDocument& solid = board.solid();
    const QUuid body = doc::boardPartId(solidFeature(), solidKey({}, c.id));
    const auto left = [&] { return kernel::shapeBounds(solid.model().body(body)->shape)[0]; };
    const double before = left();
    int changes = 0;
    QObject::connect(&solid, &doc::DocumentBase::modelChanged, [&] { ++changes; });
    const auto move = [&](double x) {
        board.transact("Move", [&](Design& d) {
            d.layout.placements.edit(d.layout.placements.sorted().front()->id, [&](Placement& p) { p.place.at.x = planar::fromMm(x); });
            return true;
        });
    };
    move(25);
    EXPECT_EQ(changes, 0); // nobody looks
    EXPECT_NEAR(left(), before, 1e-6);
    solid.setLive(true);
    EXPECT_NEAR(left(), before + 5, 1e-6);
    move(30);
    EXPECT_NEAR(left(), before + 10, 1e-6);
    board.undo();
    EXPECT_NEAR(left(), before + 5, 1e-6);
    board.redo();
    EXPECT_NEAR(left(), before + 10, 1e-6);
    changes = 0;
    board.setTitle("Another");
    EXPECT_EQ(changes, 0);
    EXPECT_EQ(solid.title(), "Another");

    // It is the board's, and cannot be edited for itself.
    QString why;
    try {
        solid.transact("Suppress", [](doc::PartModel& m) {
            m.features.front().suppressed = true;
            return true;
        });
        why = solid.editError();
    } catch (const std::exception& e) {
        why = QString::fromUtf8(e.what());
    }
    EXPECT_FALSE(why.isEmpty());
    EXPECT_FALSE(solid.model().features.front().suppressed);
    EXPECT_FALSE(solid.canUndo());
    EXPECT_EQ(solid.isModified(), board.isModified());
}

} // namespace
} // namespace bl::board
