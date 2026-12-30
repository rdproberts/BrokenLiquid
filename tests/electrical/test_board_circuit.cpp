// The circuit of a board: what a drawing connects, and which net is which after an edit.

#include "bench/CircuitFixture.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <fstream>
#include <set>

using namespace bl;
using namespace bl::board;
using bench::on;
using electrical::BlockUse;
using electrical::isBus;
using electrical::Label;
using electrical::signalsOf;
using planar::Point;

namespace {

const bench::Symbols kSymbols;

// A circuit written down in a few words. Places are columns and rows of the grid.
struct Sketch {
    Circuit circuit;
    Sketch() { page("Page 1"); }

    Page& now() { return circuit.pages.last(); }
    void page(const QString& name, const QUuid& block = {}) {
        circuit.pages.append(Page{.id = QUuid::createUuid(), .name = name, .block = block});
    }
    QUuid block(const QString& name) {
        circuit.blocks.append({QUuid::createUuid(), name});
        return circuit.blocks.last().id;
    }
    QUuid part(const QString& reference, const QString& symbol, Point at, int turns = 0, int unit = 1) {
        const auto it = std::ranges::find(circuit.components, reference, &Component::reference);
        QUuid id = it == circuit.components.end() ? QUuid::createUuid() : it->id;
        if (it == circuit.components.end()) {
            circuit.components.append(Component{.id = id, .reference = reference, .symbol = symbol});
        }
        now().symbols.append({QUuid::createUuid(), id, unit, {at, turns}});
        return id;
    }
    void wire(Point a, Point b, bool bus = false) { now().lines.append({QUuid::createUuid(), a, b, bus}); }
    void join(Point at) { now().junctions.append({QUuid::createUuid(), at}); }
    void label(const QString& text, Point at, bool port = false) {
        now().labels.append({QUuid::createUuid(), at, text, 0, port});
    }
    void supply(const QString& name, Point at) { now().supplies.append({QUuid::createUuid(), name, "supply", {at}}); }
    void mark(Point at) { now().openMarks.append({QUuid::createUuid(), at}); }
    void box(const QUuid& block, const QString& name, Point at, const QList<electrical::BlockPin>& pins) {
        now().uses.append({QUuid::createUuid(), block, name, at, on(10, 10), pins});
    }

    Connections update() {
        auto result = connect(circuit, kSymbols);
        circuit.nets = result.nets;
        return result;
    }
    QString nameOf(const PinRef& pin) const {
        return referenceOf(circuit, *component(circuit, pin.component), pin.path) + '.' + pin.number;
    }
    // "GND: R1.1 R2.2", the names nobody gave as "-".
    QStringList list() {
        QStringList out;
        for (const Net& net : update().nets) {
            QStringList pins;
            for (const PinRef& pin : net.pins) {
                pins << nameOf(pin);
            }
            pins.sort();
            out << ((net.given ? net.name : "-") + ": " + pins.join(' ')).trimmed();
        }
        return out;
    }
    const Net* netOf(const QString& pin) const {
        for (const Net& net : circuit.nets) {
            for (const PinRef& own : net.pins) {
                if (nameOf(own) == pin) {
                    return &net;
                }
            }
        }
        return nullptr;
    }
};

std::string sorted(QStringList list) {
    list.sort();
    return list.join(" | ").toStdString();
}
#define EXPECT_LIST(sketch, ...) EXPECT_EQ(sorted((sketch).list()), sorted(QStringList(__VA_ARGS__)))

} // namespace

TEST(BoardCircuit, LinesJoinWhereSomethingStands) {
    Sketch s;
    s.part("R1", "two", on(1, 0));  // pins at 0 and 2
    s.part("R2", "two", on(11, 0)); // 10 and 12
    s.wire(on(2, 0), on(10, 0));
    s.part("R3", "two", on(6, 5), 1); // upright: 4 below, 6 above
    EXPECT_LIST(s, {"-: R1.2 R2.1"});
    s.wire(on(6, 4), on(6, -4)); // crosses only: R3.1 is on a wire of its own
    EXPECT_LIST(s, {"-: R1.2 R2.1", "-: R3.1"});
    s.join(on(6, 0));
    EXPECT_LIST(s, {"-: R1.2 R2.1 R3.1"});
    s.now().junctions.clear();
    s.now().lines.last().to = on(6, 0); // ends on it
    EXPECT_LIST(s, {"-: R1.2 R2.1 R3.1"});
    s.part("R4", "two", on(8, 0)); // stands on the wire with both pins, as people do before they cut it
    EXPECT_LIST(s, {"-: R1.2 R2.1 R3.1 R4.1 R4.2"});
    s.part("R5", "two", on(13, 0)); // pin on pin
    EXPECT_LIST(s, {"-: R1.2 R2.1 R3.1 R4.1 R4.2", "-: R2.2 R5.1"}); // R5 at 12 and 14
}

TEST(BoardCircuit, SlantedAndOverlappingLines) {
    Sketch s;
    s.part("R1", "two", on(1, 0));
    s.part("R2", "two", on(9, 4)); // 8,4
    s.wire(on(2, 0), on(8, 3));
    EXPECT_LIST(s, {"-: R1.2"});
    s.wire(on(4, 1), on(8, 4)); // begins on the slanted one
    EXPECT_LIST(s, {"-: R1.2 R2.1"});
    s.now().lines.last().from.x += 1; // a nanometre beside it
    EXPECT_LIST(s, {"-: R1.2", "-: R2.1"});
    s.now().lines = {};
    s.part("R3", "two", on(21, 0)); // 20
    s.wire(on(2, 0), on(15, 0));
    s.wire(on(20, 0), on(12, 0)); // over the other for a part of its length
    EXPECT_LIST(s, {"-: R1.2 R3.1"});
}

TEST(BoardCircuit, NamesReachAcrossPages) {
    Sketch s;
    s.part("R1", "two", on(1, 0));
    s.wire(on(2, 0), on(4, 0));
    s.label("SDA", on(3, 0));
    s.supply("GND", on(0, 0));
    s.page("Page 2");
    s.part("R2", "two", on(1, 0));
    s.label("SDA", on(0, 0)); // on the pin itself
    s.supply("GND", on(2, 0));
    s.part("R3", "two", on(1, 5));
    s.label("sda", on(0, 5)); // another name
    s.label("GND", on(2, 5)); // the supply, as it is called so
    EXPECT_LIST(s, {"GND: R1.1 R2.2 R3.2", "SDA: R1.2 R2.1", "sda: R3.1"});
    s.supply("+5V", on(4, 0)); // not on R2
    s.label("A", on(2, 0));    // the supply's name wins
    EXPECT_LIST(s, {"+5V:", "GND: R1.1 R2.2 R3.2", "SDA: R1.2 R2.1", "sda: R3.1"});
}

TEST(BoardCircuit, SignalsOfABus) {
    const auto all = [](const char* name) { return signalsOf(name).join(' ').toStdString(); };
    EXPECT_EQ(all("D[0..3]"), "D0 D1 D2 D3");
    EXPECT_EQ(all("D[2..0]_N"), "D2_N D1_N D0_N");
    EXPECT_EQ(all("SDA, SCL,A[0..1]"), "SDA SCL A0 A1");
    EXPECT_EQ(all("X[4..4]"), "X4");
    EXPECT_EQ(all("RESET"), "RESET");
    for (const char* plain : {"D[a..b]", "D[3]", "D[..]", "D]0..3[", "D[-1..2]", "D[0..99999]", "[", "D[0..3"}) {
        EXPECT_EQ(all(plain), plain);
        EXPECT_FALSE(isBus(plain)) << plain;
    }
    EXPECT_TRUE(isBus("D[0..7]") && isBus("A,B") && !isBus("D0") && !isBus(""));
    EXPECT_EQ(signalsOf("A[0..1023],B[0..1023]").size(), electrical::kMostSignals);
}

TEST(BoardCircuit, BusesTieSignalsInTheirOrder) {
    Sketch s;
    s.wire(on(0, 0), on(20, 0), true);
    s.label("D[0..7]", on(1, 0));
    s.label("Q[7..0]", on(9, 0)); // the same bus under another name
    s.part("R1", "two", on(3, 5));
    s.wire(on(2, 5), on(2, 0)); // leaves the bus as D1
    s.label("D1", on(2, 3));
    s.part("R2", "two", on(13, 5));
    s.wire(on(12, 5), on(12, 0));
    s.label("Q6", on(12, 3));
    s.part("R3", "two", on(17, 5));
    s.wire(on(16, 5), on(16, 0)); // without a name it belongs to no signal
    EXPECT_LIST(s, {"-: R3.1", "D1: R1.1 R2.1"});
    EXPECT_EQ(s.update().findings.size(), 2); // the two names, and the wire without one
    s.label("A[0..3]", on(15, 0));
    const auto found = s.update().findings;
    const auto it = std::ranges::find(found, "4 signals meet a bus of 8", &Finding::text);
    ASSERT_NE(it, found.end());
    EXPECT_EQ(it->item, s.now().labels.last().id);
}

TEST(BoardCircuit, ABlockUsedTwice) {
    Sketch s;
    const QUuid filter = s.block("Filter");
    s.part("U1", "chip", on(20, 20)); // pins 1 to 8 at column 17, rows 27, 25, ...; 9 to 16 at 23, from row 13 up
    s.box(filter, "Left", on(0, 20), {{"IN", on(0, 7)}, {"OUT", on(10, 7)}, {"D[0..1]", on(10, 3)}});
    s.box(filter, "Right", on(30, 20), {{"IN", on(0, -7)}, {"OUT", on(10, 7)}, {"D[0..1]", on(0, 3)}});
    s.wire(on(10, 27), on(17, 27)); // Left's OUT to U1.1
    s.wire(on(23, 13), on(30, 13)); // U1.9 to Right's IN
    s.wire(on(10, 23), on(30, 23), true); // both D, under names of the page's own
    s.label("X[4..5]", on(12, 23));
    s.label("X5", on(17, 25)); // on pin 2
    s.page("Filter", filter);
    s.part("R1", "two", on(1, 0));
    s.part("C1", "two", on(3, 0)); // R1.2 on C1.1
    s.label("IN", on(0, 0), true);
    s.label("OUT", on(2, 0), true);
    s.supply("GND", on(4, 0));
    s.part("R2", "two", on(1, 9));
    s.label("D1", on(0, 9));
    s.label("inner", on(2, 9));
    s.wire(on(0, 12), on(9, 12), true);
    s.label("D[0..1]", on(4, 12), true);
    const QStringList expected{"GND: Left/C1.2 Right/C1.2", "Left/IN: Left/R1.1",       "Left/OUT: Left/C1.1 Left/R1.2 U1.1",
                               "Left/inner: Left/R2.2",     "Right/IN: Right/R1.1 U1.9", "Right/OUT: Right/C1.1 Right/R1.2",
                               "Right/inner: Right/R2.2",   "X5: Left/R2.1 Right/R2.1 U1.2"};
    EXPECT_LIST(s, expected);
    EXPECT_TRUE(s.update().findings.isEmpty()) << s.update().findings.first().text.toStdString();

    // A reference of its own for one use.
    auto& r1 = *std::ranges::find(s.circuit.components, QString("R1"), &Component::reference);
    r1.references.append({{s.circuit.pages[0].uses[1].id}, "R101"});
    EXPECT_TRUE(s.netOf("R101.1") && s.netOf("Left/R1.1") && !s.netOf("Right/R1.1"));
    r1.references.clear();

    // A port with a supply's name is fed from outside; a plain label of that name is the supply.
    s.supply("VCC", on(0, 30));
    s.part("R9", "two", on(1, 30));
    s.label("VCC", on(2, 30));
    EXPECT_LIST(s, QStringList(expected) << "VCC: Left/R9.1 Left/R9.2 Right/R9.1 Right/R9.2");
    s.now().labels.last().port = true;
    EXPECT_LIST(s, QStringList(expected) << "Left/VCC: Left/R9.2" << "Right/VCC: Right/R9.2" << "VCC: Left/R9.1 Right/R9.1");
}

TEST(BoardCircuit, BlocksInsideThemselvesAreRefused) {
    Sketch s;
    const QUuid a = s.block("A"), b = s.block("B");
    s.box(a, "a", on(0, 0), {});
    s.page("A", a);
    s.part("R1", "two", on(0, 0));
    s.wire(on(1, 0), on(3, 0));
    s.box(b, "b", on(0, 0), {{"NONE", on(0, 0)}});
    s.page("B", b);
    EXPECT_TRUE(holds(s.circuit, a, b) && holds(s.circuit, a, a) && !holds(s.circuit, b, a));
    ASSERT_EQ(s.update().findings.size(), 1);
    EXPECT_EQ(s.update().findings.first().text.toStdString(), "The block B has no port NONE");
    EXPECT_NO_THROW(circuitFrom(toJson(s.circuit)));
    s.box(a, "again", on(0, 0), {});
    EXPECT_LIST(s, {"-: a/R1.2"});
    EXPECT_EQ(s.update().findings.last().text.toStdString(), "The block of \"again\" is missing, or inside itself");
    EXPECT_THROW(circuitFrom(toJson(s.circuit)), std::runtime_error);
}

TEST(BoardCircuit, UnitsAndOpenPins) {
    Sketch s;
    s.part("U1", "quad", on(0, 0), 0, 1); // A 1 at -2,1; B 2; Y 3 at 2,0
    s.part("U1", "quad", on(10, 0), 0, 5); // 13 and 14
    s.page("Page 2");
    s.part("U1", "quad", on(6, 1), 0, 2); // A 4 at 4,2
    s.part("U1", "quad", on(0, 0), 0, 1); // the first one drawn again
    s.wire(on(2, 0), on(4, 0));           // so this is pin 3 as well
    s.page("Page 3");
    s.supply("+5V", on(0, 0));
    s.now().supplies.last().pose = {on(3, 3), 2, true};
    s.circuit.pages[0].supplies = {};
    s.circuit.pages[0].openMarks = {{QUuid::createUuid(), on(-2, 1)}};
    s.circuit.pages[0].labels = {{QUuid::createUuid(), on(2, 0), "Y1"}};
    EXPECT_LIST(s, {"+5V:", "Y1: U1.3 U1.5"});
    const auto result = s.update();
    ASSERT_EQ(result.open.size(), 6); // 1, 2, 4, 6, 13, 14
    for (const OpenPin& open : result.open) {
        EXPECT_EQ(open.marked, open.pin.number == "1") << open.pin.number.toStdString();
    }
    s.circuit.components.last().symbol = "nothing";
    EXPECT_EQ(s.update().findings.size(), 6); // four drawn units of it, and the label and the mark that were on one
}

TEST(BoardCircuit, AnOpenMarkJoinsNothing) {
    Sketch s;
    s.part("R1", "two", on(1, 0));
    s.part("R2", "two", on(6, 5));
    s.wire(on(2, 0), on(8, 0));
    s.wire(on(5, 5), on(5, -5)); // across the first
    EXPECT_EQ(s.update().nets.size(), 2);
    s.mark(on(5, 0));
    EXPECT_EQ(s.update().nets.size(), 2);
}

TEST(BoardCircuit, ANetStaysTheSameNet) {
    Sketch s;
    for (int i = 0; i < 6; ++i) {
        s.part(QString("R%1").arg(i + 1), "two", on(1 + 4 * i, 0)); // pins at 4i and 4i + 2
    }
    s.wire(on(2, 0), on(4, 0));   // R1-R2
    s.wire(on(10, 0), on(12, 0)); // R3-R4
    s.wire(on(18, 0), on(20, 0)); // R5-R6
    s.update();
    const auto id = [&](const char* pin) { return s.netOf(pin) ? s.netOf(pin)->id : QUuid(); };
    const auto name = [&](const char* pin) { return s.netOf(pin)->name.toStdString(); };
    const QUuid a = id("R1.2"), b = id("R3.2"), c = id("R5.2");
    EXPECT_EQ(name("R1.2") + name("R3.2") + name("R5.2"), "N1N2N3");

    s.label("CLK", on(3, 0)); // a name does not make another net of it
    s.label("DAT", on(11, 0));
    s.update();
    EXPECT_EQ(id("R1.2"), a);
    EXPECT_EQ(name("R1.2"), "CLK");
    std::swap(s.now().labels[0].text, s.now().labels[1].text); // names change places, the copper stays
    s.update();
    EXPECT_EQ(id("R1.2"), a);
    EXPECT_EQ(name("R1.2"), "DAT");

    s.wire(on(4, 0), on(4, 3)); // joined with the unnamed one: the named one is left
    s.wire(on(4, 3), on(18, 3));
    s.wire(on(18, 3), on(18, 0));
    auto result = s.update();
    EXPECT_EQ(id("R1.2"), a);
    EXPECT_EQ(id("R5.2"), a);
    EXPECT_EQ(result.replaced, (QHash<QUuid, QUuid>{{c, a}}));
    s.now().lines.removeLast(); // apart again: the part with the name keeps the id
    s.update();
    EXPECT_EQ(id("R1.2"), a);
    EXPECT_NE(id("R5.2"), a);
    EXPECT_EQ(name("R5.2"), "N1");

    s.now().labels.removeFirst(); // without its name it gets a number
    s.update();
    EXPECT_EQ(id("R1.2"), a);
    EXPECT_EQ(name("R1.2"), "N2");

    s.now().lines.clear();
    s.now().symbols.clear();
    result = s.update();
    ASSERT_EQ(result.nets.size(), 1); // its name is still drawn
    EXPECT_EQ(result.nets.first().id, b);
    EXPECT_TRUE(result.replaced.contains(a) && result.replaced[a].isNull());
}

TEST(BoardCircuit, ANameFindsItsNetAgain) {
    Sketch s;
    s.part("R1", "two", on(1, 0));
    s.supply("GND", on(0, 0));
    s.update();
    const QUuid ground = s.circuit.nets.first().id;
    s.now().symbols.clear();
    s.update();
    ASSERT_EQ(s.circuit.nets.size(), 1); // the supply is still drawn
    s.part("R2", "two", on(1, 0));
    s.update();
    EXPECT_EQ(s.circuit.nets.first().id, ground);
}

TEST(BoardCircuit, FilesKeepEverything) {
    Circuit circuit = bench::circuitOf(100);
    circuit.components[3].fields = {{"Tolerance", "1%"}, {"Größe", "0603"}};
    circuit.components[3].doNotFit = true;
    circuit.components[3].references = {{{QUuid::createUuid()}, "R7"}};
    circuit.components[4].partNumber = "RC-1";
    circuit.components[4].footprint = "chip-0603";
    circuit.blocks = {{QUuid::createUuid(), "Filter"}};
    circuit.pages.append(Page{.id = QUuid::createUuid(), .name = "Filter", .block = circuit.blocks[0].id});
    auto& page = circuit.pages[0];
    page.uses.append({QUuid::createUuid(), circuit.blocks[0].id, "Left", {1, -1}, on(5, 5), {{"IN", {3, 1'234'567}}}});
    page.openMarks.append({QUuid::createUuid(), {-7, 999'999'999}});
    page.labels.append({QUuid::createUuid(), on(1, 1), "OUT", 3, true, electrical::PinKind::OpenCollector});
    page.symbols[0].pose = {{123'456'789, 1}, 3, true};
    page.symbols[0].unit = 2;
    page.lines[0].bus = true;
    circuit.nets = connect(circuit, kSymbols).nets;
    const auto j = toJson(circuit);
    const Circuit back = circuitFrom(nlohmann::json::parse(j.dump()));
    EXPECT_TRUE(back == circuit);
    EXPECT_TRUE(connect(back, kSymbols).nets == circuit.nets);

    const auto refused = [&](const char* why, const std::function<void(nlohmann::json&)>& edit) {
        auto broken = j;
        edit(broken);
        try {
            circuitFrom(broken);
            ADD_FAILURE() << "read, though " << why;
        } catch (const std::runtime_error& e) {
            EXPECT_NE(std::string(e.what()).find(why), std::string::npos) << e.what();
        }
    };
    refused("newer", [](auto& f) { f["schema"] = 2; });
    refused("schema", [](auto& f) { f.erase("schema"); });
    refused("schema", [](auto& f) { f = 3; });
    refused("belongs to no part", [](auto& f) { f["components"].erase(0); });
    refused("two things have the id", [](auto& f) { f["components"].push_back(f["components"][0]); });
    refused("\"pages\" is not a list", [](auto& f) { f["pages"] = "none"; });
    refused("a place is not two numbers", [](auto& f) { f["pages"][0]["lines"][0]["from"] = 5; });
    refused("too large", [](auto& f) { f["pages"][0]["lines"][0]["from"][0] = 1e300; });
    refused("\"to\" is missing", [](auto& f) { f["pages"][0]["lines"][0].erase("to"); });
    refused("no kind of pin", [](auto& f) { f["pages"][0]["labels"].back()["port"] = "sideways"; });
    refused("0 to 3", [](auto& f) { f["pages"][0]["symbols"][0]["turns"] = 4; });
    refused("block that is not there", [](auto& f) { f["blocks"].erase(0); });
    refused("an id cannot be read", [](auto& f) { f["nets"][0]["id"] = "?"; });
    refused("\"reference\" is not what it should be", [](auto& f) { f["components"][0]["reference"] = 5; });
}

// --- random edits --------------------------------------------------------------------------------------

namespace {

// The same answer by comparing everything with everything.
struct Slow {
    struct Thing {
        int page; // of one use of a block
        bool bus;
        Point a, b; // a line; a point when both are the same
        std::vector<int> also; // things it is joined with by name
        QString pin;
        bool counts = true;
    };
    const Sketch& sketch;
    std::vector<Thing> things;
    std::map<QString, int> named;
    std::map<QString, int> pins;
    std::vector<std::vector<int>> busNames; // by thing that names a bus
    std::vector<int> busThing;
    int pages = 0;

    std::set<QString> supplies;
    std::set<std::pair<QUuid, QString>> ports;

    explicit Slow(const Sketch& s) : sketch(s) {
        for (const Page& page : sketch.circuit.pages) {
            for (const auto& own : page.supplies) {
                supplies.insert(own.name);
            }
            for (const auto& l : page.labels) {
                for (const QString& signal : signalsOf(l.port && !page.block.isNull() ? l.text : QString())) {
                    ports.insert({page.block, signal});
                }
            }
        }
        add({}, {}, {});
    }

    int put(Thing thing) {
        things.push_back(std::move(thing));
        return static_cast<int>(things.size()) - 1;
    }
    int name(const QString& prefix, const QUuid& block, const QString& text) {
        return global(supplies.contains(text) && !ports.contains({block, text}) ? "=" + text : prefix + "/" + text);
    }
    // A label for its page alone, and all others of that name on the page: these are what joins it with other pages.
    int nameOn(int page, const QString& prefix, const QUuid& block, const QString& text, bool onPage) {
        const int wide = name(prefix, block, text), own = global(QString::number(page) + "|" + text);
        if (!onPage || (supplies.contains(text) && !ports.contains({block, text}))) {
            things[own].also.push_back(wide);
        }
        return onPage ? own : wide;
    }
    int global(const QString& key) {
        const auto it = named.find(key);
        return it != named.end() ? it->second : named[key] = put({-1, false, {}, {}, {}, {}, false});
    }
    void call(int page, Point at, const QString& text, const QString& prefix, const QUuid& block, auto&& named) {
        const int thing = put({page, isBus(text), at, at, {}, {}});
        if (!isBus(text)) {
            const int other = named(prefix, block, text);
            things[thing].also.push_back(other);
            return;
        }
        std::vector<int> all;
        for (const QString& signal : signalsOf(text)) {
            all.push_back(named(prefix, block, signal));
        }
        busThing.push_back(thing);
        busNames.push_back(all);
    }
    void add(const QString& prefix, const QUuid& block, const Path& path) {
        for (const Page& page : sketch.circuit.pages) {
            if (page.block != block) {
                continue;
            }
            const int at = pages++;
            for (const auto& l : page.lines) {
                put({at, l.bus, l.from, l.to, {}, {}});
            }
            for (const auto& j : page.junctions) {
                put({at, false, j.at, j.at, {}, {}, false});
                put({at, true, j.at, j.at, {}, {}, false});
            }
            for (const auto& s : page.symbols) {
                const Component& c = *component(sketch.circuit, s.part);
                for (const Pin& pin : kSymbols.pins(c.symbol, s.unit)) {
                    const Point place = s.pose.apply(pin.at);
                    const int thing = put({at, false, place, place, {}, prefix + c.reference + "." + pin.number, false});
                    const auto [it, isNew] = pins.try_emplace(things[thing].pin, thing);
                    if (!isNew) {
                        things[thing].also.push_back(it->second);
                    }
                }
            }
            for (const auto& l : page.labels) {
                call(at, l.at, l.text, prefix, block, [&](const QString& before, const QUuid& in, const QString& text) {
                    return nameOn(at, before, in, text, l.onPage && !(l.port && !in.isNull()));
                });
            }
            for (const auto& s : page.supplies) {
                const int thing = put({at, false, s.pose.at, s.pose.at, {}, {}});
                const int other = global("=" + s.name);
                things[thing].also.push_back(other);
            }
            for (const BlockUse& use : page.uses) {
                for (const auto& pin : use.pins) {
                    call(at, use.at + pin.at, pin.name, prefix + use.name + "/", use.block,
                         [&](const QString& before, const QUuid& in, const QString& text) { return name(before, in, text); });
                }
            }
            for (const BlockUse& use : page.uses) { // after all of this page
                Path inner = path;
                inner.append(use.id);
                add(prefix + use.name + "/", use.block, inner);
            }
        }
    }
    static bool on(const Thing& line, Point p) {
        const Point d = line.b - line.a, e = p - line.a;
        return d.x * e.y == d.y * e.x && std::min(line.a.x, line.b.x) <= p.x && p.x <= std::max(line.a.x, line.b.x) &&
               std::min(line.a.y, line.b.y) <= p.y && p.y <= std::max(line.a.y, line.b.y);
    }
    // By pin: the smallest thing it is joined with, and whether something is drawn there.
    std::vector<int> group() {
        const int n = static_cast<int>(things.size());
        std::vector<int> of(n);
        for (int i = 0; i < n; ++i) {
            of[i] = i;
        }
        const auto join = [&](int a, int b) {
            const int from = std::max(of[a], of[b]), to = std::min(of[a], of[b]);
            if (from != to) {
                std::ranges::replace(of, from, to);
            }
        };
        for (int i = 0; i < n; ++i) {
            for (int other : things[i].also) {
                join(i, other);
            }
            for (int k = i; k-- > 0;) {
                const Thing &a = things[i], &b = things[k];
                if (a.page < 0 || (b.page >= 0 && b.page != a.page)) {
                    break; // pages come one after the other, with names between them
                }
                if (b.page == a.page && a.bus == b.bus && of[i] != of[k] &&
                    (on(a, b.a) || on(a, b.b) || on(b, a.a) || on(b, a.b))) {
                    join(i, k);
                }
            }
        }
        for (std::size_t i = 0; i < busThing.size(); ++i) {
            // All against all, not all against the first: only the same when every name on a bus has as many signals.
            for (std::size_t k = 0; k < i; ++k) {
                if (of[busThing[i]] == of[busThing[k]]) {
                    for (std::size_t m = 0; m < std::min(busNames[i].size(), busNames[k].size()); ++m) {
                        join(busNames[i][m], busNames[k][m]);
                    }
                }
            }
        }
        return of;
    }
    std::set<std::set<QString>> nets(std::set<QString>& open) {
        const auto of = group();
        std::map<int, std::set<QString>> all;
        std::set<int> drawn;
        for (std::size_t i = 0; i < things.size(); ++i) {
            if (!things[i].pin.isEmpty()) {
                all[of[i]].insert(things[i].pin);
            } else if (things[i].counts && !things[i].bus) {
                drawn.insert(of[i]);
            }
        }
        std::set<std::set<QString>> out;
        for (const auto& [i, own] : all) {
            if (own.size() == 1 && !drawn.contains(i)) {
                open.insert(*own.begin());
            } else {
                out.insert(own);
            }
        }
        return out;
    }
};

// Changes one thing or a few, on pages so small that much of it meets.
class Editor {
public:
    explicit Editor(quint32 seed) : m_random(seed) {
        m_block = sketch.block("Inner");
        sketch.page("Inner", m_block);
        sketch.page("Page 2");
        for (int i = 0; i < 14; ++i) {
            const char* kinds[] = {"two", "quad", "chip"};
            m_parts << sketch.part(QString("P%1").arg(i), kinds[below(8) == 0 ? 2 : below(4) == 0], spot());
            sketch.now().symbols.last().pose.turns = below(4);
            sketch.circuit.pages[i % 3].symbols.append(sketch.now().symbols.takeLast());
        }
        for (int i = 0; i < 25; ++i) {
            edit();
        }
    }
    int below(int n) { return static_cast<int>(m_random.bounded(n)); }
    Point spot() { return on(below(15), below(15)); }
    void edit() {
        Page& page = sketch.circuit.pages[below(3)];
        const auto some = [&](auto& list, std::size_t most, auto make) {
            if (list.size() < static_cast<qsizetype>(most) && below(2)) {
                list.append(make());
            } else if (!list.isEmpty() && below(3) == 0) {
                list.removeAt(below(static_cast<int>(list.size())));
            } else if (!list.isEmpty()) {
                list[below(static_cast<int>(list.size()))] = make();
            }
        };
        const auto signal = [&](const char* letters) { return QString(QChar(letters[below(2)])) + QString::number(below(4)); };
        switch (below(12)) {
        case 0: case 1: case 2: case 3: some(page.lines, 14, [&] {
                Point a = spot(), b = spot();
                if (const int way = below(5); way > 0) { // level or upright, mostly
                    (way % 2 ? b.x : b.y) = way % 2 ? a.x : a.y;
                }
                return electrical::Line{QUuid::createUuid(), a, b, below(5) == 0};
            }); break;
        case 4: some(page.junctions, 3, [&] { return electrical::Junction{QUuid::createUuid(), spot()}; }); break;
        case 5: case 6: some(page.labels, 8, [&] {
                const bool bus = below(3) == 0;
                Label label{QUuid::createUuid(), spot(), bus ? (below(2) ? "A[0..3]" : "B[3..0]") : signal("AB"), 0,
                            !page.block.isNull() && below(2) == 0};
                label.onPage = below(3) == 0;
                return label;
            }); break;
        case 7: some(page.supplies, 3, [&] {
                return electrical::Supply{QUuid::createUuid(), below(4) ? "GND" : "A1", "supply", {spot()}};
            }); break;
        case 8: some(page.openMarks, 2, [&] { return electrical::OpenMark{QUuid::createUuid(), spot()}; }); break;
        case 9: case 10: if (!page.symbols.isEmpty()) {
                auto& s = page.symbols[below(static_cast<int>(page.symbols.size()))];
                s.pose = {spot(), below(4), below(2) == 0};
                if (below(6) == 0) {
                    s.unit = 1 + below(5) % (component(sketch.circuit, s.part)->symbol == "quad" ? 5 : 1);
                }
                if (below(8) == 0 && page.symbols.size() < 8) { // the same part once more
                    page.symbols.append({QUuid::createUuid(), s.part, s.unit, {spot()}});
                }
            } break;
        default: if (page.block.isNull()) {
                const int n = ++m_boxes;
                some(page.uses, 2, [&] {
                    return BlockUse{QUuid::createUuid(), m_block, QString("X%1").arg(n), spot(), on(4, 4),
                                    {{"A[0..3]", on(0, 0)}, {"B1", on(4, 0)}, {"A2", on(4, 4)}}};
                });
            }
        }
    }

    Sketch sketch;

private:
    QRandomGenerator m_random;
    QUuid m_block;
    QList<QUuid> m_parts;
    int m_boxes = 0;
};

} // namespace

// Ten thousand in all, in four parts that can run side by side.
class BoardCircuitEdits : public testing::TestWithParam<int> {};
INSTANTIATE_TEST_SUITE_P(Seeds, BoardCircuitEdits, testing::Range(0, 4));

TEST_P(BoardCircuitEdits, AgreeWithTheSlowWay) {
    int joined = 0, nets = 0, moved = 0;
    for (quint32 seed = 5 * GetParam() + 1; seed <= 5u * GetParam() + 5; ++seed) {
        Editor editor(seed);
        Sketch& s = editor.sketch;
        s.update();
        for (int i = 0; i < 500; ++i) {
            const auto before = s.circuit.nets;
            editor.edit();
            const auto now = s.update();
            const QString where = QString("seed %1, edit %2").arg(seed).arg(i);
            SCOPED_TRACE(where.toStdString());

            // The same pins together as by the slow way.
            std::set<std::set<QString>> found;
            std::set<QString> open, slowOpen;
            for (const Net& net : now.nets) {
                std::set<QString> own;
                for (const PinRef& pin : net.pins) {
                    own.insert(s.nameOf(pin));
                }
                ASSERT_EQ(qsizetype(own.size()), net.pins.size());
                if (!own.empty()) {
                    ASSERT_TRUE(found.insert(own).second);
                }
                joined += own.size() > 2;
                ++nets;
            }
            for (const OpenPin& pin : now.open) {
                open.insert(s.nameOf(pin.pin));
            }
            if (found != Slow(s).nets(slowOpen)) { // to look at
                std::ofstream("board-circuit-difference.json") << toJson(s.circuit).dump(1);
                FAIL() << "not what the slow way finds: see board-circuit-difference.json";
            }
            ASSERT_EQ(open, slowOpen);

            // The same as from nothing, apart from ids and numbers.
            Circuit fresh = s.circuit;
            fresh.nets.clear();
            const auto again = connect(fresh, kSymbols).nets;
            ASSERT_EQ(again.size(), now.nets.size());
            std::set<QUuid> ids;
            std::set<QString> names;
            for (const Net& net : now.nets) {
                const bool same = std::ranges::any_of(again, [&](const Net& o) {
                    return o.pins == net.pins && o.given == net.given && o.openMark == net.openMark && (!net.given || o.name == net.name);
                });
                ASSERT_TRUE(same) << net.name.toStdString();
                ids.insert(net.id);
                names.insert(net.name);
            }
            ASSERT_EQ(qsizetype(ids.size()), now.nets.size());
            ASSERT_EQ(qsizetype(names.size()), now.nets.size());

            // A net that has pins of one net only, which has no pins elsewhere, is that net.
            QHash<PinRef, QUuid> was, is;
            for (const Net& net : before) {
                for (const PinRef& pin : net.pins) {
                    was.insert(pin, net.id);
                }
            }
            std::map<QUuid, std::set<QUuid>> to;
            for (const Net& net : now.nets) {
                for (const PinRef& pin : net.pins) {
                    if (was.contains(pin)) {
                        to[was[pin]].insert(net.id);
                    }
                }
            }
            for (const Net& net : now.nets) {
                std::set<QUuid> from;
                for (const PinRef& pin : net.pins) {
                    if (was.contains(pin)) {
                        from.insert(was[pin]);
                    }
                }
                if (from.size() == 1 && to[*from.begin()].size() == 1) {
                    ASSERT_EQ(net.id, *from.begin());
                    const auto old = std::ranges::find(before, net.id, &Net::id);
                    if (!old->given && !net.given) {
                        ASSERT_EQ(old->name, net.name);
                    }
                }
                moved += from.size() > 1;
            }
            for (auto it = now.replaced.cbegin(); it != now.replaced.cend(); ++it) {
                ASSERT_FALSE(ids.contains(it.key()));
                ASSERT_TRUE(it->isNull() || ids.contains(*it));
            }
        }
    }
    EXPECT_GT(joined, 2'000); // that there was something to find
    EXPECT_GT(moved, 20);
    EXPECT_GT(nets, 10'000);
}

TEST(BoardCircuit, ALargeCircuit) {
    Circuit circuit = bench::circuitOf(2000);
    EXPECT_EQ(circuit.components.size(), 2002);
    const auto first = connect(circuit, kSymbols);
    EXPECT_TRUE(first.findings.isEmpty()) << first.findings.first().text.toStdString();
    circuit.nets = first.nets;
    circuit.pages[0].lines.removeFirst();
    const auto second = connect(circuit, kSymbols);
    EXPECT_NEAR(double(second.nets.size()), double(first.nets.size()), 1.0);
    int shared = 0;
    for (const Net& net : second.nets) {
        const auto old = std::ranges::find(circuit.nets, net.id, &Net::id);
        shared += old != circuit.nets.cend() && old->pins.constData() == net.pins.constData();
    }
    EXPECT_GE(shared, second.nets.size() - 2); // an undo step holds what has changed, not the whole
}
