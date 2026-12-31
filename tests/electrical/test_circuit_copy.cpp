// Copying a part of a circuit: within a design and into another one, the pins that were connected are connected again.

#include "bench/NetFixture.h"
#include "board/BoardDocument.h"
#include "board/CircuitCopy.h"
#include "board/DesignFile.h"
#include "core/Settings.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <numeric>
#include <random>
#include <set>

using namespace bl;
using namespace bl::board;
using bench::NetPage;
using bench::on;

namespace {

using Groups = std::set<std::set<std::string>>; // pins that are connected: {"R1.2", "U1.3"}

std::string pinOf(const Design& d, const PinRef& pin) {
    std::string way;
    for (const QUuid& box : pin.path) {
        for (const Page& page : d.circuit.pages) {
            for (const electrical::BlockUse& u : page.uses) {
                way += u.id == box ? u.name.toStdString() + "/" : "";
            }
        }
    }
    return way + (component(d.circuit, pin.component)->reference + "." + pin.number).toStdString();
}
// As the program finds them, for nets of two pins and more.
Groups groupsOf(Design d) {
    settle(d);
    Groups out;
    for (const Net& net : d.circuit.nets) {
        std::set<std::string> pins;
        for (const PinRef& pin : net.pins) {
            pins.insert(pinOf(d, pin));
        }
        if (pins.size() > 1) {
            out.insert(pins);
        }
    }
    return out;
}

// What was drawn, written down while it is drawn: which pins a wire joins, and which name stands where. From this alone the
// connected pins are found, by comparing each entry with each other one until nothing changes. No code of the program is asked.
struct Notebook {
    struct Joined {
        std::string a, b;
    };
    struct Named {
        int page = 0;
        std::string pin; // "": a bus that says it, on no pin
        std::string name;
        bool onPage = false, supply = false;
    };
    std::vector<Joined> wires;
    std::vector<Named> names;

    Groups groups() const {
        // A name for its page alone is the one of all pages where that stands on the page too.
        std::set<std::string> supplies;
        std::set<std::pair<int, std::string>> wide;
        for (const Named& n : names) {
            if (n.supply) {
                supplies.insert(n.name);
            }
            if (!n.onPage) {
                wide.insert({n.page, n.name});
            }
        }
        std::vector<std::set<std::string>> sets;
        for (const Joined& w : wires) {
            sets.push_back({w.a, w.b});
        }
        for (const Named& n : names) {
            const bool all = !n.onPage || supplies.contains(n.name) || wide.contains({n.page, n.name});
            std::set<std::string> one{"name " + n.name + (all ? std::string() : " of page " + std::to_string(n.page))};
            if (!n.pin.empty()) {
                one.insert(n.pin);
            }
            sets.push_back(one);
        }
        for (bool again = true; again;) {
            again = false;
            for (std::size_t i = 0; i < sets.size(); ++i) {
                for (std::size_t k = i + 1; k < sets.size(); ++k) {
                    if (std::ranges::any_of(sets[k], [&](const std::string& s) { return sets[i].contains(s); })) {
                        sets[i].insert(sets[k].begin(), sets[k].end());
                        sets.erase(sets.begin() + static_cast<std::ptrdiff_t>(k--));
                        again = true;
                    }
                }
            }
        }
        Groups out;
        for (std::set<std::string>& one : sets) {
            std::erase_if(one, [](const std::string& s) { return s.starts_with("name "); });
            if (one.size() > 1) {
                out.insert(one);
            }
        }
        return out;
    }
};

// Pages with bus chips, resistors and gates whose units are spread over the pages; names for all pages and for one, buses,
// supplies, and wires between neighbours.
struct RandomCircuit {
    NetPage n;
    Notebook book;
    std::mt19937 random;

    int pick(int below) { return static_cast<int>(random() % static_cast<unsigned>(below)); }
    QString nameHere() { // of a small number, so that they meet
        static const QStringList all{"SDA", "SCL", "D0", "D3", "D7", "I2C.SDA", "RESET", "CS", "A1", "A2"};
        return all.at(pick(static_cast<int>(all.size())));
    }

    // A wire away from the pin with something at its end, or nothing.
    void lead(int page, const QString& pin, Point at, bool left) {
        const Point end = at + on(left ? -3 : 3, 0);
        const int what = pick(10);
        if (what < 5) {
            const QString name = nameHere();
            const bool onPage = pick(3) == 0;
            n.wire({at, end});
            n.label(name, end, onPage);
            book.names.push_back({page, pin.toStdString(), name.toStdString(), onPage});
        } else if (what < 7) {
            const QString name = pick(2) ? "GND" : "+3V3";
            n.wire({at, end});
            n.supply(name, end, name == "GND" ? "ground" : "supply");
            book.names.push_back({page, pin.toStdString(), name.toStdString(), false, true});
        }
    }

    explicit RandomCircuit(unsigned seed, int pages = 3) : random(seed) {
        for (int page = 0; page < pages; ++page) {
            if (page > 0) {
                n.next(QString("Page %1").arg(page + 1));
            }
            for (int i = 0; i < 4; ++i) { // chips 24 steps apart: right pins of one at 5, left ones of the next at 19
                const QString chip = QString("U%1").arg(page * 10 + i + 1);
                n.part("bus-chip", chip, on(20 + 24 * i, 30));
                for (int p = 0; p < 8; ++p) {
                    const QString before = QString("U%1.%2").arg(page * 10 + i).arg(p + 9), own = QString("%1.%2").arg(chip).arg(p + 1);
                    const Point left = on(15 + 24 * i, 37 - 2 * p), right = on(25 + 24 * i, 37 - 2 * p);
                    if (i > 0 && pick(4) == 0) { // from the chip before it; the wire goes over nothing, as neither pin has a lead
                        n.wire({on(1 + 24 * i, 37 - 2 * p), left});
                        book.wires.push_back({before.toStdString(), own.toStdString()});
                    } else {
                        lead(page, own, left, true);
                        if (i > 0) {
                            lead(page, before, on(1 + 24 * i, 37 - 2 * p), false);
                        }
                    }
                    if (i == 3) {
                        lead(page, QString("%1.%2").arg(chip).arg(p + 9), right, false);
                    }
                }
            }
            for (int i = 0; i < 6; ++i) {
                const QString r = QString("R%1").arg(page * 10 + i + 1);
                n.part("resistor", r, on(20 + 16 * i, 60));
                for (const char* number : {"1", "2"}) {
                    const Point at = n.pin(r + "." + number);
                    lead(page, r + "." + number, at, at.x < on(20 + 16 * i, 0).x);
                }
            }
            if (pick(2)) { // a bus says its signals on this page, whether something of it is here or not
                const bool onPage = pick(3) == 0, list = pick(2);
                n.bus({on(20, 80), on(30, 80)});
                n.label(list ? "I2C{SDA SCL}" : "D[0..7]", on(30, 80), onPage);
                for (const QString& signal : electrical::signalsOf(n.page().labels.last().text)) {
                    book.names.push_back({page, "", signal.toStdString(), onPage});
                }
            }
        }
        // One chip of four gates and its supply, a unit here and a unit there.
        const electrical::Symbol& gates = *electrical::standardSymbols().find(QStringLiteral("gate-nand-quad"));
        n.design.keep(gates);
        const Component chip{.id = QUuid::createUuid(), .reference = "U99", .symbol = gates.name};
        n.design.circuit.components.append(chip);
        for (int unit = 1; unit <= gates.units.size(); ++unit) {
            n.number = pick(pages);
            const Point at = on(20 + 16 * unit, 70);
            n.page().symbols.append({QUuid::createUuid(), chip.id, unit, {at}});
            for (const electrical::Pin& p : gates.units.at(unit - 1).pins) {
                if (p.side == electrical::Side::Left || p.side == electrical::Side::Right) {
                    lead(n.number, "U99." + p.number, at + p.at, p.side == electrical::Side::Left);
                }
            }
        }
        settle(n.design);
    }
};

// The notes of what is copied from one page, as somebody who writes them down again for the copy.
struct Copied {
    Design excerpt;
    Notebook book;
};
Copied someOf(RandomCircuit& from, int page, bool all) {
    Copied out;
    const Page& on = from.n.design.circuit.pages.at(page);
    QSet<QUuid> chosen;
    std::set<std::string> pins;
    const auto pinsOf = pinsIn(from.n.design);
    for (const electrical::PlacedSymbol& s : on.symbols) {
        if (all || from.pick(2)) {
            chosen.insert(s.id);
            for (const electrical::Pin& p : pinsOf(s)) {
                pins.insert((component(from.n.design.circuit, s.part)->reference + "." + p.number).toStdString());
            }
        }
    }
    for (const auto& w : from.book.wires) {
        if (pins.contains(w.a) && pins.contains(w.b)) {
            out.book.wires.push_back(w);
        }
    }
    for (const auto& n : from.book.names) {
        if (n.page == page && (n.pin.empty() ? all : pins.contains(n.pin))) {
            out.book.names.push_back(n);
        }
    }
    // With everything the bus is among it, otherwise what belongs to the chosen symbols alone.
    out.excerpt = excerpt(from.n.design, on.id, all ? electrical::idsOn(on) : withWires(from.n.design, on, chosen));
    return out;
}
// Written down for the page it is on now, with the references its components have there.
Notebook moved(const Notebook& book, const Design& before, const Design& after, const Pasted& pasted, int page, bool newNames) {
    std::map<std::string, std::string> references;
    for (const auto& [old, now] : pasted.components.asKeyValueRange()) {
        references[component(before.circuit, old)->reference.toStdString()] = component(after.circuit, now)->reference.toStdString();
    }
    const auto pin = [&](const std::string& p) {
        const std::size_t dot = p.find('.');
        return p.empty() ? p : references.at(p.substr(0, dot)) + p.substr(dot);
    };
    Notebook out;
    for (const auto& w : book.wires) {
        out.wires.push_back({pin(w.a), pin(w.b)});
    }
    for (Notebook::Named n : book.names) {
        n.pin = pin(n.pin), n.page = page;
        n.name = newNames && !n.supply ? "the copy's " + n.name : n.name;
        out.names.push_back(n);
    }
    return out;
}
Notebook together(Notebook a, const Notebook& b) {
    a.wires.insert(a.wires.end(), b.wires.begin(), b.wires.end());
    a.names.insert(a.names.end(), b.names.begin(), b.names.end());
    return a;
}

constexpr int kSeeds = 60;

} // namespace

TEST(BoardCircuitCopy, TheNotebookIsRightAboutTheCircuitsThemselves) {
    std::size_t groups = 0;
    for (unsigned seed = 1; seed <= kSeeds; ++seed) {
        const RandomCircuit r(seed);
        ASSERT_EQ(groupsOf(r.n.design), r.book.groups()) << "seed " << seed;
        groups += r.book.groups().size();
    }
    EXPECT_GT(groups, kSeeds * 10u); // they are busy
}

// Pin by pin: within the design, into another one that uses the same names, and with names of its own.
TEST(BoardCircuitCopy, CopiesHaveTheNetsOfTheOriginal) {
    int components = 0, renamed = 0;
    for (unsigned seed = 1; seed <= kSeeds; ++seed) {
        for (const bool newNames : {false, true}) {
            for (const bool same : {true, false}) {
                RandomCircuit from(seed), other(1000 + seed, 2);
                const Copied copied = someOf(from, from.pick(3), seed % 3 == 0);
                if (electrical::idsOn(copied.excerpt.circuit.pages.front()).isEmpty()) {
                    continue;
                }
                RandomCircuit& to = same ? from : other;
                const int page = to.pick(2);
                Design after = to.n.design;
                const Pasted pasted = pasteCircuit(after, after.circuit.pages.at(page).id, copied.excerpt,
                                                   {{on(0, 200), static_cast<int>(seed % 4), seed % 5 == 0}, newNames});
                const std::string where = "seed " + std::to_string(seed) + (newNames ? ", new names" : "") + (same ? ", same design" : "");
                EXPECT_TRUE(pasted.notes.isEmpty()) << where << ": " << pasted.notes.join(" ").toStdString();
                const Notebook copy = moved(copied.book, copied.excerpt, after, pasted, page, newNames);
                ASSERT_EQ(groupsOf(after), together(to.book, copy).groups()) << where;
                components += static_cast<int>(pasted.components.size());
                renamed += static_cast<int>(pasted.renamed.size());
                EXPECT_EQ(pasted.renamed.isEmpty(), !newNames || std::ranges::all_of(copied.book.names, &Notebook::Named::supply)) << where;

                // What is there keeps its place, and nothing is brought that the design has.
                EXPECT_EQ(after.symbols->names().size(), to.n.design.symbols->names().size()) << where;
                QSet<QString> references;
                for (const Component& c : after.circuit.components) {
                    EXPECT_FALSE(references.contains(c.reference)) << where << ": " << c.reference.toStdString();
                    references.insert(c.reference);
                }
            }
        }
    }
    EXPECT_GT(components, 500);
    EXPECT_GT(renamed, 200);
}

// A copy in an empty design is the original.
TEST(BoardCircuitCopy, AnEmptyDesignGetsTheSameCircuit) {
    for (unsigned seed = 1; seed <= kSeeds; ++seed) {
        RandomCircuit from(seed);
        const Copied copied = someOf(from, 0, seed % 2);
        Design empty = newDesign({}, drawing::DraftingStandard::Iso);
        const Pasted pasted = pasteCircuit(empty, empty.circuit.pages.front().id, copied.excerpt, {});
        ASSERT_EQ(groupsOf(empty), copied.book.groups()) << "seed " << seed; // the references are free, so they are the same
        for (const Component& c : empty.circuit.components) {
            const Component& old = *component(from.n.design.circuit, pasted.components.key(c.id));
            EXPECT_EQ(std::tie(c.reference, c.symbol, c.value), std::tie(old.reference, old.symbol, old.value));
            EXPECT_TRUE(empty.symbols->find(c.symbol));
        }
    }
}

TEST(BoardCircuitCopy, TheClipboardAndUndoAndFilesKeepIt) {
    QTemporaryDir folder;
    ASSERT_TRUE(folder.isValid());
    for (unsigned seed = 1; seed <= 12; ++seed) {
        RandomCircuit from(seed), other(2000 + seed, 2);
        const Copied copied = someOf(from, 1, seed % 2);
        const std::optional<Design> carried = designFrom(plainTextOf(copied.excerpt)); // as the clipboard has it
        ASSERT_TRUE(carried);
        BoardDocument document("Copy", other.n.design);
        const Circuit before = document.circuit();
        Pasted pasted;
        ASSERT_TRUE(document.transact("Paste", [&](Design& d) {
            pasted = pasteCircuit(d, d.circuit.pages.front().id, *carried, {{on(0, 200)}, seed % 3 == 0});
            return true;
        }));
        const Groups expected = together(other.book, moved(copied.book, *carried, document.design(), pasted, 0, seed % 3 == 0)).groups();
        ASSERT_EQ(groupsOf(document.design()), expected) << "seed " << seed;
        document.undo();
        EXPECT_EQ(document.circuit(), before) << "seed " << seed;
        document.redo();
        EXPECT_EQ(groupsOf(document.design()), expected) << "seed " << seed;
        const std::optional<Design> back = designFrom(plainTextOf(document.design()));
        ASSERT_TRUE(back);
        EXPECT_EQ(groupsOf(*back), expected) << "seed " << seed;
    }
}

TEST(BoardCircuitCopy, NewNamesStayBesideTheOldOnes) {
    NetPage p;
    p.part("bus-chip", "U1", on(40, 30));
    p.bus({on(30, 18), on(30, 44)});
    p.label("D[0..7]", on(30, 44));
    p.bus({on(20, 50), on(30, 50)});
    p.label("I2C{SDA SCL}", on(30, 50));
    for (const auto& [name, pin] : {std::pair{"D3", "U1.4"}, {"I2C.SDA", "U1.9"}, {"RESET", "U1.10"}, {"KEY_", "U1.11"}, {"D_20", "U1.12"}}) {
        p.label(name, p.pin(pin));
    }
    p.supply("GND", p.pin("U1.16"), "ground");
    settle(p.design);
    const Design copied = excerpt(p.design, p.id(), electrical::idsOn(p.page()));
    const auto textsAfter = [&](Design& d, Point by) {
        const Pasted pasted = pasteCircuit(d, d.circuit.pages.front().id, copied, {{by}, true});
        QStringList texts;
        for (const electrical::Label& l : d.circuit.pages.front().labels) {
            if (pasted.items.contains(l.id)) {
                texts << l.text;
            }
        }
        texts.sort();
        return texts.join(' ').toStdString();
    };
    Design d = p.design;
    // D3 stays the fourth of the bus. "D_2_3", as D_23 could be the 24th signal of somebody's bus D_.
    EXPECT_EQ(textsAfter(d, on(0, 100)), "D_20_2 D_2_3 D_2_[0..7] I2C_2.SDA I2C_2{SDA SCL} KEY_2 RESET_2");
    EXPECT_EQ(textsAfter(d, on(60, 100)), "D_20_3 D_3_3 D_3_[0..7] I2C_3.SDA I2C_3{SDA SCL} KEY_3 RESET_3");
    // Only the ground is one.
    settle(d);
    for (const Net& net : d.circuit.nets) {
        EXPECT_EQ(net.pins.size(), net.name == "GND" ? 3 : 1) << net.name.toStdString();
    }
}

namespace {

// A block "Filter" with one resistor between its ports, drawn as the box "Left" and wired to R9.
NetPage withBlock(const QString& value = "1k") {
    NetPage p;
    const Block block{QUuid::createUuid(), "Filter"};
    p.design.circuit.blocks.append(block);
    p.part("resistor", "R9", on(20, 35));
    p.page().uses.append({QUuid::createUuid(), block.id, "Left", on(40, 30), on(10, 10), {{"IN", on(0, 5)}, {"OUT", on(10, 5)}}});
    p.wire({p.pin("R9.2"), on(40, 35)});
    p.next("Filter");
    p.page().block = block.id;
    p.part("resistor", "R1", on(20, 30), 0, value);
    p.label("IN", p.pin("R1.1"));
    p.label("OUT", p.pin("R1.2"));
    for (electrical::Label& l : p.page().labels) {
        l.port = true;
    }
    p.number = 0;
    settle(p.design);
    return p;
}

} // namespace

TEST(BoardCircuitCopy, BlocksComeAlongOnce) {
    const NetPage from = withBlock();
    const Page& page = from.design.circuit.pages.front();
    const Design copied = excerpt(from.design, page.id, electrical::idsOn(page));
    Design to = newDesign({}, drawing::DraftingStandard::Iso);
    const QUuid first = to.circuit.pages.front().id;
    Pasted pasted = pasteCircuit(to, first, copied, {});
    EXPECT_TRUE(pasted.notes.isEmpty()) << pasted.notes.join(" ").toStdString();
    EXPECT_EQ(groupsOf(to), (Groups{{"R9.2", "Left/R1.1"}}));
    ASSERT_EQ(to.circuit.pages.size(), 2);
    EXPECT_EQ(to.circuit.pages.at(1).name, "Filter");

    // Again: the block is there. The second box is another part of the board.
    pasted = pasteCircuit(to, first, copied, {{on(0, 40)}});
    EXPECT_EQ(to.circuit.pages.size(), 2);
    EXPECT_EQ(to.circuit.blocks.size(), 1);
    EXPECT_EQ(to.circuit.components.size(), 3); // R9, its copy and the one in the block
    const std::string copy = to.circuit.components.last().reference.toStdString();
    EXPECT_NE(copy, "R9");
    EXPECT_EQ(groupsOf(to), (Groups{{"R9.2", "Left/R1.1"}, {copy + ".2", "Left 2/R1.1"}}));

    // As the clipboard has it, into the design it is from, whose block somebody has changed since: the box shows it as it is now.
    Design changed = from.design;
    for (Component& c : changed.circuit.components) {
        c.value = c.reference == "R1" ? QString("2k2") : c.value;
    }
    pasted = pasteCircuit(changed, changed.circuit.pages.front().id, *designFrom(plainTextOf(copied)), {{on(0, 40)}});
    EXPECT_EQ(changed.circuit.blocks.size(), 1);
    EXPECT_EQ(changed.circuit.pages.size(), 2);
    EXPECT_EQ(pasted.notes.join(" ").toStdString(), "The block Filter was changed after this was copied. The box shows it as it is now.");

    // Another design has a block of that name with something else in it: both stay, and it is said.
    NetPage other = withBlock("47k");
    pasted = pasteCircuit(other.design, other.id(), copied, {{on(0, 40)}});
    ASSERT_EQ(other.design.circuit.blocks.size(), 2);
    EXPECT_EQ(other.design.circuit.blocks.at(1).name, "Filter (2)");
    EXPECT_EQ(pasted.notes.join(" ").toStdString(), "This design has another block called Filter. The copy brings its own as Filter (2).");
    QStringList values;
    for (const Component& c : other.design.circuit.components) {
        values << c.value;
    }
    values.sort();
    EXPECT_EQ(values.join(" ").toStdString(), "  1k 47k"); // two without a value, R9 and its copy

    // Into the page of the block itself it cannot go, but the rest does.
    Design own = from.design;
    pasted = pasteCircuit(own, own.circuit.pages.at(1).id, copied, {{on(0, 40)}});
    EXPECT_EQ(pasted.notes.join(" ").toStdString(), "The box Left was left out: this page belongs to its block, which cannot be inside itself.");
    EXPECT_TRUE(own.circuit.pages.at(1).uses.isEmpty());
    EXPECT_EQ(own.circuit.pages.at(1).symbols.size(), 2);
}

TEST(BoardCircuitCopy, OtherThingsOfTheSameNameAreSaidAndBothStay) {
    NetPage from;
    from.part("bus-chip", "U1", on(40, 30));
    from.label("SDA", from.pin("U1.1"));
    from.supply("+3V3", from.pin("U1.9"));
    settle(from.design);
    const Design copied = excerpt(from.design, from.id(), electrical::idsOn(from.page()));

    // There "bus-chip" is a thing with two pins, and U1 is taken.
    Design to = newDesign({}, drawing::DraftingStandard::Iso);
    const electrical::Symbol small = bench::boxOf("bus-chip", "U", {{"1", "A", electrical::PinKind::Passive, on(-2, 0)}, {"2", "B", electrical::PinKind::Passive, on(2, 0)}}, on(-1, -1), on(1, 1));
    to.keep(small);
    const Component there{.id = QUuid::createUuid(), .reference = "U1", .symbol = "bus-chip"};
    to.circuit.components.append(there);
    to.circuit.pages.front().symbols.append({QUuid::createUuid(), there.id, 1, {on(20, 20)}});
    addLabel(to, to.circuit.pages.front().id, on(18, 20), "SDA");
    settle(to);
    const Design before = to;
    const Pasted pasted = pasteCircuit(to, to.circuit.pages.front().id, copied, {{on(0, 60)}});
    settle(to);
    ASSERT_EQ(pasted.notes.size(), 1) << pasted.notes.join(" ").toStdString();
    const Component& copy = to.circuit.components.last();
    EXPECT_EQ(copy.reference, "U2");
    EXPECT_NE(copy.symbol, "bus-chip");
    EXPECT_EQ(pasted.notes.front().toStdString(), "This design has another symbol called bus-chip. The copy brings its own as " + copy.symbol.toStdString() + ".");
    EXPECT_EQ(to.symbols->find("bus-chip")->units.front().pins.size(), 2);
    EXPECT_EQ(to.symbols->find(copy.symbol)->units.front().pins.size(), 16);
    // SDA is one net now, and that is said too.
    EXPECT_EQ(groupsOf(to), (Groups{{"U1.1", "U2.1"}}));
    const QStringList said = joinedBy(before, to, copied, pasted);
    ASSERT_FALSE(said.isEmpty());
    EXPECT_EQ(said.front().toStdString(), "Joined with nets that are here: SDA.");
}

// What belongs to some symbols alone: a wire that goes on to another one is not copied, or it would end in nothing.
TEST(BoardCircuitCopy, WiresOfTheChosenSymbols) {
    NetPage p;
    const QUuid r1 = p.part("resistor", "R1", on(20, 30)), r2 = p.part("resistor", "R2", on(40, 30)), r3 = p.part("resistor", "R3", on(60, 30));
    p.wire({p.pin("R1.2"), p.pin("R2.1")});
    p.wire({p.pin("R2.2"), p.pin("R3.1")});
    p.wire({p.pin("R1.1"), p.pin("R1.1") + on(-4, 0)});
    p.label("IN", p.pin("R1.1") + on(-4, 0));
    p.wire({p.pin("R3.2"), p.pin("R3.2") + on(4, 0)});
    p.label("OUT", p.pin("R3.2") + on(4, 0));
    settle(p.design);
    const auto labels = [&](const QSet<QUuid>& ids) {
        const Design d = excerpt(p.design, p.id(), withWires(p.design, p.page(), ids));
        QStringList texts;
        for (const electrical::Label& l : d.circuit.pages.front().labels) {
            texts << l.text;
        }
        return texts.join(' ').toStdString() + " " + std::to_string(d.circuit.pages.front().lines.size());
    };
    EXPECT_EQ(labels({r1, r2}), "IN 2");
    EXPECT_EQ(labels({r2}), " 0");
    EXPECT_EQ(labels({r1, r2, r3}), "IN OUT 4");
}
