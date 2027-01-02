// The files a board is made from, read back with the program's own reader, which shares no code with the writers: the copper of
// every layer and net, the mask, the holes, what is refused, and that either all files are written or none.

#include "FactoryBoards.h"
#include "board/BoardDocument.h"
#include "board/CopperFill.h"
#include "board/FactoryFiles.h"
#include "board/GerberView.h"
#include "board/PadFace.h"
#include "board/Parts.h"
#include "bl/Version.h"
#include "fabrication/read/Drill.h"

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QTimeZone>

#include <gtest/gtest.h>

#include <algorithm>
#include <map>
#include <numbers>
#include <random>
#include <set>

namespace bl::board {
namespace {

namespace read = fabrication::read;
using namespace tests;
using planar::Area;

// The reader and the editor each make short straight lines of an arc, half a micrometre from it at most.
constexpr Length kSame = 1 * um;

void expectSame(const Area& expected, const Area& made, const std::string& what) {
    for (const auto& [a, b, missing] : {std::tuple(&expected, &made, true), {&made, &expected, false}}) {
        const Area rest = a->subtract(*b).offset(-kSame);
        if (!rest.empty()) {
            const Point p = rest.rings().front().front();
            ADD_FAILURE() << what << (missing ? " lacks " : " has too much: ") << rest.area() / 1e12 << " mm2 at " << planar::toMm(p.x) << ", " << planar::toMm(p.y);
        }
    }
}

// --- what is on a board, by the plain shapes of its pieces ----------------------------------------------

struct Sheet {
    std::map<QString, std::vector<Area>> nets; // and "" for what is joined to nothing
    Area of(const QString& net) const { return nets.contains(net) ? Area::join(nets.at(net)) : Area(); }
    Area all() const {
        std::vector<Area> every;
        for (const auto& [net, areas] : nets) {
            every.insert(every.end(), areas.begin(), areas.end());
        }
        return Area::join(every);
    }
};

Area wholePad(Pad pad) {
    pad.hole.reset();
    return copperOf(pad);
}

Sheet copperOn(const Design& d, Layer layer) {
    Sheet sheet;
    const auto names = netNames(d);
    const auto put = [&](const QUuid& net, Area area) { sheet.nets[names.value(net)].push_back(std::move(area)); };
    const Parts parts(d);
    for (const Placement& p : d.layout.placements) {
        for (const PlacedPad& placed : parts.pads(p)) {
            if (placed.pad.hole || (layer.inner == 0 && placed.pad.bottom == layer.bottom)) {
                put(placed.net, copperOf(placed.pad));
            }
        }
        for (const Print& print : parts.prints(p)) {
            if (print.layer == layer) put({}, inkOf(print));
        }
    }
    for (const Track& t : d.layout.tracks) {
        if (t.layer == layer) put(t.net, copperOf(t));
    }
    for (const Via& v : d.layout.vias) put(v.net, copperOf(v));
    for (const CopperArea& a : d.layout.areas) {
        if (a.layer == layer) put(a.net, d.fillings.value(a.id)->copper);
    }
    for (const Drawing& drawing : d.layout.drawings) {
        if (drawing.print.layer == layer && !drawing.negative) put({}, inkOf(filledIn(d, drawing.print)));
    }
    return sheet;
}

// Of the mask or the stencil.
Area openOn(const Design& d, Layer layer) {
    std::vector<Area> all;
    const Parts parts(d);
    const bool mask = layer.kind == LayerKind::Mask;
    for (const Placement& p : d.layout.placements) {
        for (const PlacedPad& placed : parts.pads(p)) {
            const Pad& pad = placed.pad;
            if (mask ? pad.hasMask && (pad.hole || pad.bottom == layer.bottom) : pad.hasPaste && !pad.hole && pad.bottom == layer.bottom) {
                all.push_back(wholePad(pad).offset(mask ? pad.mask.value_or(kMaskGrowth) : pad.paste.value_or(0)));
            }
        }
        for (const Print& print : parts.prints(p)) {
            if (print.layer == layer) all.push_back(inkOf(print));
        }
    }
    for (const Via& v : d.layout.vias) {
        if (mask && d.layout.stack.openVias) all.push_back(Area::circle(v.at, v.size / 2 + kMaskGrowth));
    }
    for (const Drawing& drawing : d.layout.drawings) {
        if (drawing.print.layer == layer) all.push_back(inkOf(filledIn(d, drawing.print)));
        if (mask && drawing.freeRing > 0 && drawing.print.layer.bottom == layer.bottom) {
            const auto& dot = std::get<PrintLine>(drawing.print.shape);
            all.push_back(Area::circle(dot.from, dot.width / 2 + drawing.freeRing));
        }
    }
    return Area::join(all);
}

// What a plot leaves of one net when it is drawn in its order.
Area netOf(const read::Plot& plot, const std::string& net) {
    Area made;
    std::vector<Area> same;
    bool clear = false;
    const auto flush = [&] {
        const Area all = Area::join(same);
        made = clear ? made.subtract(all) : made.joined(all);
        same.clear();
    };
    for (const read::Shape& shape : plot.shapes) {
        const auto n = shape.attributes.find(".N");
        if ((n == shape.attributes.end() || n->second.empty() ? std::string() : n->second.front()) != net) continue;
        if (shape.clear != clear) flush();
        clear = shape.clear;
        same.push_back(shape.polygons());
    }
    flush();
    return made;
}

using Files = std::vector<FactoryFile>;
const FactoryFile* fileOf(const Files& files, Layer layer) {
    const auto found = std::ranges::find(files, std::optional(layer), &FactoryFile::layer);
    return found == files.end() ? nullptr : &*found;
}
read::Plot plotOf(const QByteArray& bytes) {
    read::Plot plot = read::gerber({bytes.constData(), static_cast<std::size_t>(bytes.size())});
    EXPECT_TRUE(plot.unknown.empty() && plot.legacy.empty());
    return plot;
}

struct Bored {
    Point low, high; // ends, the lower first
    Length size = 0;
    bool plated = false;
    auto operator<=>(const Bored& o) const { return std::tuple(low.x, low.y, high.x, high.y, size, plated) <=> std::tuple(o.low.x, o.low.y, o.high.x, o.high.y, o.size, o.plated); }
    bool operator==(const Bored&) const = default;
};
Bored bored(Point a, Point b, Length size, bool plated) {
    if (std::pair(b.x, b.y) < std::pair(a.x, a.y)) std::swap(a, b);
    return {a, b, size, plated};
}

void expectBoard(const Design& d, const Files& files) {
    const auto names = netNames(d);
    for (const Layer layer : copperLayers(d.layout.stack)) {
        const FactoryFile* file = fileOf(files, layer);
        ASSERT_TRUE(file) << keyOf(layer);
        const read::Plot plot = plotOf(file->bytes);
        const Sheet sheet = copperOn(d, layer);
        expectSame(sheet.all(), plot.polygons(), file->name.toStdString());
        std::set<QString> nets{QString()};
        for (const QString& name : names) nets.insert(name);
        for (const QString& net : nets) {
            expectSame(sheet.of(net), netOf(plot, net.toStdString()), file->name.toStdString() + ", net " + net.toStdString());
        }
    }
    for (const LayerKind kind : {LayerKind::Mask, LayerKind::Paste}) {
        for (const bool bottom : {false, true}) {
            const FactoryFile* file = fileOf(files, {kind, bottom});
            const Area expected = openOn(d, {kind, bottom});
            if (!file) {
                EXPECT_TRUE(kind == LayerKind::Paste && expected.empty());
                continue;
            }
            expectSame(expected, plotOf(file->bytes).polygons(), file->name.toStdString());
        }
    }
    const FactoryFile* edge = fileOf(files, {LayerKind::Outline});
    ASSERT_TRUE(edge);
    const Area& board = d.form.shape->board;
    expectSame(board.offset(50 * um).subtract(board.offset(-50 * um)), plotOf(edge->bytes).polygons(), "the outline");

    std::vector<Bored> expected, made;
    const Parts parts(d);
    for (const Placement& p : d.layout.placements) {
        for (const PlacedPad& placed : parts.pads(p)) {
            if (const auto& hole = placed.pad.hole) {
                const Length size = std::min(hole->width, hole->height), rest = std::max(hole->width, hole->height) - size;
                const Point half = planar::turned(hole->width > hole->height ? Point{rest / 2, 0} : Point{0, rest / 2}, placed.pad.angle);
                expected.push_back(bored(placed.pad.at - half, placed.pad.at + half, size, hole->plated));
            }
        }
    }
    for (const Via& v : d.layout.vias) expected.push_back(bored(v.at, v.at, v.hole, true));
    for (const BoardHole& h : d.form.shape->holes) expected.push_back(bored(h.from, h.to, h.size, h.plated));
    for (const FactoryFile& file : files) {
        if (file.layer) continue;
        const read::Plot plot = read::drill({file.bytes.constData(), static_cast<std::size_t>(file.bytes.size())});
        EXPECT_TRUE(plot.unknown.empty());
        for (const read::Shape& hit : plot.shapes) {
            const bool slot = hit.kind == read::Shape::Stroke;
            made.push_back(bored(slot ? hit.edge.start : hit.at, slot ? hit.edge.end : hit.at, hit.diameter, hit.plated.value_or(false)));
        }
    }
    std::ranges::sort(expected), std::ranges::sort(made);
    EXPECT_EQ(expected.size(), made.size());
    for (std::size_t i = 0; i < std::min(expected.size(), made.size()); ++i) {
        EXPECT_TRUE(expected[i] == made[i]) << "hole " << i << " at " << planar::toMm(expected[i].low.x) << ", " << planar::toMm(expected[i].low.y);
    }
}

const FactoryOptions kGolden{.board = "everything", .made = QDateTime({2027, 1, 2}, {12, 0}, QTimeZone::UTC)};

QString refusal(const Design& d) {
    try {
        factoryFiles(d);
    } catch (const std::runtime_error& e) {
        return QString::fromUtf8(e.what());
    }
    return {};
}

// --- tests ---------------------------------------------------------------------------------------------

class BoardFactoryRandom : public ::testing::TestWithParam<int> {};

TEST_P(BoardFactoryRandom, AreTheBoard) {
    for (int i = 0; i < 20; ++i) {
        const unsigned seed = static_cast<unsigned>(GetParam() * 20 + i);
        SCOPED_TRACE("board " + std::to_string(seed));
        const Chance board(seed);
        expectBoard(board.d, factoryFiles(board.d, {.origin = Point{}}));
        if (HasFailure()) return;
    }
}
INSTANTIATE_TEST_SUITE_P(Boards, BoardFactoryRandom, ::testing::Range(0, 10));

TEST(BoardFactoryFiles, OneOfEverything) {
    const Design d = everything();
    const Files files = factoryFiles(d, kGolden);
    QStringList names;
    const QDir golden(QStringLiteral(BL_GOLDEN "/factory"));
    for (const FactoryFile& file : files) {
        names << file.name;
        // The version of the program is in every file.
        const QByteArray made = QByteArray(file.bytes).replace("\r", "").replace(kVersion, "VERSION");
        QFile known(golden.filePath(file.name));
        if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
            ASSERT_TRUE(QDir().mkpath(golden.path()) && known.open(QIODevice::WriteOnly));
            known.write(made);
            continue;
        }
        ASSERT_TRUE(known.open(QIODevice::ReadOnly)) << file.name.toStdString() << " is missing";
        EXPECT_TRUE(known.readAll().replace("\r", "") == made) << file.name.toStdString() << " has changed: look at it, then set BL_UPDATE_GOLDEN";
    }
    EXPECT_EQ(names, QStringList({"everything-silkscreen-top.gbr", "everything-paste-top.gbr", "everything-mask-top.gbr", "everything-copper-top.gbr",
                                  "everything-copper-l2.gbr", "everything-copper-l3.gbr", "everything-copper-bottom.gbr", "everything-mask-bottom.gbr",
                                  "everything-paste-bottom.gbr", "everything-silkscreen-bottom.gbr", "everything-outline.gbr", "everything-holes-plated.drl",
                                  "everything-holes-unplated.drl"}));
    expectBoard(d, factoryFiles(d, {.origin = Point{}}));
}

// A hole in an area is cut out of all that the file has drawn before it. Where areas of one net overlap, that is copper.
TEST(BoardFactoryFiles, AHoleInOneAreaLeavesTheOthers) {
    for (const unsigned seed : {10'002u, 10'094u}) { // two areas; print
        SCOPED_TRACE(seed);
        const Chance board(seed);
        expectBoard(board.d, factoryFiles(board.d, {.origin = Point{}}));
    }
    Design d = everything();
    const auto square = [](double x, double y, double size) { return Contour{at(x, y), at(x + size, y), at(x + size, y + size), at(x, y + size)}; };
    const QUuid net = d.circuit.nets[0].id;
    for (const CopperArea* a : d.layout.areas.sorted()) d.layout.areas.remove(a->id);
    CopperArea large{.id = QUuid::createUuid(), .net = net, .layer = {LayerKind::Copper, true}, .smallestIsland = 1 * um};
    large.outline = square(24, 17, 9);
    CopperArea small = large, inner = large;
    small.id = QUuid::createUuid(), inner.id = QUuid::createUuid();
    small.outline = square(25, 18, 7), small.cuts = {square(26, 19, 5)};
    inner.outline = square(26.5, 19.5, 4), inner.cuts = {square(27.5, 20.5, 2)};
    for (const CopperArea& a : {large, small, inner}) d.layout.areas.put(a);
    fillAll(d);
    expectBoard(d, factoryFiles(d, {.origin = Point{}}));
}

TEST(BoardFactoryFiles, AllCountFromOneOrigin) {
    const Design d = everything();
    const FactoryData here = factoryData(d), there = factoryData(d, {.origin = Point{}});
    ASSERT_EQ(here.layers.size(), there.layers.size());
    for (std::size_t i = 0; i < here.layers.size(); ++i) {
        const auto read = [](const FactoryLayer& layer) { return plotOf(QByteArray::fromStdString(fabrication::gerber::write(layer.picture))).polygons(); };
        EXPECT_TRUE(read(here.layers[i]).moved(at(5, 5)) == read(there.layers[i])) << i;
    }
    ASSERT_EQ(here.holes.size(), there.holes.size());
    for (std::size_t i = 0; i < here.holes.size(); ++i) {
        EXPECT_EQ(here.holes[i].start + at(5, 5), there.holes[i].start);
    }
    EXPECT_EQ(testPointsOf(d).front().at + at(5, 5), testPointsOf(d, {.origin = Point{}}).front().at);
}

TEST(BoardFactoryFiles, APartBelowIsMirroredAndThenTurned) {
    const Design d = everything(); // U2 stands at 22, 20 and is turned by 33 degrees
    const Files files = factoryFiles(d, {.origin = Point{}});
    const read::Plot plot = plotOf(fileOf(files, {LayerKind::Copper, true})->bytes);
    std::map<std::string, Point> pins;
    for (const read::Shape& shape : plot.shapes) {
        const auto pin = shape.attributes.find(".P");
        if (pin != shape.attributes.end() && pin->second.front() == "U2") pins[pin->second[1]] = shape.at;
    }
    ASSERT_EQ(pins.size(), 5u);
    const double c = std::cos(33 * std::numbers::pi / 180), s = std::sin(33 * std::numbers::pi / 180);
    for (const auto& [pin, x] : {std::pair("1", 4.0), {"2", 2.0}, {"3", 0.0}, {"4", -2.0}, {"5", -4.0}}) { // left is right
        EXPECT_NEAR(planar::toMm(pins[pin].x), 22 + x * c, 2e-6) << pin;
        EXPECT_NEAR(planar::toMm(pins[pin].y), 20 + x * s, 2e-6) << pin;
    }
    const auto placed = placementsOf(d);
    const auto below = std::ranges::find(placed, "U2", &fabrication::Placement::reference);
    ASSERT_NE(below, placed.end());
    EXPECT_TRUE(below->bottom);
    EXPECT_EQ(below->angle, 33.0);
}

TEST(BoardFactoryFiles, PadsSayWhatTheyAre) {
    const Design d = everything();
    const read::Plot plot = plotOf(fileOf(factoryFiles(d), {})->bytes);
    std::map<std::string, std::set<std::string>> uses; // by pin, or "" for what is none
    std::set<std::string> nets;
    for (const read::Shape& shape : plot.shapes) {
        const auto pin = shape.attributes.find(".P"), use = shape.attributes.find(".AperFunction"), net = shape.attributes.find(".N");
        if (use != shape.attributes.end()) uses[pin == shape.attributes.end() ? "" : pin->second[0] + "." + pin->second[1]].insert(use->second.front());
        if (net != shape.attributes.end()) nets.insert(net->second.empty() ? "" : net->second.front());
    }
    EXPECT_EQ(uses["U1.1"], std::set<std::string>{"SMDPad"});
    EXPECT_EQ(uses["U1.3"], std::set<std::string>{"SMDPad"}); // its opening is smaller than it, which the file says too
    EXPECT_EQ(uses["J1.A1"], std::set<std::string>{"ComponentPad"});
    EXPECT_TRUE(uses[""].contains("ViaPad") && uses[""].contains("Conductor") && uses[""].contains("NonConductor"));
    EXPECT_TRUE(nets.contains("GND") && nets.contains("VCC") && nets.contains("SDA"));
}

TEST(BoardFactoryFiles, PrintEndsAtOpeningsAndAtTheEdge) {
    Design d = everything();
    const auto inkOn = [&](bool bottom) { return plotOf(fileOf(factoryFiles(d, {.origin = Point{}}), {LayerKind::Silkscreen, bottom})->bytes).polygons(); };
    const Area top = inkOn(false);
    EXPECT_TRUE(top.intersect(openOn(d, {LayerKind::Mask})).offset(-kSame).empty());
    EXPECT_TRUE(top.subtract(d.form.shape->board).offset(-kSame).empty());
    EXPECT_TRUE(top.contains(at(36.5, 27.5)));  // of the line over the edge, what is on the board
    EXPECT_FALSE(top.contains(at(41, 23)));
    EXPECT_TRUE(top.contains(at(5.5, 23.3)));   // the line of U1 between its pads
    EXPECT_FALSE(inkOn(true).empty());
}

TEST(BoardFactoryFiles, TheDayIsTheSameInAllAndOneGivenStays) {
    Design d = everything();
    const auto words = [&](const FactoryOptions& options) { return fileOf(factoryFiles(d, options), {LayerKind::Silkscreen})->bytes; };
    FactoryOptions other = kGolden;
    other.made = kGolden.made.addDays(1);
    const auto shapes = [](const QByteArray& bytes) { return plotOf(bytes).polygons(); };
    EXPECT_FALSE(shapes(words(kGolden)) == shapes(words(other)));
    d.drafting.title.push_back({"Date", "2026-12-24"});
    EXPECT_TRUE(shapes(words(kGolden)) == shapes(words(other)));
}

TEST(BoardFactoryFiles, NamesAreReadBackAsTheirLayers) {
    const Design d = everything();
    for (const FileNames& names : fileNames()) {
        for (const FactoryFile& file : factoryFiles(d, {.names = names.id, .board = "Card/left: 2"})) {
            EXPECT_TRUE(file.name.startsWith("Card-left--2")) << file.name.toStdString();
            EXPECT_TRUE(gerberPath(file.name)) << file.name.toStdString();
            const read::Plot bare; // without the attribute that says it
            const QString byName = gerberRole(file.name, bare), byFile = file.layer ? gerberRole("x", plotOf(file.bytes)) : QString();
            if (!file.layer) {
                EXPECT_EQ(byName, file.name.contains("unplated") || file.name.contains("npth") ? "NonPlated" : "Plated");
            } else {
                const QStringList one = byName.split(','), other = byFile.split(','); // "Copper,Top" is "Copper,L1,Top"
                EXPECT_TRUE(byFile.startsWith(byName) || (one.first() == other.first() && one.last() == other.last())) << file.name.toStdString() << ": " << byName.toStdString() << " and " << byFile.toStdString();
            }
        }
    }
    EXPECT_THROW(factoryFiles(d, {.names = "mine"}), std::runtime_error);
}

TEST(BoardFactoryFiles, SaysWhyThereAreNone) {
    const Design good = everything();
    EXPECT_EQ(refusal(good), QString());

    Design d;
    EXPECT_EQ(refusal(d), "The board has no closed outline. Draw one first.");

    Chance open(3);
    open.d.form = {};
    for (const Drawing* line : open.d.layout.drawings.sorted()) open.d.layout.drawings.remove(line->id);
    open.d.layout.drawings.put({QUuid::createUuid(), {Layer{LayerKind::Outline}, PrintLine{at(0, 0), at(10, 0), 100 * um}}});
    open.d.layout.drawings.put({QUuid::createUuid(), {Layer{LayerKind::Outline}, PrintLine{at(10, 0), at(10, 10), 100 * um}}});
    followForm(open.d);
    EXPECT_TRUE(refusal(open.d).startsWith("The outline of the board cannot be made.")) << refusal(open.d).toStdString();

    d = good;
    d.layout.vias.edit(d.layout.vias.sorted().front()->id, [](Via& v) { v.hole = v.size; });
    EXPECT_TRUE(refusal(d).startsWith("The hole of the via at ")) << refusal(d).toStdString();

    d = good;
    Footprint pins = *d.footprints.value("pins");
    pins.pads[1].hole = Hole{2 * mm, 2 * mm};
    d.keep(pins);
    takeAll(d);
    fillAll(d);
    EXPECT_TRUE(refusal(d).contains("pad A2 of J1")) << refusal(d).toStdString();

    d = good;
    d.fillings.remove(d.layout.areas.sorted().front()->id);
    EXPECT_EQ(refusal(d), "A copper area is not filled. Fill it first.");
}

TEST(BoardFactoryFiles, NothingIsWrittenOfAnAreaThatIsOutOfDate) {
    BoardDocument document("Sensor", everything());
    document.copper().fill();
    QTemporaryDir folder;
    const QStringList written = writeFactoryFiles(document, folder.path());
    EXPECT_EQ(written.size(), 13);
    EXPECT_EQ(QDir(folder.path()).entryList(QDir::Files).size(), 13);
    EXPECT_TRUE(QFile::exists(folder.filePath("Sensor-copper-top.gbr")));

    document.transact("Via", [](Design& d) {
        d.layout.vias.put({.id = QUuid::createUuid(), .net = d.layout.vias.sorted().front()->net, .at = at(15, 5)});
        return true;
    });
    QTemporaryDir other;
    EXPECT_THROW(writeFactoryFiles(document, other.path()), std::runtime_error);
    EXPECT_TRUE(QDir(other.path()).isEmpty());
    EXPECT_THROW(writeFactoryFiles(document, other.filePath("none")), std::runtime_error);
}

TEST(BoardFactoryFiles, AllAreWrittenOrNone) {
    BoardDocument document("Sensor", everything());
    document.copper().fill();
    QTemporaryDir folder;
    ASSERT_TRUE(QDir(folder.path()).mkdir("Sensor-outline.gbr")); // something is in the way
    EXPECT_THROW(writeFactoryFiles(document, folder.path()), std::runtime_error);
    EXPECT_EQ(QDir(folder.path()).entryList(QDir::AllEntries | QDir::NoDotAndDotDot), QStringList{"Sensor-outline.gbr"});
}

TEST(BoardFactoryFiles, TestPointsHaveNamesThatFit) {
    Design d = everything();
    for (Component& c : d.circuit.components) {
        if (c.reference == "J1") c.reference = "Left/Connector12";
        if (c.reference == "U2") c.reference = "Left/U1";
    }
    takeAll(d);
    const auto points = testPointsOf(d);
    std::set<std::string> references;
    for (const auto& p : points) {
        EXPECT_LE(p.reference.size(), 6u);
        EXPECT_LE(p.pin.size(), 4u);
        EXPECT_TRUE(p.via == p.pin.empty());
        if (!p.via) references.insert(p.reference);
    }
    EXPECT_EQ(references.size(), 3u); // no two are the same
    EXPECT_TRUE(references.contains("U1"));
    EXPECT_FALSE(fabrication::writeTestNetlist(points, 4).empty());
}

TEST(BoardFactoryFiles, VeryFlatArcs) { // a file has no place for a centre that far away
    for (const Length rise : {2 * um, 20 * um, 100 * um, 200 * um}) { // from 81 m to 0.8 m round
        SCOPED_TRACE(rise);
        Design d = everything();
        d.layout.tracks.put({.id = QUuid::createUuid(), .net = d.circuit.nets[0].id, .layer = {LayerKind::Copper, true}, .from = at(2, 2), .to = at(38, 2), .over = at(20, 2) + Point{0, rise}});
        fillAll(d);
        expectBoard(d, factoryFiles(d, {.origin = Point{}}));
    }
}

TEST(BoardFactoryFiles, AVeryFlatEdge) {
    Design d;
    d.layout.stack = stackOf(2);
    QRandomGenerator ids(5);
    const double half = 20.0, radius = 1'500.0, low = std::sqrt(radius * radius - half * half), turn = std::asin(half / radius) * 180 / std::numbers::pi;
    const auto draw = [&](auto shape) { d.layout.drawings.put({.id = idOf(ids), .print = {Layer{LayerKind::Outline}, shape}}); };
    draw(PrintLine{at(-half, 0), at(-half, -30), 100 * um});
    draw(PrintLine{at(-half, -30), at(half, -30), 100 * um});
    draw(PrintLine{at(half, -30), at(half, 0), 100 * um});
    draw(PrintArc{at(0, -low), planar::fromMm(radius), 100 * um, 90 - turn, 2 * turn});
    followForm(d);
    ASSERT_TRUE(d.form.shape);
    expectBoard(d, factoryFiles(d, {.origin = Point{}}));
}

// --- one place says what a pad is ------------------------------------------------------------------------

TEST(BoardPadFace, CopperOpeningAndPaste) {
    Pad pad{.number = "1", .size = at(2, 1), .angle = 90};
    EXPECT_TRUE(faceOf(pad, {})->area() == copperOf(pad));
    EXPECT_FALSE(faceOf(pad, {LayerKind::Copper, true}));
    EXPECT_FALSE(faceOf(pad, {LayerKind::Copper, false, 1}));
    EXPECT_EQ(faceOf(pad, {LayerKind::Mask})->size, at(2.1, 1.1));
    EXPECT_EQ(faceOf(pad, {LayerKind::Mask})->corner, kMaskGrowth); // as far from the corners as from the sides
    EXPECT_EQ(faceOf(pad, {LayerKind::Paste})->size, at(2, 1));
    pad.paste = -500 * um;
    EXPECT_FALSE(faceOf(pad, {LayerKind::Paste})); // nothing is left
    pad.hole = Hole{800 * um, 400 * um};
    for (const Layer layer : {Layer{LayerKind::Copper}, Layer{LayerKind::Copper, true}, Layer{LayerKind::Copper, false, 1}, Layer{LayerKind::Mask}, Layer{LayerKind::Mask, true}}) {
        EXPECT_TRUE(faceOf(pad, layer));
    }
    EXPECT_FALSE(isOn(pad, {LayerKind::Paste}));
    const Bore bore = boreOf(pad);
    EXPECT_EQ(bore.size, 400 * um);
    EXPECT_EQ(std::abs(bore.to.y - bore.from.y), 400 * um); // it is turned with the pad
    pad.hole = Hole{2 * mm, 1 * mm, false};
    pad.shape = PadShape::Obround;
    EXPECT_FALSE(faceOf(pad, {})); // nothing but a hole
}

} // namespace
} // namespace bl::board
