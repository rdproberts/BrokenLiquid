// The board of a design in three dimensions: which way its parts are turned, which holes it has, that only what changed is made
// again, and that this gives the same as making all of it.

#include "BoardHand.h"
#include "bench/SolidFixture.h"
#include "board/BoardDocument.h"
#include "board/LayoutUpdate.h"
#include "board/SolidBoard.h"
#include "board/Taken.h"
#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/PartModel.h"
#include "doc/Rebuild.h"
#include "kernel/Import.h"
#include "kernel/ShapeInfo.h"

#include <BRepAlgoAPI_Fuse.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <TopoDS.hxx>

#include <QTemporaryDir>

#include <gtest/gtest.h>

#include <map>
#include <numbers>
#include <set>

namespace bl::board {
namespace {

using namespace byhand;
using bench::idOf;
using doc::PartModel;

std::string keyOf(const Component& c) { return solidKey({}, c.id); }
QUuid bodyId(const QUuid& component) { return doc::boardPartId(solidFeature(), solidKey({}, component)); }
const doc::Body* bodyOf(const PartModel& part, const Component& c) { return part.body(bodyId(c.id)); }
std::string nameOf(const std::string& role) { return doc::namingKey(solidFeature()) + "/Board/" + role; }

void expectBox(const TopoDS_Shape& shape, std::array<double, 6> expected, double tolerance = 1e-4) {
    const auto box = kernel::shapeBounds(shape);
    for (std::size_t i = 0; i < 6; ++i) {
        EXPECT_NEAR(box[i], expected[i], tolerance) << "side " << i;
    }
}
gp_Pnt middleOf(const TopoDS_Face& face) {
    GProp_GProps props;
    BRepGProp::SurfaceProperties(face, props);
    return props.CentreOfMass();
}
double volumeOf(const TopoDS_Shape& shape) { return kernel::shapeVolume(shape); }

} // namespace

// --- which way -----------------------------------------------------------------------------------------

// A plate of 4 x 2 x 1 with a tower of 1 x 1 on its corner at the origin, 3 high. All figures below are worked out by hand.
class BoardSolidWay : public ::testing::Test {
protected:
    Hand hand;
    Footprint footprint = drilled("L", {{.at = at(1, 1), .size = at(1, 1)}, {.at = at(3, 1), .size = at(1, 1)}});
    void SetUp() override {
        const TopoDS_Shape plate = BRepPrimAPI_MakeBox(4., 2., 1.).Shape(), tower = BRepPrimAPI_MakeBox(gp_Pnt(0, 0, 1), gp_Pnt(1, 1, 3)).Shape();
        hand.d.models.insert("tower.step", stepOf(BRepAlgoAPI_Fuse(plate, tower).Shape()));
    }
    // The upper end of the tower tells the corners apart.
    static void expectTower(const doc::Body& body, std::array<double, 2> x, std::array<double, 2> y, double z) {
        for (const auto& [face, name] : body.named.faces) {
            const auto box = kernel::shapeBounds(face);
            if (std::abs(box[2] - z) < 1e-4 && std::abs(box[5] - z) < 1e-4) {
                expectBox(face, {x[0], y[0], z, x[1], y[1], z});
                return;
            }
        }
        ADD_FAILURE() << "nothing at height " << z;
    }
};

TEST_F(BoardSolidWay, PartsAreTurnedAsTheLayoutTurnsThem) {
    const FootprintChoice choice{.model = "tower.step"};
    ASSERT_EQ(hand.d.layout.stack.thickness(), 1'600'000);
    const Component flat = hand.add("U1", footprint, {at(5, 5), 0}, choice);
    const Component turned = hand.add("U2", footprint, {at(10, 20), 90}, choice);
    const Component below = hand.add("U3", footprint, {at(30, 5), 0, true}, choice);
    const Component belowTurned = hand.add("U4", footprint, {at(30, 20), 90, true}, choice);
    settle(hand.d);
    const auto part = solidOf(hand.d);
    ASSERT_EQ(part->features.front().state, doc::FeatureState::Ok) << part->features.front().message.toStdString();
    ASSERT_EQ(part->bodies.size(), 5u);

    expectBox(bodyOf(*part, flat)->shape, {5, 5, 1.6, 9, 7, 4.6});
    expectTower(*bodyOf(*part, flat), {5, 6}, {5, 6}, 4.6);
    // A quarter turn counter-clockwise takes (x, y) to (-y, x).
    expectBox(bodyOf(*part, turned)->shape, {8, 20, 1.6, 10, 24, 4.6});
    expectTower(*bodyOf(*part, turned), {9, 10}, {20, 21}, 4.6);
    // On the bottom it is mirrored left to right first, and hangs down.
    expectBox(bodyOf(*part, below)->shape, {26, 5, -3, 30, 7, 0});
    expectTower(*bodyOf(*part, below), {29, 30}, {5, 6}, -3);
    // Then turned, counter-clockwise as seen from above: (x, y) -> (-x, y) -> (-y, -x).
    expectBox(bodyOf(*part, belowTurned)->shape, {28, 16, -3, 30, 20, 0});
    expectTower(*bodyOf(*part, belowTurned), {29, 30}, {19, 20}, -3);
}

TEST_F(BoardSolidWay, TheFootprintSaysHowItsModelStands) {
    // Raised by 0.5, moved by 2 to the right, and turned a quarter about x: what was up points to -y, what was +y up.
    footprint.body = {.name = "tower.step", .offset = {2, 0, 0.5}, .turn = {90, 0, 0}, .height = 3};
    const Component c = hand.add("U1", footprint, {at(10, 10), 0}, {.model = "tower.step"});
    settle(hand.d);
    expectBox(bodyOf(*solidOf(hand.d), c)->shape, {12, 7, 2.1, 16, 10, 4.1});
}

TEST(BoardSolid, LeadsStandOnTheirPads) {
    QRandomGenerator random(5);
    Hand hand(200, 200);
    std::vector<Component> parts;
    for (const Package& package : {bench::soic16(), bench::sot23(), bench::sma(), bench::lqfp48(), bench::dip8()}) {
        for (int i = 0; i < 6; ++i) {
            const Place place{at(random.bounded(200), random.bounded(200)), double(random.bounded(720)) / 2, i % 2 == 1};
            parts.push_back(hand.add(QStringLiteral("U%1").arg(parts.size() + 1), package, place));
        }
    }
    settle(hand.d);
    const auto part = solidOf(hand.d);
    const Parts pads(hand.d);
    int checked = 0;
    for (const Placement& p : hand.d.layout.placements) {
        const doc::Body* body = part->body(bodyId(p.component));
        ASSERT_TRUE(body);
        for (const PlacedPad& pad : pads.pads(p)) {
            const std::string name = nameOf(solidKey({}, p.component) + "/Pin(" + pad.pad.number.toStdString() + ")/Bottom");
            for (const TopoDS_Face& face : body->named.find(name)) {
                const gp_Pnt foot = middleOf(face);
                const Point under{planar::fromMm(foot.X()), planar::fromMm(foot.Y())};
                EXPECT_TRUE(copperOf(Pad{.shape = pad.pad.shape, .at = pad.pad.at, .size = pad.pad.size, .angle = pad.pad.angle, .corner = pad.pad.corner}).contains(under))
                    << name << (p.place.bottom ? " below, " : " above, ") << p.place.angle;
                if (!pad.pad.hole) {
                    EXPECT_NEAR(foot.Z(), p.place.bottom ? 0.0 : 1.6, 0.05);
                }
                ++checked;
            }
        }
    }
    EXPECT_GT(checked, 400);
}

// --- the plate ----------------------------------------------------------------------------------------

TEST(BoardSolid, PlateHasTheOpeningsOfItsParts) {
    Hand hand;
    const Component header = hand.add("J1", drilled("Header", {hole(0, 0, 1), hole(2, 0, 1.5), hole(4, 0, 2, false)}), {at(10, 10), 90});
    const Component slotted = hand.add("J2", drilled("Jack", {{.shape = PadShape::Obround, .at = at(1, 0), .size = at(4, 2), .hole = Hole{3 * mm, 1 * mm}}, {.at = at(6, 0), .size = at(2, 2)}}), {at(30, 10), 90});
    const Component screw = hand.add("H1", drilled("Screw", {hole(0, 0, 3.2)}), {at(50, 30), 0});
    hand.add("J3", drilled("Aside", {hole(0, 0, 1), hole(2, 0, 1)}), {at(100, 10), 0}); // not on the board yet
    hand.add("J4", drilled("Inside", {hole(0, 0, 1), hole(9, 0, 1)}), {at(50, 30), 0});    // its first hole is in that for the screw
    settle(hand.d);
    const auto part = solidOf(hand.d);
    const doc::Feature& f = part->features.front();
    ASSERT_EQ(f.state, doc::FeatureState::Ok) << f.message.toStdString();
    const doc::Body& plate = *part->body(solidPlate());
    // 60 x 40 x 1.6 less the openings.
    const double pi = std::numbers::pi;
    const double open = pi / 4 * (1 + 2.25 + 4) + (2 * 1 + pi / 4) + pi / 4 * 3.2 * 3.2 + pi / 4;
    EXPECT_NEAR(volumeOf(plate.shape), (60 * 40 - open) * 1.6, 1e-3);

    // At (10, 10), turned a quarter: the second pin is above the first.
    const auto wall = [&](const std::string& role) {
        const auto faces = plate.named.find(nameOf(role));
        std::string all;
        for (const auto& [face, name] : plate.named.faces) {
            all += name + "\n";
        }
        EXPECT_EQ(faces.size(), 1u) << role << " is none of\n" << all;
        return faces.empty() ? std::array<double, 6>{} : kernel::shapeBounds(faces.front());
    };
    const auto second = wall(keyOf(header) + ".2");
    EXPECT_NEAR(0.5 * (second[0] + second[3]), 10, 1e-4);
    EXPECT_NEAR(0.5 * (second[1] + second[4]), 12, 1e-4);
    const auto side = wall("outline.slot." + keyOf(slotted) + ".1.2"); // the round end, turned from the right to the top
    EXPECT_NEAR(side[4], 11 + 1.5, 1e-4);
    const auto fixing = std::ranges::find_if(f.board->holes, [](const auto& h) { return h.reference == "H1"; });
    ASSERT_NE(fixing, f.board->holes.end());
    EXPECT_TRUE(fixing->owner.empty()) << "a hole for a screw belongs to no part";
    EXPECT_EQ(fixing->name, keyOf(screw));
    EXPECT_EQ(part->body(bodyId(screw.id)), nullptr) << "and nothing stands on it";
    // Plated walls have the colour of the finish, the others that of the board.
    std::set<std::string> plated;
    for (const auto& [ref, color] : plate.faceColors) {
        plated.insert(ref.name);
    }
    EXPECT_TRUE(plated.contains(nameOf(keyOf(header) + ".1")));
    EXPECT_FALSE(plated.contains(nameOf(keyOf(header) + ".3")));
}

TEST(BoardSolid, OddOpeningsDoNotTakeTheBoardAway) {
    Hand hand;
    hand.add("J1", drilled("Edge", {hole(0, 0, 2), hole(1, 5, 2), hole(1.5, 6, 2)}), {at(0, 10), 0}); // halves of holes, and two in each other
    hand.add("J2", drilled("Slot over the edge", {{.shape = PadShape::Obround, .at = at(0, 0), .size = at(5, 2), .hole = Hole{4 * mm, 1 * mm}}, hole(9, 0, 1)}), {at(60, 20), 0});
    settle(hand.d);
    const auto part = solidOf(hand.d);
    const doc::Feature& f = part->features.front();
    EXPECT_EQ(f.state, doc::FeatureState::Ok) << f.message.toStdString();
    ASSERT_TRUE(part->body(solidPlate()));
    EXPECT_LT(volumeOf(part->body(solidPlate())->shape), 60 * 40 * 1.6 - 1.6 * std::numbers::pi / 2);
    ASSERT_FALSE(f.board->notes.empty());
    EXPECT_NE(f.board->notes.front().find("J2"), std::string::npos) << f.board->notes.front();
}

TEST(BoardSolid, WithoutAnOutlineItsPartsAreShown) {
    Design d;
    followForm(d);
    SolidBoard empty;
    EXPECT_TRUE(empty.follow(d));
    EXPECT_TRUE(empty.part()->bodies.empty());
    EXPECT_EQ(empty.part()->features.front().state, doc::FeatureState::Warning);
    EXPECT_TRUE(empty.part()->features.front().message.contains("outline"));

    Hand hand;
    hand.d.layout.drawings = {};
    hand.d.form = {};
    const Component c = hand.add("R1", bench::resistor0603(), {at(5, 5), 0});
    settle(hand.d);
    const auto part = solidOf(hand.d);
    EXPECT_EQ(part->bodies.size(), 1u);
    EXPECT_TRUE(bodyOf(*part, c));
    EXPECT_EQ(part->features.front().state, doc::FeatureState::Warning);
}

// --- parts --------------------------------------------------------------------------------------------

TEST(BoardSolid, BlocksStandForWhatHasNoBody) {
    Hand hand;
    Footprint tall = drilled("Tall", {{.at = at(-2, 0), .size = at(1, 1)}, {.at = at(2, 0), .size = at(1, 1)}});
    tall.courtyard = {at(-3, -2), at(3, -2), at(3, 2), at(-3, 2)};
    tall.body.height = 5;
    const Component known = hand.add("C1", tall, {at(10, 10), 0});
    const Component unknown = hand.add("C2", drilled("Unknown", {{.at = at(-2, 0), .size = at(1, 1)}, {.at = at(2, 0), .size = at(1, 1)}}), {at(30, 10), 0});
    const Component point = hand.add("TP1", drilled("Test point", {{.at = at(0, 0), .size = at(1, 1)}}), {at(40, 10), 0});
    hand.add("R1", bench::resistor0603(), {at(20, 10), 0}).doNotFit = true;
    const Component broken = hand.add("U1", drilled("Broken", {{.at = at(-2, 0), .size = at(1, 1)}, {.at = at(2, 0), .size = at(1, 1)}}), {at(50, 10), 0}, {.model = "gone.step"});
    settle(hand.d);
    const auto part = solidOf(hand.d);
    const auto& board = *part->features.front().board;
    expectBox(bodyOf(*part, known)->shape, {7.25, 8.25, 1.6, 12.75, 11.75, 6.6});
    expectBox(bodyOf(*part, unknown)->shape, {27.5, 9.5, 1.6, 32.5, 10.5, 3.6});
    EXPECT_FALSE(bodyOf(*part, point));
    EXPECT_TRUE(bodyOf(*part, broken));
    EXPECT_EQ(part->bodies.size(), 4u) << "what is not fitted is not there";
    ASSERT_EQ(board.notes.size(), 2u);
    EXPECT_NE(board.notes[0].find("C1, C2"), std::string::npos) << board.notes[0];
    EXPECT_NE(board.notes[1].find("gone.step"), std::string::npos) << board.notes[1];
    EXPECT_TRUE(std::ranges::all_of(board.placements, &doc::BoardShape::Placement::guessed));
}

TEST(BoardSolid, AlikePartsShareOneBody) {
    const Design d = bench::solidBoard(60);
    SolidBoard board;
    board.follow(d);
    EXPECT_EQ(board.kinds(), 2u);
    std::map<const void*, int> shared;
    for (const doc::Body& body : board.part()->bodies) {
        ++shared[body.shape.TShape().get()];
        for (const auto& [face, name] : body.named.faces) { // so that the triangles are there once, too
            EXPECT_TRUE(face.IsEqual(body.named.find(name).front()));
        }
    }
    EXPECT_EQ(shared.size(), 3u); // and the plate
}

TEST(BoardSolid, FacesHaveNamesOfTheirOwnAndColours) {
    const Design d = bench::solidBoard(20);
    const auto part = solidOf(d);
    std::set<std::string> names;
    std::size_t faces = 0;
    for (const doc::Body& body : part->bodies) {
        faces += body.named.faces.size();
        for (const auto& [face, name] : body.named.faces) {
            names.insert(name);
        }
        EXPECT_EQ(doc::coloredFaces(body).size(), body.faceColors.size());
        EXPECT_FALSE(body.faceColors.empty());
    }
    EXPECT_EQ(names.size(), faces);
    EXPECT_EQ(part->body(solidPlate())->name, "Board");
    EXPECT_EQ(bodyOf(*part, d.circuit.components.front())->name, d.circuit.components.front().reference);
}

TEST(BoardSolid, ModelsKeepTheirColours) {
    // A part of ours with one body red and the other blue.
    doc::PartModel model;
    for (const auto& [x, color] : {std::pair(0.0, QColor(Qt::red)), {5.0, QColor(Qt::blue)}}) {
        kernel::ImportResult result;
        kernel::ImportedRoot root;
        root.shape = BRepPrimAPI_MakeBox(gp_Pnt(x, 0, 0), gp_Pnt(x + 3, 3, 3)).Shape();
        root.colors.all = kernel::Rgb{color.redF(), color.greenF(), color.blueF()};
        result.ok = true;
        result.roots.push_back(root);
        doc::addImported(model, result, "x.step");
    }
    doc::rebuild(model);
    QTemporaryDir folder;
    QString error;
    ASSERT_TRUE(doc::savePart(model, folder.filePath("two.blpart"), &error)) << error.toStdString();
    QFile file(folder.filePath("two.blpart"));
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    Hand hand;
    hand.d.models.insert("two.blpart", file.readAll());
    const Component c = hand.add("U1", drilled("Two", {{.at = at(0, 0), .size = at(1, 1)}, {.at = at(5, 0), .size = at(1, 1)}}), {at(10, 10), 0}, {.model = "two.blpart"});
    settle(hand.d);
    const auto part = solidOf(hand.d);
    const doc::Body& body = *bodyOf(*part, c);
    expectBox(body.shape, {10, 10, 1.6, 18, 13, 4.6});
    std::map<QRgb, int> faces{{body.color->rgb(), int(body.named.faces.size() - body.faceColors.size())}};
    for (const auto& [ref, color] : body.faceColors) {
        ++faces[color.rgb()];
    }
    EXPECT_EQ(faces, (std::map<QRgb, int>{{QColor(Qt::red).rgb(), 6}, {QColor(Qt::blue).rgb(), 6}}));
}

// --- following ----------------------------------------------------------------------------------------

TEST(BoardSolid, AMovedPartIsAllThatIsMadeAgain) {
    Design d = bench::solidBoard(60);
    SolidBoard board;
    EXPECT_TRUE(board.follow(d));
    EXPECT_FALSE(board.follow(d)) << "nothing is different";
    const auto before = board.part();
    const Placement* moved = d.layout.placements.sorted().front();
    const QUuid component = moved->component;
    d.layout.placements.edit(moved->id, [](Placement& p) { p.place.at = p.place.at + at(1, 2); });
    EXPECT_TRUE(board.follow(d));
    ASSERT_EQ(before->bodies.size(), board.part()->bodies.size());
    for (const doc::Body& body : before->bodies) {
        const doc::Body* now = board.part()->body(body.id);
        ASSERT_TRUE(now);
        EXPECT_EQ(now->shape.IsEqual(body.shape), body.id != bodyId(component));
        EXPECT_TRUE(now->shape.IsPartner(body.shape)) << "the solid is the same one in any case";
    }
    // Copper touches no body.
    const auto solid = board.part();
    d.layout.tracks.put({.id = QUuid::createUuid(), .from = at(0, 0), .to = at(5, 5)});
    EXPECT_TRUE(board.follow(d));
    for (std::size_t i = 0; i < solid->bodies.size(); ++i) {
        EXPECT_TRUE(board.part()->bodies[i].shape.IsEqual(solid->bodies[i].shape));
    }
}

TEST(BoardSolid, NamesStayWhenPartsGetOtherNumbers) {
    Hand hand;
    hand.add("R1", bench::resistor0603(), {at(10, 10), 0});
    hand.add("R2", bench::resistor0603(), {at(20, 10), 0});
    settle(hand.d);
    SolidBoard board;
    board.follow(hand.d);
    const auto before = board.part();
    std::swap(hand.d.circuit.components[0].reference, hand.d.circuit.components[1].reference);
    settle(hand.d);
    board.follow(hand.d);
    const Component& first = hand.d.circuit.components[0];
    EXPECT_EQ(bodyOf(*board.part(), first)->name, "R1"); // as it is printed on the board
    takeAll(hand.d);
    EXPECT_TRUE(board.follow(hand.d));
    EXPECT_EQ(bodyOf(*board.part(), first)->name, "R2");
    EXPECT_TRUE(bodyOf(*board.part(), first)->shape.IsEqual(bodyOf(*before, first)->shape));
    EXPECT_EQ(bodyOf(*board.part(), first)->named.faces.front().second, bodyOf(*before, first)->named.faces.front().second);
}

TEST(BoardSolid, ShowsWhatTheLayoutHasUntilThatFollowsTheCircuit) {
    Hand hand;
    hand.add("R1", bench::resistor0603(), {at(10, 10), 0});
    hand.add("U1", bench::soic8(), {at(30, 20), 90});
    settle(hand.d);
    SolidBoard board;
    board.follow(hand.d);
    const auto before = board.part();
    const Component resistor = hand.d.circuit.components[0], chip = hand.d.circuit.components[1];
    hand.d.circuit.components.removeFirst(); // one is gone, and one gets another footprint
    const Footprint other = footprintOf(bench::dip8());
    hand.d.keep(other);
    hand.d.circuit.components[0].footprint = other.name;
    settle(hand.d);
    board.follow(hand.d);
    for (const Component& c : {resistor, chip}) {
        const doc::Body *was = bodyOf(*before, c), *is = bodyOf(*board.part(), c);
        ASSERT_TRUE(is) << c.reference.toStdString();
        EXPECT_EQ(is->name, c.reference);
        EXPECT_TRUE(is->shape.IsEqual(was->shape)) << c.reference.toStdString();
    }
    hand.d.layout = LayoutUpdate(hand.d).apply({}).design.layout;
    board.follow(hand.d);
    EXPECT_FALSE(bodyOf(*board.part(), resistor));
    ASSERT_TRUE(bodyOf(*board.part(), chip));
    EXPECT_FALSE(bodyOf(*board.part(), chip)->shape.IsPartner(bodyOf(*before, chip)->shape));
}

namespace {

// All that somebody can see or join of a part.
std::string lookOf(const PartModel& part) {
    std::map<std::string, std::string> bodies;
    for (const doc::Body& body : part.bodies) {
        std::ostringstream s;
        s << body.name.toStdString() << ' ' << (body.color ? body.color->name().toStdString() : "");
        for (const double v : kernel::shapeBounds(body.shape)) {
            s << ' ' << std::llround(v * 1e4);
        }
        s << ' ' << std::llround(volumeOf(body.shape) * 1e3);
        std::map<std::string, std::string> faces;
        for (const auto& [face, name] : body.named.faces) {
            const gp_Pnt p = middleOf(face);
            std::ostringstream f;
            f << std::llround(p.X() * 1e3) << ',' << std::llround(p.Y() * 1e3) << ',' << std::llround(p.Z() * 1e3);
            faces[name] = f.str();
        }
        for (const auto& [ref, color] : body.faceColors) {
            faces[ref.name] += color.name().toStdString();
        }
        for (const auto& [name, where] : faces) {
            s << '\n' << name << ' ' << where;
        }
        bodies[body.id.toString().toStdString()] = s.str();
    }
    std::string all = part.features.front().message.toStdString() + std::to_string(int(part.features.front().state));
    for (const auto& [id, look] : bodies) {
        all += "\n" + look;
    }
    return all;
}

} // namespace

TEST(BoardSolid, FollowingIsTheSameAsMakingAllOfIt) {
    for (const quint32 seed : {1u, 2u, 3u, 4u}) {
        QRandomGenerator random(seed);
        Hand hand;
        Design& d = hand.d;
        const std::vector<Package> packages{bench::resistor0603(), bench::soic8(), bench::sot23(), bench::dip8(), bench::header(4)};
        for (int i = 0; i < 12; ++i) {
            hand.add(QStringLiteral("U%1").arg(i + 1), packages[i % packages.size()],
                     {at(3 + random.bounded(54), 3 + random.bounded(34)), 45.0 * random.bounded(8), random.bounded(2) == 1});
        }
        settle(d);
        SolidBoard board;
        board.follow(d);
        for (int step = 0; step < 25; ++step) {
            const int which = random.bounded(int(d.circuit.components.size()));
            Component& c = d.circuit.components[which];
            const Placement* placement = nullptr;
            for (const Placement* p : d.layout.placements.sorted()) {
                placement = p->component == c.id ? p : placement;
            }
            const int kind = random.bounded(9);
            SCOPED_TRACE(QStringLiteral("seed %1, step %2, kind %3").arg(seed).arg(step).arg(kind).toStdString());
            if (kind < 3 && placement) {
                d.layout.placements.edit(placement->id, [&](Placement& p) {
                    p.place = {at(random.bounded(70), random.bounded(50)), 30.0 * random.bounded(12), random.bounded(2) == 1};
                });
            } else if (kind == 3) {
                c.reference = QStringLiteral("X%1").arg(random.bounded(1000));
            } else if (kind == 4) {
                c.doNotFit = !c.doNotFit;
            } else if (kind == 5 && placement) { // taken off the board, or put on it again
                d.layout.placements.remove(placement->id);
            } else if (kind == 5) {
                d.layout.placements.put({.id = QUuid::createUuid(), .component = c.id, .place = {at(20, 20), 90, true}});
            } else if (kind == 6) { // another package for all of its kind
                if (const auto part = d.parts.value(c.part)) {
                    LibraryPart other = *part;
                    Package& p = *other.footprints.front().package;
                    p.height = p.height.most > 2.0 ? 1.0 : 3.0;
                    d.parts.insert(c.part, std::make_shared<const LibraryPart>(other));
                }
            } else if (kind == 7) {
                d.layout.stack.between.front().thickness += random.bounded(2) == 1 ? 100'000 : -100'000;
            } else if (kind == 8) {
                d.layout.stack.maskColor = QColor::fromHsv(random.bounded(360), 200, 100);
            }
            settle(d);
            if (random.bounded(2) == 1) {
                takeAll(d);
            }
            board.follow(d);
            ASSERT_EQ(lookOf(*board.part()), lookOf(*solidOf(d)));
        }
    }
}

// The boards that are measured (bench/Electrical.cpp), smaller.
TEST(BoardSolid, BenchmarkBoardsChangeAsTheyShould) {
    bench::SolidMove move(80, 0);
    EXPECT_EQ(move.solid.part()->bodies.size(), static_cast<std::size_t>(move.design.layout.placements.size()) + 1);
    for (int i = 0; i < 3; ++i) {
        move.moveOne();
        EXPECT_TRUE(move.onlyOneMoved());
        EXPECT_EQ(lookOf(*move.solid.part()), lookOf(*solidOf(move.design)));
    }
    bench::SolidMove routed(40, 600);
    const std::size_t before = bench::trianglesOf(*routed.solid.part());
    routed.addTrack();
    EXPECT_GT(bench::trianglesOf(*routed.solid.part()), before);
    EXPECT_EQ(bench::trianglesOf(*routed.solid.part()), bench::trianglesOf(*solidOf(routed.design)));
}

} // namespace bl::board
