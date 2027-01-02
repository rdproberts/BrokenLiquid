// The connectors of a board: where their pins are and which way wires leave, what is on them, and the board as a device of a
// wiring project that notices when it is another one.

#include "BoardHand.h"
#include "assembly/AssemblyDocument.h"
#include "bench/BoardReload.h"
#include "bench/ConnectorBoard.h"
#include "board/BoardDocument.h"
#include "board/BoardImport.h"
#include "board/Connectors.h"
#include "board/DesignFile.h"
#include "doc/BoardConnectors.h"
#include "doc/Document.h"
#include "doc/PartFile.h"
#include "electrical/BoardDevice.h"
#include "electrical/ConnectionTable.h"
#include "electrical/Harness.h"
#include "electrical/WiringDocument.h"
#include "python/Host.h"

#include <QDir>

#include <gtest/gtest.h>

#include <numbers>

namespace bl::board {
namespace {

using namespace byhand;
using bench::ConnectorBoard;
using doc::BoardShape;
using doc::BoardWay;
using electrical::BoardChange;

QString sample(QChar version) { return QFileInfo(__FILE__).absoluteDir().filePath(QStringLiteral("data/board-30-%1.board_pcb").arg(version)); }

// A connector with a body of 6 x 10 x 4 mm, 2 mm above the board, whose two pads lie at its left end.
BoardShape::Placement plug(const std::string& kind, Point at = {}, double angle = 0, bool bottom = false) {
    BoardShape::Placement p;
    p.reference = "J1", p.kind = kind, p.at = at, p.angle = angle, p.bottom = bottom;
    p.low = byhand::at(-1, -5), p.high = byhand::at(5, 5);
    p.offset = 2 * mm, p.height = 6 * mm;
    p.pins = {{"1", "VIN", byhand::at(0, -2), "in"}, {"2", "GND", byhand::at(0, 2), "out"}};
    return p;
}
BoardShape plate(BoardShape::Placement part) {
    BoardShape board;
    board.thickness = planar::fromMm(1.6);
    const Point corners[]{{0, 0}, at(60, 0), at(60, 40), at(0, 40)};
    for (int i = 0; i < 4; ++i) {
        board.outline.push_back({.start = corners[i], .end = corners[(i + 1) % 4]});
    }
    board.placements.push_back(std::move(part));
    return board;
}
void expectAt(const gp_Pnt& is, std::array<double, 3> expected) { EXPECT_LT(is.Distance({expected[0], expected[1], expected[2]}), 1e-6) << is.X() << ' ' << is.Y() << ' ' << is.Z(); }
void expectOut(const doc::BuiltConnection& c, std::array<double, 3> expected) {
    EXPECT_GT(c.axes.Direction().XYZ().Dot({expected[0], expected[1], expected[2]}), 1 - 1e-9);
}

const doc::BoardPin* pinOf(const std::vector<doc::BoardPin>& pins, const QString& number) {
    const auto at = std::ranges::find(pins, number, &doc::BoardPin::number);
    return at == pins.end() ? nullptr : &*at;
}

} // namespace

TEST(BoardConnectors, FoundByReferenceAndKind) {
    for (const char* reference : {"J1", "P12", "X3", "CN2", "con7"}) {
        EXPECT_TRUE(doc::isConnector(reference, "")) << reference;
    }
    for (const char* reference : {"JP1", "R1", "U4", "XTAL1", "J", ""}) {
        EXPECT_FALSE(doc::isConnector(reference, "")) << reference;
    }
    EXPECT_TRUE(doc::isConnector("U9", "Connector_Header:1x04"));
    EXPECT_TRUE(doc::isConnector("K1", "TerminalBlock_2"));
    for (std::size_t i = 0; i < doc::boardWayNames.size(); ++i) {
        EXPECT_EQ(doc::boardWay(doc::boardWayNames[i]), static_cast<BoardWay>(i));
    }
    EXPECT_FALSE(doc::boardWay("sideways"));
}

TEST(BoardConnectors, UprightOneHasItsPinsAboveThePads) {
    const BoardShape board = plate(plug("Header_Vertical", at(20, 20)));
    const auto all = doc::boardConnections(board, QUuid::createUuid());
    ASSERT_EQ(all.size(), 1u);
    const auto& c = all.front();
    EXPECT_EQ(c.name, "J1");
    expectOut(c, {0, 0, 1});
    ASSERT_EQ(c.pins.size(), 2u);
    EXPECT_EQ(c.pins[1].number, "2");
    EXPECT_EQ(c.pins[1].name, "out");
    EXPECT_EQ(c.pins[1].signal, "GND");
    expectAt(c.pins[0].at, {20, 18, 9.6}); // on a board of 1.6, a body of 6 that stands 2 above it
    expectAt(c.pins[1].at, {20, 22, 9.6});
}

TEST(BoardConnectors, LyingOneOpensToTheSideItReachesTo) {
    // Without a word in its name: the body reaches 5 mm over the pads on one side and 1 mm on the other.
    const auto all = doc::boardConnections(plate(plug("Socket", at(20, 20))), QUuid::createUuid());
    ASSERT_EQ(all.size(), 1u);
    expectOut(all.front(), {1, 0, 0});
    expectAt(all.front().pins[0].at, {25, 18, 6.6}); // on that face, half way up the body
    // Turned a quarter, and then below the board, which turns it over about its X axis.
    const auto turned = doc::boardConnections(plate(plug("Socket", at(20, 20), 90)), QUuid::createUuid());
    expectOut(turned.front(), {0, 1, 0});
    expectAt(turned.front().pins[0].at, {22, 25, 6.6});
    const auto below = doc::boardConnections(plate(plug("Socket", at(20, 20), 90, true)), QUuid::createUuid());
    expectOut(below.front(), {0, 1, 0});
    EXPECT_LT(below.front().pins[0].at.Z(), 0);
    EXPECT_NEAR(below.front().pins[0].at.Y(), 25, 1e-6);
    const auto under = doc::boardConnections(plate(plug("Header_Vertical", at(20, 20), 0, true)), QUuid::createUuid());
    expectOut(under.front(), {0, 0, -1});
    expectAt(under.front().pins[0].at, {20, 22, -8});
}

TEST(BoardConnectors, RowsBehindEachOtherLieAboveEachOther) {
    auto part = plug("Socket_Horizontal", at(20, 20));
    part.pins = {{"1", "", at(0, -2)}, {"2", "", at(0, 2)}, {"3", "", at(-2, -2)}, {"4", "", at(-2, 2)}};
    const auto all = doc::boardConnections(plate(part), QUuid::createUuid());
    const auto& pins = all.front().pins;
    ASSERT_EQ(pins.size(), 4u);
    EXPECT_LT(pins[0].at.Z(), pins[2].at.Z()); // the front row goes to the lowest
    EXPECT_NEAR(pins[0].at.X(), pins[2].at.X(), 1e-9);
    EXPECT_EQ(pins[0].row, pins[1].row);
    EXPECT_NE(pins[0].row, pins[2].row);
    EXPECT_EQ(pins[0].column, pins[2].column);
}

TEST(BoardConnectors, WhatSomebodySaidCounts) {
    BoardShape board = plate(plug("Socket", at(20, 20), 90));
    const auto& part = board.placements.front();
    for (int side = 0; side < 4; ++side) {
        const BoardWay way = doc::wayTo(part, side);
        EXPECT_EQ(doc::sideOf(part, way), side);
        board.connectors[part.identity()] = way;
        const double angle = side * std::numbers::pi / 2;
        expectOut(doc::boardConnections(board, QUuid::createUuid()).front(), {std::cos(angle), std::sin(angle), 0});
    }
    board.connectors[part.identity()] = BoardWay::Up;
    expectOut(doc::boardConnections(board, QUuid::createUuid()).front(), {0, 0, 1});
    board.connectors[part.identity()] = BoardWay::No;
    EXPECT_TRUE(doc::boardConnections(board, QUuid::createUuid()).empty());
    EXPECT_TRUE(doc::boardPins(board).empty());
    board.placements.front().reference = "R1";
    EXPECT_FALSE(doc::isConnector("R1", "Socket"));
    board.connectors = {{board.placements.front().identity(), BoardWay::Yes}};
    EXPECT_EQ(doc::boardConnections(board, QUuid::createUuid()).size(), 1u);
}

TEST(BoardConnectors, NamesThatSayNothingAreLeftOut) {
    auto part = plug("Header_Vertical");
    part.pins = {{"1", "Net-(J1-Pad1)", {}}, {"2", "unconnected-(J1-Pad2)", {}}, {"3", "/SDA", {}}, {"4", "/Power/EN", {}}, {"4", "other", {}}, {"5", "+5V", {}}};
    const auto pins = doc::boardPins(plate(part));
    ASSERT_EQ(pins.size(), 5u); // a pad that is there twice is one pin
    const QStringList expected{"", "", "SDA", "/Power/EN", "+5V"};
    for (std::size_t i = 0; i < pins.size(); ++i) {
        EXPECT_EQ(pins[i].signal, expected[static_cast<qsizetype>(i)]);
        EXPECT_EQ(pins[i].number, QStringLiteral("J1.%1").arg(i + 1));
    }
}

TEST(BoardConnectors, BothRevisionsOfABoardFromAFile) {
    doc::Document part(doc::DocumentType::Part, "Board");
    const auto id = applyBoard(part, fromFile(sample('a')));
    const auto check = [&](double x) {
        const auto& all = part.model().connections;
        const auto j1 = std::ranges::find(all, QStringLiteral("J1"), &doc::BuiltConnection::name);
        ASSERT_NE(j1, all.end());
        ASSERT_EQ(j1->pins.size(), 2u);
        EXPECT_EQ(j1->owner, id);
        EXPECT_EQ(j1->pins[0].number, "1");
        EXPECT_EQ(j1->pins[0].signal, "0V");
        EXPECT_EQ(j1->pins[1].signal, "Sense");
        EXPECT_NEAR(j1->pins[0].at.X(), x, 1e-6);
        EXPECT_NEAR(j1->pins[0].at.Distance(j1->pins[1].at), 2.54, 1e-6);
        EXPECT_NEAR(std::abs(j1->axes.Direction().XYZ().Dot(gp_XYZ(j1->pins[1].at.XYZ() - j1->pins[0].at.XYZ()))), 0, 1e-9);
    };
    check(6);
    const QUuid first = part.model().connections.front().id;
    // What is said about it is kept when the file is read again.
    part.transact("Connector", [&](doc::PartModel& m) {
        auto next = std::make_shared<BoardShape>(*m.feature(id)->board);
        next->connectors[next->placements.front().identity()] = BoardWay::No;
        m.feature(id)->board = next;
        return true;
    });
    QTemporaryDir dir;
    const QString path = dir.filePath("card.blpart");
    ASSERT_TRUE(doc::savePart(part.model(), path));
    auto back = doc::loadPart(path);
    ASSERT_TRUE(back.ok) << back.error.toStdString();
    EXPECT_EQ(back.model.feature(id)->board->connectors, part.model().feature(id)->board->connectors);
    part.undo();
    doc::Document second(doc::DocumentType::Part, "Board");
    applyBoard(second, fromFile(sample('b')));
    const auto& moved = second.model().connections;
    const auto j1 = std::ranges::find(moved, QStringLiteral("J1"), &doc::BuiltConnection::name);
    ASSERT_NE(j1, moved.end());
    EXPECT_NEAR(j1->pins[0].at.X(), 9, 1e-6);
    EXPECT_FALSE(first.isNull());
}

TEST(BoardConnectors, EveryPinOfAnOwnBoard) {
    ConnectorBoard made(3);
    made.design.layout.placements.edit(made.design.layout.placements.sorted()[0]->id, [](Placement& p) { p.place.bottom = true; });
    SolidBoard solid;
    solid.follow(made.design);
    const auto& part = *solid.part();
    ASSERT_EQ(part.connections.size(), 3u);
    const auto pins = connectorPins(made.design);
    ASSERT_EQ(pins.size(), 12u);
    EXPECT_EQ(pins.front().number, "J1.1");
    EXPECT_EQ(pins.back().number, "J3.4");
    for (const auto& c : part.connections) {
        ASSERT_EQ(c.pins.size(), 4u) << c.name.toStdString();
        EXPECT_NEAR(std::abs(c.axes.Direction().Z()), 1, 1e-9);
        for (const auto& pin : c.pins) {
            // The picture and the circuit say the same.
            const auto* known = pinOf(pins, c.name + "." + pin.number);
            ASSERT_TRUE(known) << pin.number.toStdString();
            EXPECT_EQ(pin.signal, c.name + "_S" + pin.number);
            EXPECT_EQ(known->signal, pin.signal);
            EXPECT_EQ(known->name, "P" + pin.number);
            EXPECT_EQ(pin.name, known->name);
            EXPECT_EQ(c.axes.Direction().Z() > 0, pin.at.Z() > 0);
        }
    }
    const int below = static_cast<int>(std::ranges::count_if(part.connections, [](const auto& c) { return c.axes.Direction().Z() < 0; }));
    EXPECT_EQ(below, 1);
    // And a net without a name has no signal.
    for (Page& page : made.design.circuit.pages) {
        page.labels.removeIf([](const auto& label) { return label.text == "J2_S2"; });
    }
    settle(made.design);
    EXPECT_EQ(pinOf(connectorPins(made.design), "J2.2")->signal, "");
}

TEST(BoardConnectors, TheChoiceIsSavedWithTheDesign) {
    ConnectorBoard made(2);
    const QString key = QString::fromStdString(solidKey({}, made.connectors[1]));
    made.design.connectors.insert(key, BoardWay::Left);
    QTemporaryDir dir;
    const QString path = dir.filePath("plugs.blpcb");
    QString error;
    ASSERT_TRUE(saveDesign(made.design, path, &error)) << error.toStdString();
    const auto back = loadDesign(path);
    ASSERT_TRUE(back.ok) << back.error.toStdString();
    EXPECT_EQ(back.design.connectors, made.design.connectors);
    SolidBoard solid;
    solid.follow(back.design);
    const auto j2 = std::ranges::find(solid.part()->connections, QStringLiteral("J2"), &doc::BuiltConnection::name);
    ASSERT_NE(j2, solid.part()->connections.end());
    expectOut(*j2, {-1, 0, 0});
    made.design.connectors[key] = BoardWay::No;
    solid.follow(made.design);
    EXPECT_EQ(solid.part()->connections.size(), 1u);
    EXPECT_EQ(connectorPins(made.design).size(), 4u);
}

// --- in a wiring project ---------------------------------------------------------------------------------

class BoardDeviceTest : public ::testing::Test {
protected:
    QTemporaryDir dir;
    ConnectorBoard made{2};
    QString file = dir.filePath("control.blpcb");
    electrical::Project project;

    void save() {
        QString error;
        ASSERT_TRUE(saveDesign(made.design, file, &error)) << error.toStdString();
    }
    void SetUp() override {
        python::documentTypes(); // readers of board files are known from here on
        save();
        project = electrical::addBoard({}, file);
    }
    const electrical::DevicePin& pin(const QString& number, int device = 0) const {
        const auto& pins = project.devices[device].pins;
        const auto at = std::ranges::find(pins, number, &electrical::DevicePin::number);
        EXPECT_NE(at, pins.end()) << number.toStdString();
        return at == pins.end() ? pins.front() : *at;
    }
    void wire(const QString& number, const QString& from, const QString& to) {
        project.wires.append({.number = number, .from = pin(from).id, .to = pin(to).id});
    }
    QList<BoardChange> changes() const { return electrical::boardChanges(project, project.devices.front().id, electrical::readBoardPins(file)); }
};

TEST_F(BoardDeviceTest, OneDeviceWithThePinsOfItsConnectors) {
    ASSERT_EQ(project.devices.size(), 1);
    EXPECT_EQ(project.devices.front().tag, "A1");
    EXPECT_EQ(project.devices.front().partNumber, "control");
    EXPECT_EQ(project.devices.front().pins.size(), 8);
    EXPECT_EQ(pin("J1.3").signal, "J1_S3");
    EXPECT_EQ(pin("J1.3").name, "P3");
    EXPECT_TRUE(changes().isEmpty());
    project = electrical::addBoard(project, file); // the same one twice
    EXPECT_EQ(project.devices.back().tag, "A2");
    EXPECT_NE(pin("J1.3", 0).id, pin("J1.3", 1).id);
}

TEST_F(BoardDeviceTest, TwoSignalsSwappedAreToldOnTheirWires) {
    wire("W1", "J1.1", "J2.1");
    wire("W2", "J1.2", "J2.2");
    wire("W3", "J1.3", "J2.3");
    made.swap(1, 1, 2);
    save();
    const auto found = changes();
    ASSERT_EQ(found.size(), 2);
    EXPECT_EQ(found[0].kind, BoardChange::Kind::Signal);
    EXPECT_EQ(found[0].number, "J1.1");
    EXPECT_EQ(found[0].before, "J1_S1");
    EXPECT_EQ(found[0].now, "J1_S2");
    EXPECT_EQ(found[0].wires, QStringList{"W1"});
    EXPECT_EQ(found[1].wires, QStringList{"W2"});
    const QString text = electrical::textOf(project, found[0]);
    EXPECT_TRUE(text.contains("A1.J1.1 was J1_S1 and is J1_S2 now") && text.contains("W1")) << text.toStdString();
    const QUuid one = pin("J1.1").id;
    project = electrical::updateBoard(project, project.devices.front().id, electrical::readBoardPins(file));
    EXPECT_EQ(pin("J1.1").id, one); // the wire stays where it is
    EXPECT_EQ(pin("J1.1").signal, "J1_S2");
    EXPECT_TRUE(changes().isEmpty());
}

TEST_F(BoardDeviceTest, AConnectorThatIsGoneStaysAsLongAsItHasWires) {
    wire("W1", "J1.1", "J2.1");
    made.design.connectors.insert(QString::fromStdString(solidKey({}, made.connectors[1])), BoardWay::No);
    save();
    auto found = changes();
    ASSERT_EQ(found.size(), 4);
    EXPECT_EQ(found[0].kind, BoardChange::Kind::Gone);
    EXPECT_EQ(found[0].wires, QStringList{"W1"}); // what has wires comes first
    const QUuid device = project.devices.front().id;
    project = electrical::updateBoard(project, device, electrical::readBoardPins(file));
    EXPECT_EQ(project.devices.front().pins.size(), 5);
    found = changes();
    ASSERT_EQ(found.size(), 1); // and is told of until the wire is moved
    project.wires.clear();
    project = electrical::updateBoard(project, device, electrical::readBoardPins(file));
    EXPECT_EQ(project.devices.front().pins.size(), 4);
}

TEST_F(BoardDeviceTest, ARenamedConnectorKeepsItsWires) {
    wire("W1", "J1.1", "J2.1");
    const QUuid end = pin("J1.1").id;
    std::ranges::find(made.design.circuit.components, made.connectors[0], &Component::id)->reference = "J7";
    settle(made.design);
    save();
    const auto found = changes();
    ASSERT_EQ(found.size(), 4);
    EXPECT_EQ(found[0].kind, BoardChange::Kind::Number);
    EXPECT_EQ(found[0].now, "J7.1");
    project = electrical::updateBoard(project, project.devices.front().id, electrical::readBoardPins(file));
    EXPECT_EQ(pin("J7.1").id, end);
}

TEST_F(BoardDeviceTest, TheProjectOpensAloneAndFindsAMovedBoard) {
    const QString path = dir.filePath("wiring.blelec");
    python::HeadlessHost host;
    QString error;
    electrical::WiringDocument first("Wiring", project);
    ASSERT_TRUE(host.save(first, path, &error)) << error.toStdString();
    auto* d = qobject_cast<electrical::WiringDocument*>(host.open(path, &error));
    ASSERT_TRUE(d) << error.toStdString();
    EXPECT_TRUE(d->boardProblems().isEmpty());
    EXPECT_TRUE(d->boardChanges().isEmpty());
    int told = 0;
    QObject::connect(d, &electrical::WiringDocument::boardsChanged, d, [&] { ++told; });
    made.swap(2, 3, 4);
    save();
    d->lookAtBoards();
    EXPECT_EQ(told, 1);
    EXPECT_EQ(d->boardChanges().size(), 2);
    EXPECT_TRUE(d->updateBoards());
    EXPECT_TRUE(d->boardChanges().isEmpty());
    d->undo();
    EXPECT_EQ(d->boardChanges().size(), 2);
    host.close(*d);

    // The board went into another folder beside it.
    ASSERT_TRUE(QDir(dir.path()).mkdir("boards"));
    const QString moved = dir.filePath("boards/control.blpcb");
    ASSERT_TRUE(QFile::rename(file, moved));
    d = qobject_cast<electrical::WiringDocument*>(host.open(path, &error));
    ASSERT_TRUE(d) << error.toStdString();
    EXPECT_EQ(d->project().devices.front().board.path, moved);
    EXPECT_TRUE(d->boardProblems().isEmpty());
    host.close(*d);

    ASSERT_TRUE(QFile::remove(moved));
    d = qobject_cast<electrical::WiringDocument*>(host.open(path, &error));
    ASSERT_TRUE(d) << error.toStdString();
    EXPECT_EQ(d->project().devices.front().pins.size(), 8); // the last known ones
    EXPECT_EQ(d->boardProblems().size(), 1);
    EXPECT_TRUE(d->boardChanges().isEmpty());
}

TEST_F(BoardDeviceTest, ATableNamesPinsOfItsConnectors) {
    const QByteArray csv = "Number,From,To\nW1,A1.J1.3,A1.J2.1\n";
    auto change = electrical::table::preview(project, electrical::table::read(csv).mapped());
    change.requireValid();
    EXPECT_EQ(change.project.wires.front().from, pin("J1.3").id);
    EXPECT_EQ(change.project.devices.size(), 1);
    EXPECT_TRUE(electrical::table::csvOf(change.project).contains("W1,A1,J1.3,A1,J2.1"));
    const auto wrong = electrical::table::preview(project, electrical::table::read("Number,From,To\nW1,A1.J1.9,A1.J2.1\n").mapped());
    EXPECT_THROW(wrong.requireValid(), std::runtime_error);
}

TEST_F(BoardDeviceTest, IsMatchedToItsComponentInTheAssembly) {
    assembly::PartCache cache;
    assembly::AssemblyModel model;
    for (const char* name : {"Left", "Right"}) {
        auto& c = model.components.emplace_back();
        c.name = name;
        c.fixed = true;
        c.file = file;
        c.fileId = made.design.fileId;
    }
    model.components.back().placement.position.SetX(100);
    assembly::AssemblyDocument assembly("Box", model, cache);
    const auto choices = electrical::connectors(assembly.model());
    ASSERT_EQ(choices.size(), 2);
    auto device = project.devices.front();
    EXPECT_TRUE(electrical::suggestion(device, choices).isEmpty()); // which of the two?
    device.tag = "Right";
    EXPECT_EQ(electrical::suggestion(device, choices), QList<QUuid>{assembly.model().components.back().id});
    EXPECT_EQ(electrical::suggestion(project.devices.front(), {choices.front()}), QList<QUuid>{assembly.model().components.front().id});
}

} // namespace bl::board
