// Names of nets on the pages: which join, which win, what moves with its wire, buses, and another name everywhere at once.

#include "bench/Fonts.h"
#include "bench/NetFixture.h"
#include "board/BoardDocument.h"
#include "board/PageLook.h"
#include "board/Supplies.h"
#include "core/Settings.h"
#include "drawing/Output.h"
#include "electrical/BusName.h"
#include "electrical/LineIndex.h"

#include <QFile>
#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <numeric>
#include <random>
#include <set>

using namespace bl;
using namespace bl::board;
using bench::NetPage;
using bench::on;
using electrical::isBus;
using electrical::LineIndex;
using electrical::signalsOf;

namespace {

using Nets = std::set<std::set<QString>>;

QString nameOf(const Design& d, const PinRef& pin) { return component(d.circuit, pin.component)->reference + "." + pin.number; }

// "GND: R1.1 R2.2", the names nobody gave as "-". Worked out anew.
std::string listOf(Design d) {
    settle(d);
    QStringList out;
    for (const Net& net : d.circuit.nets) {
        QStringList pins;
        for (const PinRef& pin : net.pins) {
            pins << nameOf(d, pin);
        }
        pins.sort();
        out << ((net.given ? net.name : "-") + ": " + pins.join(' ')).trimmed();
    }
    out.sort();
    return out.join(" | ").toStdString();
}
const Net* netOf(const Design& d, const QString& pin) {
    for (const Net& net : d.circuit.nets) {
        for (const PinRef& p : net.pins) {
            if (nameOf(d, p) == pin) {
                return &net;
            }
        }
    }
    return nullptr;
}
std::string textsOf(const QList<Finding>& findings) {
    QStringList all;
    for (const Finding& f : findings) {
        all << f.text;
    }
    all.sort();
    return all.join(" | ").toStdString();
}

// Which pins are together, by comparing everything with everything until nothing changes. For designs without blocks.
struct Slow {
    struct Thing {
        int page = -1;
        bool bus = false;
        Point a, b;
        QString pin, name; // a name for all pages, or for its own
        bool wide = false;
    };
    std::vector<Thing> things;
    std::vector<int> of;
    std::vector<std::pair<int, std::vector<int>>> buses; // the thing on the bus, and its signals

    int put(Thing t) {
        things.push_back(std::move(t));
        return static_cast<int>(things.size()) - 1;
    }
    explicit Slow(const Design& d) {
        const auto pinsOf = pinsIn(d);
        for (int p = 0; p < d.circuit.pages.size(); ++p) {
            const Page& page = d.circuit.pages[p];
            for (const auto& l : page.lines) {
                put({p, l.bus, l.from, l.to});
            }
            for (const auto& j : page.junctions) {
                put({p, false, j.at, j.at});
                put({p, true, j.at, j.at});
            }
            for (const auto& s : page.symbols) {
                for (const auto& pin : pinsOf(s)) {
                    put({p, false, s.pose.apply(pin.at), s.pose.apply(pin.at), component(d.circuit, s.part)->reference + "." + pin.number});
                }
            }
            for (const auto& s : page.supplies) {
                put({p, false, s.pose.at, s.pose.at, {}, s.name, true});
            }
            for (const auto& l : page.labels) {
                if (!isBus(l.text)) {
                    put({p, false, l.at, l.at, {}, l.text, !l.onPage});
                    continue;
                }
                std::vector<int> own;
                for (const QString& signal : signalsOf(l.text)) {
                    own.push_back(put({p, false, {-1 - int(things.size()), -7}, {-1 - int(things.size()), -7}, {}, signal, !l.onPage}));
                }
                buses.push_back({put({p, true, l.at, l.at}), own});
            }
        }
        of.resize(things.size());
        std::iota(of.begin(), of.end(), 0);
        for (bool again = true; again;) {
            again = false;
            const auto join = [&](int i, int k) {
                if (of[i] != of[k]) {
                    std::ranges::replace(of, std::max(of[i], of[k]), std::min(of[i], of[k]));
                    again = true;
                }
            };
            for (int i = 0; i < int(things.size()); ++i) {
                for (int k = 0; k < i; ++k) {
                    const Thing &x = things[i], &y = things[k];
                    const bool named = !x.name.isEmpty() && x.name == y.name && (x.page == y.page || (x.wide && y.wide) || isSupply(d, x.name));
                    if (named || (x.page == y.page && x.bus == y.bus && meet(x, y))) {
                        join(i, k);
                    }
                }
            }
            for (const auto& [a, first] : buses) {
                for (const auto& [b, second] : buses) {
                    for (std::size_t n = 0; of[a] == of[b] && n < std::min(first.size(), second.size()); ++n) {
                        join(first[n], second[n]);
                    }
                }
            }
        }
    }
    static bool isSupply(const Design& d, const QString& name) {
        return std::ranges::any_of(d.circuit.pages, [&](const Page& p) {
            return std::ranges::any_of(p.supplies, [&](const auto& s) { return s.name == name; });
        });
    }
    static bool holds(const Thing& t, Point p) { return LineIndex::on({{}, t.a, t.b}, p); }
    static bool meet(const Thing& x, const Thing& y) { return holds(x, y.a) || holds(x, y.b) || holds(y, x.a) || holds(y, x.b); }

    Nets nets() const { // of two pins and more
        std::map<int, std::set<QString>> all;
        for (std::size_t i = 0; i < things.size(); ++i) {
            if (!things[i].pin.isEmpty()) {
                all[of[i]].insert(things[i].pin);
            }
        }
        Nets out;
        for (const auto& [i, own] : all) {
            if (own.size() > 1) {
                out.insert(own);
            }
        }
        return out;
    }
    std::set<QString> called(const QString& name, int page) const { // the pins with a name that stands on this page
        std::set<QString> out;
        for (std::size_t i = 0; i < things.size(); ++i) {
            for (std::size_t k = 0; k < things.size() && things[i].name == name && things[i].page == page; ++k) {
                if (of[i] == of[k] && !things[k].pin.isEmpty()) {
                    out.insert(things[k].pin);
                }
            }
        }
        return out;
    }
};

Nets netsOf(const Design& d) {
    Nets out;
    for (const Net& net : d.circuit.nets) {
        std::set<QString> own;
        for (const PinRef& pin : net.pins) {
            own.insert(nameOf(d, pin));
        }
        if (own.size() > 1) {
            out.insert(own);
        }
    }
    return out;
}

// Two resistors with a wire from R1.2 at (12, 10) to R2.1 at (28, 10): pins at 8, 12, 28 and 32.
NetPage pair() {
    NetPage p;
    p.part("resistor", "R1", on(10, 10));
    p.part("resistor", "R2", on(30, 10));
    p.wire({p.pin("R1.2"), p.pin("R2.1")});
    settle(p.design);
    return p;
}

void golden(const char* name, const QByteArray& made) {
    QFile file(QStringLiteral(BL_GOLDEN "/") + QLatin1String(name));
    if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
        ASSERT_TRUE(file.open(QIODevice::WriteOnly));
        file.write(made);
        return;
    }
    ASSERT_TRUE(file.open(QIODevice::ReadOnly));
    EXPECT_TRUE(file.readAll().replace("\r", "") == made) << name << " has changed: look at it, then set BL_UPDATE_GOLDEN";
}

} // namespace

// --- how names are written ---------------------------------------------------------------------------------

TEST(ElectricalBusNames, StandForTheirSignals) {
    const auto all = [](const char* name) { return signalsOf(name).join(' ').toStdString(); };
    EXPECT_EQ(all("I2C{SDA SCL}"), "I2C.SDA I2C.SCL");
    EXPECT_EQ(all("I2C{SDA, SCL}"), "I2C.SDA I2C.SCL");
    EXPECT_EQ(all("{SDA SCL}"), "SDA SCL");
    EXPECT_EQ(all("MEM{A[0..1] D[1..0] WE},CS"), "MEM.A0 MEM.A1 MEM.D1 MEM.D0 MEM.WE CS");
    EXPECT_TRUE(isBus("X{A}")); // of one signal, X.A
    for (const char* plain : {"X{}", "X{A", "X}A{", "X{A{B}}", "{A}B", "D[3]", "X.A"}) {
        EXPECT_EQ(all(plain), plain);
        EXPECT_FALSE(isBus(plain)) << plain;
    }
    using electrical::faultOf;
    for (const char* good : {"RESET", "D[0..7]", "D[7..0]_N", "I2C{SDA SCL}", "+3V3", "R/W", "a b"}) {
        EXPECT_TRUE(faultOf(good).isEmpty()) << good;
    }
    EXPECT_EQ(faultOf("D[0-7]").toStdString(), "D[0-7] is the name of one net. A bus is written D[0..7], D[7..0] or I2C{SDA SCL}.");
    EXPECT_EQ(faultOf("A,B,A").toStdString(), "A is in A,B,A twice.");
    EXPECT_EQ(faultOf("A[0..1023],B").toStdString(), "A bus has at most 1024 signals: the rest of A[0..1023],B is left out.");
    using electrical::withStem;
    EXPECT_EQ(withStem("D[7..0]_N", "Q"), "Q[7..0]_N");
    EXPECT_EQ(withStem("I2C{SDA SCL}", "BUS"), "BUS{SDA SCL}");
    EXPECT_EQ(withStem("A,B", "Q"), "");
}

TEST(ElectricalBusNames, ComeBackFromTheirSignals) {
    using electrical::busNameFor;
    EXPECT_EQ(busNameFor({"D0", "D1", "D2"}), "D[0..2]");
    EXPECT_EQ(busNameFor({"D2_N", "D1_N"}), "D[2..1]_N");
    EXPECT_EQ(busNameFor({"I2C.SDA", "I2C.SCL"}), "I2C{SDA SCL}");
    EXPECT_EQ(busNameFor({"D0", "D1", "X", "D3", "D4"}), "D[0..1],X,D[3..4]");
    EXPECT_EQ(busNameFor({"M.A0", "M.A1", "M.WE", "CS"}), "M{A[0..1] WE},CS");
    std::mt19937 random(161);
    const char* const stems[] = {"D", "A", "M.", "M.D", "X.Y", "CS", "D07", ""};
    for (int i = 0; i < 5000; ++i) {
        QStringList names;
        for (int n = 1 + int(random() % 9); n > 0; --n) {
            QString name = stems[random() % 8];
            if (!names.isEmpty() && random() % 2) { // the next one
                name = names.last();
                while (!name.isEmpty() && name.back().isDigit()) {
                    name.chop(1);
                }
            }
            name += QString::number(random() % 12) + (random() % 6 ? "" : "_N");
            names << name;
        }
        ASSERT_EQ(signalsOf(busNameFor(names)), names) << busNameFor(names).toStdString();
        ASSERT_TRUE(isBus(busNameFor(names))) << busNameFor(names).toStdString();
    }
}

// --- which names join ----------------------------------------------------------------------------------------

namespace {
// Each resistor has the name on its pin 1.
struct Named {
    NetPage p;
    int count = 0;
    Point pin() { return on(10, 10 * count); }
    QUuid part() {
        ++count;
        return p.part("resistor", QString("R%1").arg(count), pin() + on(2, 0));
    }
    void label(const QString& text, bool onPage) {
        part();
        p.label(text, pin(), onPage);
    }
    void supply(const QString& name) {
        part();
        p.supply(name, pin());
    }
    std::string list() { return listOf(p.design); }
};
} // namespace

TEST(BoardNetNames, LabelsForAllPagesJoinEverywhere) {
    Named n;
    n.label("CLK", false);
    n.label("CLK", false);
    n.p.next("Page 2");
    n.label("CLK", false);
    n.label("clk", false); // another name
    EXPECT_EQ(n.list(), "CLK: R1.1 R2.1 R3.1 | clk: R4.1");
}

TEST(BoardNetNames, LabelsForOnePageStayOnIt) {
    Named n;
    n.label("CLK", true);
    n.label("CLK", true);
    n.p.next("Page 2");
    n.label("CLK", true);
    EXPECT_EQ(n.list(), "Page 1/CLK: R1.1 R2.1 | Page 2/CLK: R3.1");
    n.p.design.circuit.pages[1].name = "Page 1"; // two pages with one name
    EXPECT_EQ(n.list(), "Page 1 (1)/CLK: R1.1 R2.1 | Page 1 (2)/CLK: R3.1");
}

TEST(BoardNetNames, OnOnePageBothKindsAreTheSameNet) {
    Named n;
    n.label("CLK", true);
    n.label("CLK", false);
    n.p.next("Page 2");
    n.label("CLK", true);
    n.p.next("Page 3");
    n.label("CLK", false);
    EXPECT_EQ(n.list(), "CLK: R1.1 R2.1 R4.1 | Page 2/CLK: R3.1");
}

TEST(BoardNetNames, ASupplysNameIsTheSupply) {
    Named n;
    n.label("+5V", true);
    n.label("GND", false);
    n.p.next("Page 2");
    n.supply("+5V");
    n.supply("GND");
    EXPECT_EQ(n.list(), "+5V: R1.1 R3.1 | GND: R2.1 R4.1");
}

TEST(BoardNetNames, BlocksHaveNamesOfTheirOwn) {
    Named n;
    auto& circuit = n.p.design.circuit;
    n.label("CLK", false);
    n.supply("GND");
    circuit.blocks.append({QUuid::createUuid(), "Filter"});
    const QUuid block = circuit.blocks.first().id;
    for (int i = 0; i < 2; ++i) {
        n.p.page().uses.append({QUuid::createUuid(), block, i ? "Right" : "Left", on(40, 10 + 20 * i), on(10, 10), {{"OUT", on(0, 5)}}});
        n.p.label(i ? "R" : "L", on(40, 15 + 20 * i));
    }
    n.p.next("Filter");
    n.p.page().block = block;
    n.label("CLK", false); // the block's own
    n.label("OUT", false);
    n.p.page().labels.last().port = true;
    n.label("GND", true);
    n.p.next("Filter 2");
    n.p.page().block = block;
    n.label("CLK", false);
    n.label("OUT", false); // the port's name on another page of the block
    n.label("OUT", true);
    EXPECT_EQ(n.list(), "CLK: R1.1 | GND: R2.1 R5.1 R5.1 | L: R4.1 R7.1 R8.1 | Left/CLK: R3.1 R6.1 | "
                        "R: R4.1 R7.1 R8.1 | Right/CLK: R3.1 R6.1");
    n.p.page().labels[1].text = "X"; // without it the one for the page alone is another
    EXPECT_NE(n.list().find("Left/Filter 2/OUT: R8.1"), std::string::npos) << n.list();
}

TEST(BoardNetNames, BusesOfBothKinds) {
    Named n;
    n.p.bus({on(20, 2), on(20, 30)});
    n.p.label("D[0..3]", on(20, 5), true);
    n.label("D1", true);
    n.label("D1", false);
    n.p.next("Page 2");
    n.label("D1", true);
    n.label("D2", false);
    n.p.bus({on(20, 2), on(20, 30)});
    n.p.label("D[0..3]", on(20, 5), false);
    EXPECT_EQ(n.list(), "D1: R1.1 R2.1 R3.1 | D2: R4.1");
    n.p.page().labels.last().onPage = true;
    n.p.page().labels[1].onPage = true;
    EXPECT_EQ(n.list(), "D1: R1.1 R2.1 | Page 2/D1: R3.1 | Page 2/D2: R4.1");
}

TEST(BoardNetNames, NoTwoNetsHaveOneName) {
    Named n;
    n.label("CLK", true);
    n.label("Page 1/CLK", false);
    EXPECT_EQ(n.list(), "Page 1/CLK (2): R2.1 | Page 1/CLK: R1.1");
}

// --- what is wrong with them ----------------------------------------------------------------------------------

TEST(BoardNetNames, TwoNamesSayWhichWins) {
    NetPage p = pair();
    p.label("SDA", on(15, 10));
    p.label("DATA", on(20, 10));
    auto drawn = settle(p.design);
    EXPECT_EQ(netOf(p.design, "R1.2")->name, "DATA");
    ASSERT_EQ(drawn.findings.size(), 1);
    EXPECT_EQ(drawn.findings.first().item, p.page().labels[0].id);
    EXPECT_EQ(drawn.findings.first().text.toStdString(), "One net has two names, DATA and SDA. It is called DATA");
    p.page().labels[1].onPage = true; // one for all pages comes first
    drawn = settle(p.design);
    EXPECT_EQ(netOf(p.design, "R1.2")->name, "SDA");
    EXPECT_EQ(textsOf(drawn.findings), "One net has two names, SDA and DATA. It is called SDA");
    p.supply("VCC", on(12, 10));
    drawn = settle(p.design);
    EXPECT_EQ(netOf(p.design, "R1.2")->name, "VCC");
    EXPECT_EQ(textsOf(drawn.findings), "One net has two names, VCC and DATA. It is called VCC | "
                                       "One net has two names, VCC and SDA. It is called VCC");
    p.page().labels.clear();
    p.supply("+5V", on(28, 10));
    EXPECT_EQ(textsOf(settle(p.design).findings), "The supplies +5V and VCC are connected. The net is called +5V");
    p.page().supplies.clear();
    p.label("DATA", on(15, 10), true); // the same name twice is one name
    p.label("DATA", on(20, 10));
    EXPECT_EQ(textsOf(settle(p.design).findings), "");
}

TEST(BoardNetNames, MarksOnConnectedPinsAreFound) {
    NetPage p = pair();
    p.mark(p.pin("R1.1"));
    EXPECT_EQ(textsOf(settle(p.design).findings), "");
    p.mark(p.pin("R1.2"));
    p.mark(on(20, 20));
    auto drawn = settle(p.design);
    EXPECT_EQ(textsOf(drawn.findings), "A \"not connected\" mark stands on no pin | "
                                       "Pin 2 of R1 is marked as not connected, and is connected to a wire");
    p.label("OUT", on(20, 10));
    p.page().openMarks.removeLast();
    EXPECT_EQ(textsOf(settle(p.design).findings), "Pin 2 of R1 is marked as not connected, and is connected to OUT");
    p.page().openMarks.clear();
    p.mark(p.pin("R1.1"));
    p.label("IN", p.pin("R1.1")); // a name alone connects it too
    EXPECT_EQ(textsOf(settle(p.design).findings), "Pin 1 of R1 is marked as not connected, and is connected to IN");
}

TEST(BoardNetNames, WiresOnBusesNeedAName) {
    NetPage p;
    p.part("resistor", "R1", on(10, 10));
    p.bus({on(20, 2), on(20, 20)});
    EXPECT_EQ(textsOf(settle(p.design).findings), "A bus has no name, so it stands for no signals");
    p.label("D[0..3]", on(20, 20));
    p.wire({p.pin("R1.2"), on(19, 10)});
    p.page().lines.append({QUuid::createUuid(), on(19, 10), on(20, 11)});
    EXPECT_EQ(textsOf(settle(p.design).findings), "A wire ends on a bus and has the name of none of its signals, so it is not connected to it");
    p.label("D7", on(15, 10));
    EXPECT_EQ(settle(p.design).findings.size(), 1);
    p.page().labels.last().text = "D2";
    EXPECT_EQ(textsOf(settle(p.design).findings), "");
    p.label("Q[0..3]", on(20, 5));
    EXPECT_EQ(textsOf(settle(p.design).findings), "One net has two names, D2 and Q2. It is called D2"); // the only one in use
    p.part("resistor", "R2", on(10, 14));
    p.wire({p.pin("R2.2"), on(19, 14)});
    p.page().lines.append({QUuid::createUuid(), on(19, 14), on(20, 15)});
    p.label("D1", on(15, 14));
    EXPECT_EQ(textsOf(settle(p.design).findings), "One bus has two names, D[0..3] and Q[0..3]. Its nets are called as in D[0..3]");
}

// --- names and the wires they are on ----------------------------------------------------------------------------

TEST(BoardNetNames, LabelsGoWithTheirWire) {
    NetPage p = pair();
    const QUuid middle = p.label("SDA", on(20, 10));
    settle(p.design);
    const QUuid wire = p.page().lines.first().id;
    electrical::Stretched how;
    // The wire is dragged sideways: the name comes along, and the wire stays in one piece.
    ASSERT_TRUE(moveWired(p.design, p.id(), {wire}, {on(0, 4)}, how, on(16, 10))) << how.problem.toStdString();
    EXPECT_EQ(p.page().labels.first().at, on(20, 14));
    EXPECT_EQ(p.page().lines.size(), 3);
    EXPECT_EQ(listOf(p.design), "SDA: R1.2 R2.1");
    // The part is moved: the name stays where it is as long as the wire runs there.
    ASSERT_TRUE(moveWired(p.design, p.id(), {p.page().symbols[0].id}, {on(1, 0)}, how));
    EXPECT_EQ(p.page().labels.first().at, on(20, 14));
    // One right on a pin goes with it.
    const QUuid own = p.label("IN", p.pin("R1.1"));
    ASSERT_TRUE(moveWired(p.design, p.id(), {p.page().symbols[0].id}, {on(-2, 3)}, how));
    EXPECT_EQ(p.page().labels.last().at, p.pin("R1.1"));
    EXPECT_EQ(listOf(p.design), "IN: R1.1 | SDA: R1.2 R2.1");
    // So does the wire that ends in the air under it.
    p.wire({p.pin("R2.2"), p.pin("R2.2") + on(5, 0)});
    p.label("OUT", p.pin("R2.2") + on(5, 0));
    ASSERT_TRUE(moveWired(p.design, p.id(), {p.page().symbols[1].id}, {on(1, 6)}, how));
    EXPECT_EQ(p.page().labels.last().at, p.pin("R2.2") + on(5, 0));
    EXPECT_NE(middle, own);
}

TEST(BoardNetNames, ALabelIsDraggedOffItsWire) {
    BoardDocument doc("Names", pair().design);
    const QUuid page = doc.circuit().pages[0].id;
    QUuid label;
    ASSERT_TRUE(doc.transact("Label", [&](Design& d) { return !(label = addLabel(d, page, on(20, 10), "SDA")).isNull(); }));
    const auto lines = doc.circuit().pages[0].lines;
    const QUuid net = doc.circuit().nets.first().id;
    EXPECT_EQ(doc.circuit().nets.first().name, "SDA");
    const auto drag = [&](Point by) {
        return doc.transact("Move", [&](Design& d) {
            electrical::Stretched how;
            return moveWired(d, page, {label}, {by}, how);
        });
    };
    ASSERT_TRUE(drag(on(0, 3)));
    EXPECT_EQ(doc.circuit().pages[0].lines, lines); // the wire stays as it was
    EXPECT_EQ(netOf(doc.design(), "R1.2")->id, net);
    EXPECT_FALSE(netOf(doc.design(), "R1.2")->given);
    ASSERT_TRUE(drag(on(4, -3))); // and back to another place on it
    EXPECT_EQ(doc.circuit().nets.first().name, "SDA");
    doc.undo();
    doc.undo();
    EXPECT_EQ(doc.circuit().nets.first().name, "SDA");
    EXPECT_EQ(doc.circuit().nets.first().id, net);
    EXPECT_EQ(doc.circuit().pages[0].labels.first().at, on(20, 10));
    doc.undo();
    EXPECT_TRUE(doc.circuit().pages[0].labels.isEmpty());
}

// The name of a new wire stands where it joins nothing else, whether the page has the wire already or not.
TEST(BoardNetNames, ANameNeverStandsOnACrossing) {
    const std::vector<Point> path{on(10, 10), on(30, 10)};
    for (const bool drawn : {false, true}) {
        NetPage p;
        if (drawn) {
            p.wire(path);
        }
        const Point alone = spotFor(p.page(), path, "SDA", false);
        EXPECT_EQ(alone.y, on(0, 10).y);
        p.wire({{alone.x, on(0, 5).y}, {alone.x, on(0, 15).y}}); // just there
        const Point beside = spotFor(p.page(), path, "SDA", false);
        EXPECT_NE(beside, alone);
        for (int x = 11; x < 30; ++x) { // everywhere but at its ends
            p.page().lines.append({QUuid::createUuid(), on(x, 5), on(x, 15)});
        }
        const Point end = spotFor(p.page(), path, "SDA", false);
        EXPECT_TRUE(end == path.front() || end == path.back());
    }
    // Nor under what ends just above the wire.
    NetPage p;
    const Point alone = spotFor(p.page(), path, "SDA", false);
    p.bus({{alone.x, on(0, 11).y}, {alone.x, on(0, 20).y}});
    EXPECT_NE(spotFor(p.page(), path, "SDA", false), alone);
}

TEST(BoardNetNames, EffectsAreSaidBeforehand) {
    NetPage p = pair();
    p.part("resistor", "R3", on(10, 20));
    p.part("resistor", "R4", on(30, 20));
    p.wire({p.pin("R3.2"), p.pin("R4.1")});
    p.label("SDA", on(20, 10));
    settle(p.design);
    const auto put = [&](const char* text, bool onPage = false) {
        return tried(p.design, [&](Design& d) { return !addLabel(d, d.circuit.pages[0].id, on(20, 20), text, onPage).isNull(); });
    };
    EXPECT_TRUE(put("SCL").effect.empty());
    const Trial joins = put("SDA");
    EXPECT_EQ(joins.effect.text().toStdString(), "Joins N2 and SDA.");
    EXPECT_FALSE(joins.effect.joinsNames); // one of them had no name
    EXPECT_EQ(put("SDA", true).effect.joined.size(), 1);
    p.label("SCL", on(15, 20));
    settle(p.design);
    EXPECT_TRUE(put("SDA").effect.joinsNames);
    // Taking one away parts them again.
    p.label("SDA", on(20, 20));
    settle(p.design);
    const Trial parts = tried(p.design, [&](Design& d) { return erase(d, d.circuit.pages[0].id, {d.circuit.pages[0].labels.last().id}); });
    EXPECT_EQ(parts.effect.text().toStdString(), "SCL falls apart into SCL and SDA.");
    const Trial cut = tried(p.design, [&](Design& d) {
        d.circuit.pages[0].lines.removeFirst();
        d.circuit.pages[0].labels.clear();
        return true;
    });
    EXPECT_EQ(cut.effect.parted.size(), 1);
    EXPECT_TRUE(cut.effect.parted.first().open);
}

// --- the supplies to place ---------------------------------------------------------------------------------------

TEST(BoardSupplies, YourOwnListAndSymbols) {
    const QTemporaryDir dir;
    Settings settings;
    Libraries libraries(settings, dir.filePath("Mine"));
    EXPECT_EQ(suppliesOf(settings), usualSupplies());
    for (const SupplyKind& kind : usualSupplies()) {
        const auto symbol = supplySymbol({}, symbolFolders(libraries), kind.symbol);
        ASSERT_TRUE(symbol) << kind.symbol.toStdString();
        EXPECT_TRUE(symbol->supply);
        EXPECT_EQ(isGround(kind.name, kind.symbol), kind.symbol.startsWith("ground"));
    }
    // One that was drawn in the symbol editor is offered once it is saved, and is no more once it is something else.
    electrical::Symbol own = *supplySymbol({}, {}, "supply");
    own.name = "rail-high";
    EXPECT_FALSE(supplySymbol({}, symbolFolders(libraries), own.name));
    libraries.save(own);
    ASSERT_TRUE(supplySymbol({}, symbolFolders(libraries), own.name));
    keepSupplies(settings, {{"+48V", own.name}, {" GND ", "ground"}});
    EXPECT_EQ(suppliesOf(settings), (QList<SupplyKind>{{"+48V", own.name}, {"GND", "ground"}}));
    // What stands on the pages of a design is offered with it, and a design that has the symbol needs no library.
    NetPage p;
    p.supply("+9V", on(10, 10));
    addSupply(p.design, p.id(), {on(20, 10)}, "+48V", own);
    EXPECT_EQ(suppliesFor(p.design, settings), (QList<SupplyKind>{{"+48V", own.name}, {"GND", "ground"}, {"+9V", "supply"}}));
    EXPECT_TRUE(supplySymbol(p.design, {}, own.name));
    own.supply = false;
    libraries.save(own);
    EXPECT_FALSE(supplySymbol({}, symbolFolders(libraries), own.name));
    // What is no name is refused, and the list stays.
    for (const char* wrong : {"", " ", "D[0..7]", "A,B"}) {
        EXPECT_THROW(keepSupplies(settings, {{wrong, "supply"}}), std::runtime_error) << wrong;
    }
    EXPECT_EQ(suppliesOf(settings).size(), 2);
    keepSupplies(settings, usualSupplies());
    EXPECT_FALSE(settings.contains("board.supplies"));
}

// --- another name -----------------------------------------------------------------------------------------------

TEST(BoardRename, EverywhereAtOnceAndTheNetStaysTheSame) {
    NetPage p = pair();
    p.label("SDA", on(20, 10));
    p.bus({on(40, 2), on(40, 20)});
    p.label("SDA,SCL", on(40, 5));
    p.next("Page 2");
    p.part("resistor", "R3", on(10, 10));
    p.label("SDA", p.pin("R3.1"));
    p.label("SCL", p.pin("R3.2"));
    settle(p.design);
    const QUuid net = netOf(p.design, "R1.2")->id;
    p.design.layout.tracks.put(Track{.id = QUuid::createUuid(), .net = net, .layer = {}, .to = {5'000'000, 0}});
    p.design.circuit.classes.list.append(ClassPattern{"bus", {"SD*"}});
    BoardDocument doc("Rename", p.design);
    const Design before = doc.design();
    ASSERT_EQ(before.circuit.classes.of(*netOf(before, "R1.2")), "bus");

    Design trial = before; // the preview: nothing is changed by it
    const Renaming plan = renameNet(trial, net, "DATA");
    EXPECT_EQ(plan.problem, "");
    ASSERT_EQ(plan.places.size(), 3);
    EXPECT_EQ(plan.places[0].now, "DATA");
    EXPECT_EQ(plan.places[1].kind, NetPlace::Kind::Bus);
    EXPECT_EQ(plan.places[1].now, "DATA,SCL");
    EXPECT_EQ(plan.places[2].page, before.circuit.pages[1].id);
    EXPECT_TRUE(plan.effect.empty());
    EXPECT_EQ(plan.notes.join(' ').toStdString(), "DATA stays in the class bus, which it had by its name.");
    EXPECT_TRUE(sameInput(doc.design(), before));

    ASSERT_TRUE(doc.transact("Rename Net", [&](Design& d) { return renameNet(d, net, "DATA").problem.isEmpty(); }));
    const Net now = *netOf(doc.design(), "R1.2");
    EXPECT_EQ(now.id, net);
    EXPECT_EQ(now.name, "DATA");
    EXPECT_EQ(netOf(doc.design(), "R3.1")->id, net);
    EXPECT_EQ(doc.circuit().classes.of(now), "bus");
    EXPECT_EQ(doc.design().layout.tracks, before.layout.tracks);
    EXPECT_EQ(doc.design().layout.placements, before.layout.placements);
    EXPECT_EQ(netsOf(doc.design()), netsOf(before));
    doc.undo();
    EXPECT_TRUE(sameInput(doc.design(), before));
    EXPECT_EQ(doc.circuit().nets, before.circuit.nets);
}

TEST(BoardRename, OneOfTwoNames) {
    NetPage p = pair();
    p.label("SDA", on(20, 10));
    p.label("DATA", on(22, 10));
    settle(p.design);
    const QUuid net = netOf(p.design, "R1.2")->id;
    ASSERT_EQ(netOf(p.design, "R1.2")->name, "DATA"); // the first in the alphabet
    Design other = p.design;
    const Renaming done = renameNet(other, net, "TX", "SDA");
    ASSERT_EQ(done.places.size(), 1);
    EXPECT_EQ(done.places[0].was, "SDA");
    EXPECT_EQ(netOf(other, "R1.2")->name, "DATA");
    EXPECT_EQ(netOf(other, "R1.2")->id, net);
    EXPECT_EQ(textsOf(settle(other).findings), "One net has two names, DATA and TX. It is called DATA");
    // To the name it has already: then it has just one.
    other = p.design;
    EXPECT_EQ(renameNet(other, net, "DATA", "SDA").places.size(), 1);
    EXPECT_TRUE(settle(other).findings.isEmpty());
    // The one that it is called by, given by name.
    other = p.design;
    EXPECT_EQ(renameNet(other, net, "AB", "DATA").places.size(), 1);
    EXPECT_EQ(netOf(other, "R1.2")->name, "AB");
}

TEST(BoardRename, TheModelOfTheBenchmark) { // board.rename-net
    const bench::RenameTrial trial(210);
    Design next = trial.before;
    const Renaming done = trial.run(next);
    EXPECT_TRUE(trial.right(done, next)) << done.effect.text().toStdString() << done.places.size() << " of " << trial.written;
    next.circuit.nets.first().pins.removeLast();
    EXPECT_FALSE(trial.right(done, next));
}

TEST(BoardRename, WhatIsRefusedAndWhatJoins) {
    NetPage p = pair();
    p.part("resistor", "R3", on(10, 20));
    p.label("SDA", on(20, 10));
    p.label("SCL", p.pin("R3.1"));
    settle(p.design);
    const Design before = p.design;
    const QUuid net = netOf(before, "R1.2")->id;
    const auto to = [&](const QString& name) {
        p.design = before;
        return renameNet(p.design, net, name);
    };
    EXPECT_EQ(to(" ").problem, "A net needs a name.");
    EXPECT_EQ(to("D[0..7]").problem, "D[0..7] is the name of a bus, and this is one net.");
    EXPECT_FALSE(to("D[0-7]").problem.isEmpty());
    EXPECT_TRUE(sameInput(p.design, before));
    EXPECT_TRUE(to("SDA").places.isEmpty()); // it is called so
    const Renaming joins = to("SCL");
    EXPECT_EQ(joins.effect.text().toStdString(), "Joins SCL and SDA.");
    EXPECT_TRUE(joins.effect.joinsNames);
    EXPECT_EQ(listOf(p.design), "SCL: R1.2 R2.1 R3.1");
}

TEST(BoardRename, UnnamedNetsGetALabel) {
    NetPage p = pair();
    const QUuid net = p.design.circuit.nets.first().id;
    const Renaming done = renameNet(p.design, net, "OUT");
    ASSERT_EQ(done.places.size(), 1);
    EXPECT_EQ(done.places.first().kind, NetPlace::Kind::New);
    EXPECT_EQ(p.design.circuit.nets.first().id, net);
    EXPECT_EQ(p.design.circuit.nets.first().name, "OUT");
    EXPECT_EQ(p.page().labels.first().at.y, on(0, 10).y);
    // Pin on pin, without a wire.
    NetPage q;
    q.part("resistor", "R1", on(10, 10));
    q.part("resistor", "R2", on(14, 10));
    settle(q.design);
    if (!q.design.circuit.nets.isEmpty()) {
        EXPECT_EQ(renameNet(q.design, q.design.circuit.nets.first().id, "MID").places.size(), 1);
        EXPECT_EQ(q.design.circuit.nets.first().name, "MID");
    }
}

TEST(BoardRename, SuppliesBlocksAndOtherNames) {
    Named n;
    n.supply("VCC");
    n.label("VCC", true);
    n.p.next("Page 2");
    n.supply("VCC");
    n.p.label("AUX", n.pin()); // its other name
    auto& circuit = n.p.design.circuit;
    circuit.blocks.append({QUuid::createUuid(), "Filter"});
    n.p.page().uses.append(
        {QUuid::createUuid(), circuit.blocks.first().id, "Left", on(40, 10), on(10, 10), {{"OUT", on(0, 5)}, {"D[0..1]", on(0, 7)}}});
    n.p.page().uses.append({QUuid::createUuid(), circuit.blocks.first().id, "Right", on(40, 30), on(10, 10), {{"OUT", on(0, 5)}}});
    n.p.next("Filter");
    n.p.page().block = circuit.blocks.first().id;
    n.label("OUT", false);
    n.p.page().labels.last().port = true;
    n.label("D1", false);
    n.p.label("D[0..1]", on(30, 30));
    n.p.page().labels.last().port = true;
    settle(n.p.design);
    const Design before = n.p.design;

    Renaming done = renameNet(n.p.design, netOf(before, "R1.1")->id, "+3V3");
    EXPECT_EQ(done.places.size(), 3); // two supplies and a label
    EXPECT_EQ(done.notes.join(' ').toStdString(), "Its other name AUX stays where it is written.");
    EXPECT_EQ(netOf(n.p.design, "R3.1")->name, "+3V3");
    EXPECT_EQ(netOf(n.p.design, "R3.1")->id, netOf(before, "R1.1")->id);

    // A port: the pins of the boxes are called as it is, and other uses of the block with it.
    n.p.design = before;
    done = renameNet(n.p.design, netOf(before, "R4.1")->id, "FILTERED");
    EXPECT_EQ(done.places.size(), 3);
    EXPECT_EQ(done.notes.join(' ').toStdString(), "The block Filter is used 2 times: the name changes in each.");
    EXPECT_EQ(netsOf(n.p.design), netsOf(before));
    EXPECT_EQ(textsOf(settle(n.p.design).findings), textsOf(settle(n.p.design = before).findings));
    n.p.design = before;
    done = renameNet(n.p.design, netOf(before, "R5.1")->id, "CLK");
    EXPECT_EQ(n.p.design.circuit.pages[1].uses[0].pins[1].name, "D0,CLK");
    EXPECT_EQ(n.p.page().labels.last().text, "D0,CLK");
}

TEST(BoardRename, WholeBuses) {
    NetPage p;
    p.part("bus-chip", "U1", on(20, 20));
    p.part("bus-chip", "U2", on(60, 20));
    p.bus({on(40, 8), on(40, 32)});
    const QUuid name = p.label("D[0..7]", on(40, 32));
    settle(p.design);
    for (const auto& [symbol, pin] : {std::pair(0, "9"), std::pair(1, "1")}) {
        const BusJoined joined = joinBus(p.design, {.page = p.id(), .bus = p.busLine(), .symbol = p.page().symbols[symbol].id, .start = pin});
        ASSERT_EQ(joined.joined(), 8) << joined.problem.toStdString() << joined.notes.join(' ').toStdString();
        settle(p.design);
    }
    const Design before = p.design;
    ASSERT_EQ(before.circuit.nets.size(), 8);
    Renaming done = renameBus(p.design, p.id(), name, "Q");
    EXPECT_EQ(done.problem, "");
    EXPECT_EQ(done.to, "Q[0..7]");
    EXPECT_EQ(done.places.size(), 17);
    EXPECT_TRUE(done.effect.empty()) << done.effect.text().toStdString();
    for (int i = 0; i < 8; ++i) {
        EXPECT_EQ(p.design.circuit.nets[i].id, before.circuit.nets[i].id);
        EXPECT_EQ(p.design.circuit.nets[i].name, "Q" + before.circuit.nets[i].name.mid(1));
    }
    // The same names the other way round: every net keeps its pins and its id, only the names go elsewhere.
    p.design = before;
    done = renameBus(p.design, p.id(), name, "D[7..0]");
    EXPECT_TRUE(done.effect.empty()) << done.effect.text().toStdString();
    EXPECT_EQ(netsOf(p.design), netsOf(before));
    EXPECT_EQ(netOf(p.design, "U1.9")->name, "D7");
    EXPECT_EQ(netOf(p.design, "U1.9")->id, netOf(before, "U1.9")->id);
    p.design = before;
    EXPECT_EQ(renameBus(p.design, p.id(), name, "Q[0..3]").problem, "D[0..7] has 8 signals and Q[0..3] has 4.");
    EXPECT_TRUE(sameInput(p.design, before));
    // One signal of it alone.
    done = renameNet(p.design, netOf(before, "U1.12")->id, "IRQ");
    EXPECT_EQ(p.page().labels.first().text, "D[0..2],IRQ,D[4..7]");
    EXPECT_EQ(netsOf(p.design), netsOf(before));
}

// --- buses ------------------------------------------------------------------------------------------------------

TEST(BoardBuses, JoinAChipInOrderAndTheOtherWayRound) {
    NetPage p;
    const QUuid chip = p.part("bus-chip", "U1", on(40, 20)); // D0 to D7 on its left, from the top
    p.bus({on(20, 15), on(20, 20)});                        // too short: it is made longer
    p.label("B[7..0]", on(20, 20));
    settle(p.design);
    const Design before = p.design;
    BusJoin how{.page = p.id(), .bus = p.busLine(), .symbol = chip, .start = "3"};
    BusJoined done = joinBus(p.design, how);
    ASSERT_EQ(done.joined(), 8) << done.problem.toStdString();
    EXPECT_TRUE(done.notes.isEmpty()) << done.notes.join(' ').toStdString();
    settle(p.design);
    for (int i = 0; i < 8; ++i) { // the lowest with the lowest
        EXPECT_EQ(netOf(p.design, QString("U1.%1").arg(i + 1))->name, QString("B%1").arg(i));
    }
    EXPECT_EQ(electrical::tapsOf(p.page()).size(), 8u); // each slants into the bus
    int slanted = 0;
    for (const auto& l : p.page().lines) {
        slanted += l.from.x != l.to.x && l.from.y != l.to.y;
    }
    EXPECT_EQ(slanted, 8);
    EXPECT_EQ(textsOf(settle(p.design).findings), "");

    p.design = before;
    how.reversed = true;
    done = joinBus(p.design, how);
    settle(p.design);
    EXPECT_EQ(netOf(p.design, "U1.1")->name, "B7");
    EXPECT_EQ(netOf(p.design, "U1.8")->name, "B0");

    p.design = before; // pins given one by one take the signals as they are written
    how = {.page = p.id(), .bus = p.busLine(), .symbol = chip, .pins = {"9", "2"}, .signalNames = {"B7", "B6"}};
    done = joinBus(p.design, how);
    settle(p.design);
    EXPECT_EQ(done.joined(), 2);
    EXPECT_EQ(netOf(p.design, "U1.9")->name, "B7"); // on the side without a bus: by its name alone
    EXPECT_EQ(netOf(p.design, "U1.2")->name, "B6");
}

TEST(BoardBuses, AWireOutOfItTakesTheSignalUsedLeast) {
    NetPage p;
    p.bus({on(20, 4), on(20, 36)});
    EXPECT_TRUE(nextSignal(p.page(), p.busLine()).isEmpty()); // it has no name yet
    p.label("D[2..0]", on(20, 36));
    for (const char* expected : {"D2", "D1", "D0", "D2", "D1"}) { // each once, then each for the second chip
        EXPECT_EQ(nextSignal(p.page(), p.busLine()), expected);
        p.label(expected, on(10, 5 + 2 * int(p.page().labels.size())));
    }
    EXPECT_EQ(nextSignal(p.page(), p.page().labels.first().id), "D0"); // by its name, too
}

TEST(BoardBuses, PinsInUseAndOtherCounts) {
    NetPage p;
    const QUuid chip = p.part("bus-chip", "U1", on(40, 20));
    p.part("resistor", "R1", on(28, 23)); // R1.2 at 30, 23 to D2
    p.wire({p.pin("R1.2"), p.pin("U1.3")});
    p.mark(p.pin("U1.5"));
    p.bus({on(20, 4), on(20, 36)});
    p.label("D[0..9]", on(20, 36));
    settle(p.design);
    BusJoined done = joinBus(p.design, {.page = p.id(), .bus = p.busLine(), .symbol = chip, .start = "1"});
    EXPECT_EQ(done.joined(), 6);
    EXPECT_EQ(done.notes.join(' ').toStdString(),
              "Pin 3 is connected to N1. Pin 5 is marked as not connected. No pins are left for 2 signals: D8, D9.");
    settle(p.design);
    EXPECT_EQ(netOf(p.design, "U1.4")->name, "D3"); // the others keep their place
    EXPECT_EQ(netOf(p.design, "U1.5"), nullptr);
    EXPECT_EQ(netOf(p.design, "U1.3")->pins.size(), 2);
    // Again: all are on it.
    done = joinBus(p.design, {.page = p.id(), .bus = p.busLine(), .symbol = chip, .start = "1"});
    EXPECT_EQ(done.joined(), 0);
    EXPECT_FALSE(done.problem.isEmpty());
    // Four signals to eight pins: from the given one on.
    done = joinBus(p.design, {.page = p.id(), .bus = p.busLine(), .symbol = chip, .start = "11", .signalNames = {"X0", "X1", "X2", "X3"}});
    ASSERT_EQ(done.rows.size(), 4);
    EXPECT_EQ(done.rows.front().pin, "11");
    EXPECT_EQ(done.notes.join(' ').toStdString(), "No signals are left for the pins 9, 10, 15, 16.");
}

TEST(BoardBuses, ByName) {
    NetPage p;
    electrical::Symbol chip = bench::busChip();
    chip.name = "clock-chip";
    chip.units[0].pins[2].name = "PB6/SCL";
    chip.units[0].pins[5].name = "SDA";
    p.design.keep(chip);
    const QUuid symbol = p.part("clock-chip", "U1", on(40, 20));
    p.bus({on(20, 4), on(20, 36)});
    p.label("I2C{SDA SCL}", on(20, 36));
    settle(p.design);
    const BusJoined done = joinBus(p.design, {.page = p.id(), .bus = p.page().labels.first().id, .symbol = symbol, .start = "6"});
    EXPECT_EQ(done.joined(), 2);
    settle(p.design);
    EXPECT_EQ(netOf(p.design, "U1.6")->name, "I2C.SDA");
    EXPECT_EQ(netOf(p.design, "U1.3")->name, "I2C.SCL");
}

TEST(BoardBuses, EntriesGoWithADraggedBus) {
    NetPage p;
    const QUuid chip = p.part("bus-chip", "U1", on(40, 20));
    p.bus({on(20, 4), on(20, 36)});
    p.label("D[0..7]", on(20, 30));
    settle(p.design);
    ASSERT_EQ(joinBus(p.design, {.page = p.id(), .bus = p.busLine(), .symbol = chip, .start = "1"}).joined(), 8);
    settle(p.design);
    const auto nets = p.design.circuit.nets;
    electrical::Stretched how;
    ASSERT_TRUE(moveWired(p.design, p.id(), {p.busLine()}, {on(-3, 2)}, how, on(20, 20))) << how.problem.toStdString();
    settle(p.design);
    EXPECT_EQ(p.design.circuit.nets, nets);
    EXPECT_EQ(electrical::tapsOf(p.page()).size(), 8u);
    EXPECT_EQ(p.page().labels.first().at, on(17, 30));
    for (const auto& l : p.page().lines) {
        const Point d = l.to - l.from;
        EXPECT_TRUE(d.x == 0 || d.y == 0 || (std::abs(d.x) == bench::kGrid && std::abs(d.y) == bench::kGrid));
    }
    ASSERT_TRUE(moveWired(p.design, p.id(), {chip}, {on(2, 1)}, how)) << how.problem.toStdString();
    settle(p.design);
    EXPECT_EQ(p.design.circuit.nets, nets);
}

// --- random pages -------------------------------------------------------------------------------------------------

namespace {

int below(std::mt19937& random, int n) { return int(random() % unsigned(n)); }

// Two pages with chips and resistors, wires between free pins as the wire tool draws them, names of all kinds, and buses.
NetPage busyPage(std::mt19937& random) {
    NetPage p;
    int resistor = 0, chips = 0;
    for (int page = 0; page < 2; ++page) {
        if (page) {
            p.next("Page 2");
        }
        for (int i = 0; i < 2; ++i) {
            p.part("bus-chip", QString("U%1").arg(++chips), on(25 + 55 * i + below(random, 3), 30 + below(random, 3)), below(random, 4));
        }
        for (int i = 0; i < 12; ++i) {
            const Point at = on(12 + 14 * (i % 6) + below(random, 3), 60 + 10 * (i / 6) + below(random, 3));
            p.part("resistor", QString("R%1").arg(++resistor), at, below(random, 4));
        }
        p.bus({on(52, 10 + below(random, 4)), on(52, 50)});
        p.label(page ? "D[7..0]" : "D[0..7]", on(52, 50), below(random, 3) == 0);
        std::vector<Point> free;
        const auto pinsOf = pinsIn(p.design);
        for (const auto& s : p.page().symbols) {
            for (const auto& pin : pinsOf(s)) {
                free.push_back(s.pose.apply(pin.at));
            }
        }
        std::ranges::shuffle(free, random);
        for (int i = 0; i < 24; i += 2) {
            auto space = wireSpace(p.design, p.page());
            electrical::avoidOthers(space, p.page(), pinsOf, free[i], free[i + 1]);
            if (const auto path = electrical::wirePath(free[i], free[i + 1], space); path.size() > 1) {
                p.wire(path);
                if (below(random, 2)) { // somewhere on it where nothing crosses
                    const LineIndex index(p.page().lines, false);
                    for (int k = 0; k < 10; ++k) {
                        const auto& l = p.page().lines[below(random, int(p.page().lines.size()))];
                        const Point middle{(l.from.x + l.to.x) / 2 / bench::kGrid * bench::kGrid, (l.from.y + l.to.y) / 2 / bench::kGrid * bench::kGrid};
                        const Point at = below(random, 2) ? l.from : middle;
                        int through = 0;
                        index.through(at, [&](int) { ++through; });
                        if (!l.bus && through == 1 && std::ranges::none_of(p.page().labels, [&](const auto& other) { return other.at == at; })) {
                            const char* const names[] = {"SDA", "SCL", "CLK", "D2", "D5", "GND"};
                            p.label(names[below(random, 6)], at, below(random, 2) == 0);
                            break;
                        }
                    }
                }
            }
        }
        for (int i = 24; i < 28; ++i) {
            i % 2 ? void(p.supply(below(random, 2) ? "GND" : "+5V", free[i], "ground")) : void(p.label("CLK", free[i], below(random, 2) == 0));
        }
        p.mark(free[28]);
    }
    p.number = 0;
    settle(p.design);
    return p;
}

// What the nets are called, by pins: names go along with wires, and none is lost.
std::map<QString, QString> namesByPin(const Design& d) {
    std::map<QString, QString> out;
    for (const Net& net : d.circuit.nets) {
        for (const PinRef& pin : net.pins) {
            if (net.given) {
                out[nameOf(d, pin)] = net.name;
            }
        }
    }
    return out;
}

} // namespace

class BoardNetEdits : public testing::TestWithParam<int> {};
INSTANTIATE_TEST_SUITE_P(Seeds, BoardNetEdits, testing::Range(0, 6));

TEST_P(BoardNetEdits, MovesKeepEveryNetAndEveryName) {
    std::mt19937 random(1610 + GetParam());
    int moved = 0, refused = 0, met = 0;
    for (int round = 0; round < 4; ++round) {
        NetPage p = busyPage(random);
        ASSERT_EQ(netsOf(p.design), Slow(p.design).nets());
        for (int i = 0; i < 60; ++i) {
            p.number = below(random, 2);
            const Page& page = p.page();
            QSet<QUuid> ids;
            std::optional<Point> grip;
            const Point by = on(below(random, 7) - 3, below(random, 7) - 3);
            if (below(random, 3) == 0) {
                ids = {page.symbols[below(random, int(page.symbols.size()))].id};
            } else {
                const auto& l = page.lines[below(random, int(page.lines.size()))];
                ids = {l.id};
                grip = Point{(l.from.x + l.to.x) / 2, (l.from.y + l.to.y) / 2};
                if (std::abs(l.from.x - l.to.x) + std::abs(l.from.y - l.to.y) < 3 * bench::kGrid) {
                    continue; // its ends are too near: that would drag one of them
                }
            }
            const Design before = p.design;
            electrical::Stretched how;
            if (!moveWired(p.design, p.id(), ids, {by}, how, grip)) {
                ASSERT_TRUE(sameInput(p.design, before));
                ++refused;
                continue;
            }
            settle(p.design);
            SCOPED_TRACE(QString("round %1, step %2").arg(round).arg(i).toStdString());
            const Nets now = Slow(p.design).nets();
            ASSERT_EQ(netsOf(p.design), now);
            if (how.joins) {
                ++met;
                p.design = before;
                continue;
            }
            ++moved;
            if (now != netsOf(before)) {
                FAIL() << effectOf(before.circuit, p.design.circuit).text().toStdString();
            }
            ASSERT_EQ(namesByPin(p.design), namesByPin(before));
            for (const auto& l : p.page().lines) {
                ASSERT_TRUE(l.from.x == l.to.x || l.from.y == l.to.y);
            }
        }
    }
    EXPECT_GT(moved, 60);
    RecordProperty("moved", moved);
    RecordProperty("refused", refused);
    std::printf("moved %d, refused %d, met %d\n", moved, refused, met);
    EXPECT_LT(refused, (moved + refused + met) / 2);
}

TEST_P(BoardNetEdits, NamesSayWhatTheyDo) {
    std::mt19937 random(1710 + GetParam());
    int quiet = 0, joined = 0, parted = 0;
    for (int round = 0; round < 3; ++round) {
        NetPage p = busyPage(random);
        for (int i = 0; i < 60; ++i) {
            p.number = below(random, 2);
            const auto place = [&] {
                const auto& lines = p.page().lines;
                const auto& l = lines[below(random, int(lines.size()))];
                return below(random, 4) ? l.from : on(below(random, 100), below(random, 80));
            };
            const int kind = below(random, 4);
            const char* const names[] = {"SDA", "SCL", "CLK", "NEW", "D1", "D[0..3]"};
            const Trial trial = tried(p.design, [&](Design& d) {
                auto& labels = d.circuit.pages[p.number].labels;
                if (kind == 0) {
                    return !addLabel(d, p.id(), place(), names[below(random, 6)], below(random, 2) == 0).isNull();
                }
                if (kind == 1) { // dragged somewhere, over other wires too
                    electrical::Stretched how;
                    const auto& label = labels[below(random, int(labels.size()))];
                    return moveWired(d, p.id(), {label.id}, {place() - label.at}, how);
                }
                if (kind == 2) {
                    labels[below(random, int(labels.size()))].onPage ^= true;
                    return true;
                }
                return labels.size() > 4 && erase(d, p.id(), {labels[below(random, int(labels.size()))].id});
            });
            if (!trial.done) {
                continue;
            }
            SCOPED_TRACE(QString("round %1, step %2, kind %3").arg(round).arg(i).arg(kind).toStdString());
            const Nets was = Slow(p.design).nets(), now = Slow(trial.design).nets();
            ASSERT_EQ(netsOf(trial.design), now);
            // Nothing is said when all is as it was, and something when it is not. A single pin that gets or loses a name has
            // joined nobody.
            std::set<QString> all;
            for (const auto& net : was) {
                all.insert(net.begin(), net.end());
            }
            Nets left; // of the pins that had company, who is together now
            for (const auto& net : now) {
                std::set<QString> own;
                std::ranges::set_intersection(net, all, std::inserter(own, own.end()));
                if (!own.empty()) {
                    left.insert(own);
                }
            }
            if (left != was) {
                ASSERT_FALSE(trial.effect.empty());
            }
            if (trial.effect.empty()) {
                ASSERT_EQ(left, was);
            }
            quiet += trial.effect.empty();
            joined += !trial.effect.joined.isEmpty();
            parted += !trial.effect.parted.isEmpty();
            if (below(random, 2)) {
                p.design = trial.design;
            }
        }
    }
    EXPECT_GT(quiet, 20);
    EXPECT_GT(joined, 5);
    EXPECT_GT(parted, 5);
}

TEST_P(BoardNetEdits, RenamingKeepsEveryNet) {
    std::mt19937 random(1810 + GetParam());
    int plain = 0, joins = 0;
    for (int round = 0; round < 6; ++round) {
        const NetPage p = busyPage(random);
        for (int i = 0; i < 25; ++i) {
            Design next = p.design;
            const Net net = next.circuit.nets[below(random, int(next.circuit.nets.size()))];
            const char* const names[] = {"NEW", "SDA", "CLK", "GND", "D3", "OTHER"};
            const QString to = names[below(random, 6)];
            SCOPED_TRACE((net.name + " to " + to).toStdString());
            const Renaming done = renameNet(next, net.id, to);
            ASSERT_EQ(done.problem, "");
            const Nets now = Slow(next).nets();
            ASSERT_EQ(netsOf(next), now);
            const auto it = std::ranges::find(next.circuit.nets, net.id, &Net::id);
            if (done.effect.empty()) {
                ++plain;
                ASSERT_EQ(now, netsOf(p.design));
                ASSERT_NE(it, next.circuit.nets.end());
                ASSERT_EQ(it->pins, net.pins);
                ASSERT_TRUE(it->name == to || it->name.endsWith("/" + to)) << it->name.toStdString();
                ASSERT_EQ(next.circuit.classes.of(*it), p.design.circuit.classes.of(net));
                for (const Net& other : p.design.circuit.nets) { // nor has another net another name
                    const auto same = std::ranges::find(next.circuit.nets, other.id, &Net::id);
                    ASSERT_NE(same, next.circuit.nets.end());
                    if (other.id != net.id && other.given) {
                        ASSERT_EQ(same->name, other.name);
                    }
                }
            } else {
                ++joins;
                ASSERT_TRUE(done.effect.parted.isEmpty()) << done.effect.text().toStdString();
                ASSERT_FALSE(done.effect.joined.isEmpty());
            }
        }
    }
    EXPECT_GT(plain, 40);
    EXPECT_GT(joins, 10);
}

TEST_P(BoardNetEdits, BusesTouchNothingElse) {
    std::mt19937 random(1910 + GetParam());
    int done = 0, pins = 0, kept = 0, taps = 0, refused = 0;
    for (int round = 0; round < 12; ++round) {
        NetPage p = busyPage(random);
        for (int i = 0; i < 4; ++i) {
            p.number = i % 2;
            const auto& symbol = p.page().symbols[i / 2];
            const int start = 1 + below(random, 16);
            const Design before = p.design;
            const BusJoined joined = joinBus(p.design, {.page = p.id(), .bus = p.busLine(), .symbol = symbol.id,
                                                        .start = QString::number(start), .reversed = below(random, 2) == 0});
            SCOPED_TRACE(QString("round %1, chip %2").arg(round).arg(i).toStdString());
            if (!joined.problem.isEmpty()) {
                ++refused;
                p.design = before;
                continue;
            }
            settle(p.design);
            ++done;
            ASSERT_EQ(netsOf(p.design), Slow(p.design).nets());
            // Every pin that was on something is on just that. The others are on the signal the row says.
            // A pin whose own wire goes nowhere is free: only such ones may join, and just what the row says.
            const NetEffect effect = effectOf(before.circuit, p.design.circuit);
            ASSERT_TRUE(effect.parted.isEmpty() && !effect.joinsNames) << effect.text().toStdString();
            for (const QStringList& group : effect.joined) {
                const auto held = std::ranges::count_if(before.circuit.nets, [&](const Net& n) {
                    return group.contains(n.name) && (n.given || n.pins.size() > 1);
                });
                ASSERT_LE(held, 1) << effect.text().toStdString();
            }
            const QString chip = component(p.design.circuit, symbol.part)->reference;
            const Slow slow(p.design);
            for (const BusRow& row : joined.rows) {
                if (row.kept.isEmpty()) {
                    ASSERT_TRUE(slow.called(row.signal, p.number).contains(chip + "." + row.pin)) << row.signal.toStdString();
                    ++pins;
                } else {
                    ++kept;
                }
            }
            taps += int(electrical::tapsOf(p.page()).size());
            std::size_t added = 0;
            for (const auto& [name, net] : namesByPin(p.design)) {
                added += !namesByPin(before).contains(name);
            }
            ASSERT_LE(added, std::size_t(joined.joined()));
        }
    }
    std::printf("joined %d chips, %d pins, %d kept, %d entries, refused %d\n", done, pins, kept, taps, refused);
    EXPECT_GT(done, 30);
    EXPECT_GT(taps, 10);
}

// --- files and pictures ------------------------------------------------------------------------------------------

TEST(BoardNetNames, FilesKeepTheReach) {
    NetPage p = pair();
    p.label("SDA", on(20, 10), true);
    p.label("SCL", on(20, 20));
    const auto j = toJson(p.design.circuit);
    const Circuit back = circuitFrom(j);
    EXPECT_EQ(back.pages, p.design.circuit.pages);
    EXPECT_TRUE(back.pages[0].labels[0].onPage && !back.pages[0].labels[1].onPage);
    EXPECT_FALSE(j["pages"][0]["labels"][1].contains("onPage")); // files of before have none
}

TEST(BoardNetNames, TheSheet) {
    bench::needFonts();
    NetPage p = pair();
    p.part("bus-chip", "U1", on(70, 30));
    p.bus({on(50, 18), on(50, 44)});
    p.label("D[0..7]", on(50, 44));
    settle(p.design);
    ASSERT_EQ(joinBus(p.design, {.page = p.id(), .bus = p.busLine(), .symbol = p.page().symbols.last().id, .start = "1"}).joined(), 8);
    p.label("SDA", on(20, 10));                       // beside a wire that goes on
    p.label("LOCAL", on(14, 10), true);
    p.wire({p.pin("R2.2"), p.pin("R2.2") + on(3, 0)});
    p.label("OUT", p.pin("R2.2") + on(3, 0));         // at an end
    p.label("IN", p.pin("R1.1"));                     // on a pin, to the left
    p.label("PORT", on(20, 30));
    p.page().labels.last().port = true;
    p.supply("+3V3", p.pin("U1.9"));
    p.supply("GND", p.pin("U1.16"), "ground");
    p.mark(p.pin("U1.12"));
    settle(p.design);
    golden("schematic-nets.svg", drawing::svgOf(displayOf(p.design, 0, "Nets"), "Page 1"));
}
