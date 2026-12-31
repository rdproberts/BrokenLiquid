// References by rule, and parts that are drawn in several pieces.

#include "bench/PartsFixture.h"
#include "board/BoardDocument.h"
#include "board/CircuitCopy.h"
#include "board/DesignFile.h"
#include "board/Numbering.h"
#include "board/Parts.h"
#include "board/Pieces.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <cmath>
#include <map>
#include <numbers>
#include <set>

using namespace bl;
using namespace bl::board;
using electrical::kGrid;
using electrical::PlacedSymbol;

namespace {

struct Rig {
    Design design = newDesign({}, drawing::DraftingStandard::Iso);
    QUuid put(const char* symbol, const QString& reference, int x, int y, int page = 0, int unit = 1, QUuid part = {}) {
        design.keep(*electrical::standardSymbols().find(QLatin1String(symbol)));
        if (part.isNull()) {
            part = QUuid::createUuid();
            design.circuit.components.append({.id = part, .reference = reference, .symbol = QLatin1String(symbol)});
        }
        design.circuit.pages[page].symbols.append({QUuid::createUuid(), part, unit, {{x * kGrid, y * kGrid}}});
        return part;
    }
    Component& part(const QUuid& id) { return *std::ranges::find(design.circuit.components, id, &Component::id); }
    void number(Renumber which = Renumber::All) { renumber(design.circuit, renumbered(design, which)); }
    QString of(const QUuid& id) const { return component(design.circuit, id)->reference; }
};

// Which pins are joined, by the parts' ids and not by their names.
std::set<std::set<std::tuple<QList<QUuid>, QUuid, QString>>> joined(const Circuit& circuit) {
    std::set<std::set<std::tuple<QList<QUuid>, QUuid, QString>>> all;
    for (const Net& net : circuit.nets) {
        std::set<std::tuple<QList<QUuid>, QUuid, QString>> pins;
        for (const PinRef& pin : net.pins) {
            pins.emplace(pin.path, pin.component, pin.number);
        }
        all.insert(std::move(pins));
    }
    return all;
}

QStringList allReferences(const Circuit& circuit) {
    QStringList all;
    for (const PartUse& use : usesOf(circuit)) {
        all << referenceOf(circuit, *use.component, use.path);
    }
    return all;
}

} // namespace

TEST(BoardNumbering, ByRowsAndByColumns) {
    Rig d;
    // Two rows, whose parts do not stand quite level.
    const QUuid c = d.put("resistor", "R9", 40, 81), a = d.put("resistor", "R8", 10, 80), b = d.put("resistor", "R7", 20, 82);
    const QUuid e = d.put("resistor", "R6", 30, 50), f = d.put("resistor", "R5", 10, 50), cap = d.put("capacitor", "C44", 5, 50);
    d.number();
    EXPECT_EQ((QStringList{d.of(a), d.of(b), d.of(c), d.of(f), d.of(e), d.of(cap)}), (QStringList{"R1", "R2", "R3", "R4", "R5", "C1"}));
    d.design.circuit.numbering.down = true;
    d.number();
    EXPECT_EQ((QStringList{d.of(a), d.of(f), d.of(b), d.of(e), d.of(c)}), (QStringList{"R1", "R2", "R3", "R4", "R5"}));
    d.design.circuit.numbering.first = 10;
    d.number();
    EXPECT_EQ(d.of(a), "R10");
}

TEST(BoardNumbering, LockedOnesOwnNamesAndNewOnes) {
    Rig d;
    const QUuid a = d.put("resistor", "R5", 10, 80), locked = d.put("resistor", "R1", 20, 80), own = d.put("connector-04", "MAINS", 30, 80);
    const QUuid placed = d.put("resistor", "R7", 5, 80), waiting = d.put("resistor", "R?", 40, 80), empty = d.put("capacitor", "", 50, 80);
    const QUuid twice = d.put("resistor", "r5", 60, 80), odd = d.put("connector-04", "J1A2", 70, 80);
    d.part(locked).locked = true;
    d.part(placed).fresh = true;
    EXPECT_EQ(doubledReferences(d.design.circuit), QStringList{"R5"}); // whatever the letters
    EXPECT_EQ(referenceProblems(d.design.circuit).size(), 4);
    Rig few = d;
    few.number(Renumber::New);
    EXPECT_EQ((QStringList{few.of(a), few.of(locked), few.of(own), few.of(odd)}), (QStringList{"R5", "R1", "MAINS", "J1A2"}));
    EXPECT_EQ((QStringList{few.of(placed), few.of(waiting), few.of(empty), few.of(twice)}), (QStringList{"R2", "R3", "C1", "r4"}));
    EXPECT_TRUE(referenceProblems(few.design.circuit).isEmpty());
    // They are not new any more.
    for (const Renumbered& part : renumbered(few.design, Renumber::New)) {
        EXPECT_FALSE(part.changes()) << part.before.toStdString();
    }
    d.number();
    EXPECT_EQ((QStringList{d.of(placed), d.of(a), d.of(locked), d.of(waiting), d.of(own), d.of(odd)}), (QStringList{"R2", "R3", "R1", "R4", "MAINS", "J1A2"}));
    // Two that are locked with one name keep it, and it is said.
    d.part(a).locked = d.part(locked).locked = true;
    d.part(a).reference = "R1";
    d.number();
    EXPECT_EQ(doubledReferences(d.design.circuit), QStringList{"R1"});
}

TEST(BoardNumbering, EachPageFromItsOwnStart) {
    Rig d;
    addPage(d.design, "Second");
    addPage(d.design, "Third");
    const QUuid a = d.put("resistor", "R1", 10, 80), b = d.put("resistor", "R2", 10, 80, 1), c = d.put("resistor", "R3", 20, 80, 1), e = d.put("resistor", "R4", 10, 80, 2);
    // A part of several pieces counts where the first of them is.
    const QUuid u = d.put("opamp-dual", "U1", 30, 80, 2, 2);
    d.put("opamp-dual", {}, 50, 80, 1, 1, u);
    d.design.circuit.numbering.byPage = true;
    d.number();
    EXPECT_EQ((QStringList{d.of(a), d.of(b), d.of(c), d.of(e), d.of(u)}), (QStringList{"R101", "R201", "R202", "R301", "U201"}));
    d.design.circuit.numbering.pages.insert(d.design.circuit.pages[2].id, 7);
    d.number();
    EXPECT_EQ(d.of(e), "R7");
    // The next one that is placed follows its page.
    EXPECT_EQ(nextReference(d.design.circuit, "R", d.design.circuit.pages[1].id), "R203");
    EXPECT_EQ(nextReference(d.design.circuit, "R", d.design.circuit.pages[2].id), "R8");
}

TEST(BoardNumbering, OnlyNamesChange) {
    for (unsigned seed = 1; seed <= 25; ++seed) {
        SCOPED_TRACE(seed);
        Design design = bench::partsDesign(120, seed);
        design.circuit.numbering.down = seed % 2;
        design.circuit.numbering.byPage = seed % 3 == 0;
        const auto before = joined(design.circuit);
        ASSERT_GT(before.size(), 20u);
        Design after = design;
        const auto parts = renumbered(design, Renumber::All);
        ASSERT_EQ(parts.size(), usesOf(design.circuit).size());
        renumber(after.circuit, parts);
        QHash<QUuid, QUuid> replaced = settle(after).replaced;
        EXPECT_TRUE(replaced.isEmpty());
        EXPECT_EQ(joined(after.circuit), before);
        EXPECT_EQ(after.circuit.nets, design.circuit.nets); // with their ids and names
        EXPECT_EQ(after.layout, design.layout);
        EXPECT_EQ(after.circuit.pages, design.circuit.pages);
        ASSERT_EQ(after.circuit.components.size(), design.circuit.components.size());
        for (qsizetype i = 0; i < design.circuit.components.size(); ++i) {
            const Component& was = design.circuit.components.at(i);
            Component now = after.circuit.components.at(i);
            if (was.locked || prefixOf(design, was).isEmpty()) {
                EXPECT_EQ(now.reference, was.reference);
                EXPECT_EQ(now.references, was.references);
            }
            now.reference = was.reference, now.references = was.references, now.fresh = was.fresh;
            EXPECT_EQ(now, was);
        }
        // Nothing has the name of another, but for what was locked so.
        std::map<QString, int> free, kept;
        for (const Renumbered& part : parts) {
            ++(part.kept ? kept : free)[part.after.toCaseFolded()];
        }
        for (const auto& [name, count] : free) {
            EXPECT_TRUE(count == 1 && !kept.contains(name)) << name.toStdString();
        }
        // The numbers go up without gaps but for the ones that are kept, and doing it again changes nothing.
        Design again = after;
        for (const Renumbered& part : renumbered(after, Renumber::All)) {
            EXPECT_FALSE(part.changes()) << part.before.toStdString() << " to " << part.after.toStdString();
        }
        // Numbering the new ones leaves the others alone.
        Design some = design;
        const auto few = renumbered(design, Renumber::New);
        renumber(some.circuit, few);
        for (const Renumbered& part : few) {
            const Component& c = *component(design.circuit, part.component);
            if (part.changes() && !c.fresh && part.path.isEmpty() && !c.reference.endsWith(u'?')) {
                EXPECT_GT(allReferences(design.circuit).count(c.reference), 1) << c.reference.toStdString();
            }
        }
        EXPECT_EQ(some.layout, design.layout);
    }
}

TEST(BoardNumbering, EachUseOfABlockHasItsOwn) {
    Rig d;
    const Block block{QUuid::createUuid(), "Channel"};
    d.design.circuit.blocks.append(block);
    addPage(d.design, "Channel");
    d.design.circuit.pages[1].block = block.id;
    const QUuid left = QUuid::createUuid(), right = QUuid::createUuid();
    d.design.circuit.pages[0].uses.append({left, block.id, "Left", {0, 0}, {kGrid, kGrid}, {}});
    d.design.circuit.pages[0].uses.append({right, block.id, "Right", {0, 0}, {kGrid, kGrid}, {}});
    const QUuid outside = d.put("resistor", "R1", 10, 80), a = d.put("resistor", "R1", 10, 80, 1), b = d.put("resistor", "R2", 20, 80, 1);
    // Told apart by the names of the boxes they need no other ones, unless all are numbered.
    for (const Renumbered& part : renumbered(d.design, Renumber::New)) {
        EXPECT_FALSE(part.changes()) << part.before.toStdString();
    }
    EXPECT_TRUE(doubledReferences(d.design.circuit).isEmpty());
    d.number();
    EXPECT_EQ(d.of(outside), "R1");
    const Circuit& circuit = d.design.circuit;
    const auto of = [&](const QUuid& id, const QUuid& use) { return referenceOf(circuit, *component(circuit, id), {use}); };
    EXPECT_EQ((QStringList{of(a, left), of(b, left), of(a, right), of(b, right)}), (QStringList{"R2", "R3", "R4", "R5"}));
    EXPECT_EQ(d.of(a), "R2"); // as the block's page shows it
    EXPECT_TRUE(doubledReferences(circuit).isEmpty());
    // Another use of the block has none yet: that is new.
    Design more = d.design;
    const QUuid third = QUuid::createUuid();
    more.circuit.pages[0].uses.append({third, block.id, "Third", {0, 0}, {kGrid, kGrid}, {}});
    renumber(more.circuit, renumbered(more, Renumber::New));
    EXPECT_EQ(referenceOf(more.circuit, *component(more.circuit, a), {third}), "R6");
    EXPECT_EQ(referenceOf(more.circuit, *component(more.circuit, a), {right}), "R4");
    // A name that is typed is the first use's, and the others keep theirs.
    rename(d.design.circuit, a, "R40");
    EXPECT_EQ((QStringList{of(a, left), of(a, right), d.of(a)}), (QStringList{"R40", "R4", "R40"}));
}

TEST(BoardNumbering, ThroughUndoAndTheFile) {
    Design design = bench::partsDesign(60, 4);
    design.circuit.components[3].alternatives = QList<MakerNumber>{};
    design.circuit.numbering = {.down = true, .first = 5, .byPage = true, .pages = {{design.circuit.pages.front().id, 40}}};
    design.list = {{"references", "quantity", "Tolerance"}, false};
    design.circuit.pages.front().tables.append({QUuid::createUuid(), {10 * kGrid, 90 * kGrid}});
    BoardDocument document("Numbers", design);
    ASSERT_TRUE(document.transact("Number Components", [](Design& d) {
        renumber(d.circuit, renumbered(d, Renumber::All));
        return true;
    }));
    const Design numbered = document.design();
    EXPECT_FALSE(sameInput(numbered, design));
    document.undo();
    EXPECT_TRUE(sameInput(document.design(), design));
    document.redo();
    EXPECT_TRUE(sameInput(document.design(), numbered));
    const QTemporaryDir folder;
    for (const bool plain : {false, true}) {
        const QString path = folder.filePath("numbers.blpcb");
        ASSERT_TRUE(saveDesign(numbered, path, nullptr, {}, plain));
        const LoadedDesign loaded = loadDesign(path);
        ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
        EXPECT_TRUE(sameInput(loaded.design, numbered));
        EXPECT_EQ(plainTextOf(loaded.design), plainTextOf(numbered));
    }
    // What stands in the file has to make sense.
    for (const auto& [good, bad] : {std::pair("\"first\": 5", "\"first\": -5"), std::pair("\"first\": 5", "\"first\": \"x\"")}) {
        QByteArray text = plainTextOf(numbered);
        ASSERT_TRUE(text.contains(good));
        EXPECT_FALSE(designFrom(text.replace(good, bad)));
    }
}

TEST(BoardNumbering, PlacingAndCopying) {
    Rig d;
    const QUuid a = d.put("resistor", "R1", 10, 80), b = d.put("resistor", "R2", 20, 80);
    d.part(a).locked = d.part(b).locked = true;
    const QUuid page = d.design.circuit.pages.front().id;
    const Design copied = excerpt(d.design, page, electrical::idsOn(d.design.circuit.pages.front()));
    paste(d.design, page, copied, {{0, -10 * kGrid}});
    ASSERT_EQ(d.design.circuit.components.size(), 4);
    const Component& next = d.design.circuit.components.at(2);
    EXPECT_EQ(next.reference, "R3");
    EXPECT_TRUE(next.fresh);
    EXPECT_FALSE(next.locked); // that was said of the other one
    // Cut and put down again it is the same part.
    erase(d.design, page, electrical::idsOn(d.design.circuit.pages.front()));
    paste(d.design, page, copied, {});
    EXPECT_EQ(d.design.circuit.components.front().reference, "R1");
    EXPECT_TRUE(d.design.circuit.components.front().locked);
}

// --- pieces --------------------------------------------------------------------------------------------

namespace {
struct Gates : Rig {
    QUuid u1 = put("gate-nand-quad", "U1", 20, 80), u2;
    Gates() {
        put("gate-nand-quad", {}, 40, 80, 0, 2, u1);
        put("gate-nand-quad", {}, 60, 80, 0, 5, u1); // the supply pins
        u2 = put("gate-nand-quad", "U2", 20, 40);
    }
    QUuid symbol(int i) const { return design.circuit.pages.front().symbols.at(i).id; }
};
} // namespace

TEST(BoardPieces, WhatIsPlacedAndWhatIsNot) {
    Gates d;
    EXPECT_EQ(piecesOf(d.design, d.u1).size(), 5u);
    EXPECT_EQ(freePieces(d.design, d.u1), (QList<int>{3, 4}));
    EXPECT_EQ(freePieces(d.design, d.u2), (QList<int>{2, 3, 4, 5}));
    EXPECT_EQ(waitingPieces(d.design).size(), 2u);
    EXPECT_EQ(nameOf(d.design, d.part(d.u1), 3), "U1C");
    EXPECT_EQ(nameOf(d.design, d.part(d.u1), 5), "U1E Supply");
    EXPECT_EQ(nameOf(d.design, d.part(d.put("resistor", "R1", 5, 5)), 1), "R1");
}

TEST(BoardPieces, SwappingKeepsTheWires) {
    Gates d;
    const auto wire = [&](int symbol, int pin, int dx) {
        const PlacedSymbol& s = d.design.circuit.pages.front().symbols.at(symbol);
        const Point at = s.pose.apply(d.design.symbols->pins("gate-nand-quad", s.unit)[static_cast<std::size_t>(pin)].at);
        d.design.circuit.pages.front().lines.append({QUuid::createUuid(), at, at + Point{dx * kGrid, 0}});
        d.design.circuit.pages.front().labels.append({.id = QUuid::createUuid(), .at = at, .text = QStringLiteral("S%1_%2").arg(symbol).arg(pin)});
    };
    wire(0, 0, -2), wire(1, 0, -2), wire(3, 0, -2);
    settle(d.design);
    const auto pin = [&](const char* net) {
        const auto it = std::ranges::find(d.design.circuit.nets, QLatin1String(net), &Net::name);
        return it == d.design.circuit.nets.end() || it->pins.size() != 1 ? QString()
                                                                         : component(d.design.circuit, it->pins[0].component)->reference + "." + it->pins[0].number;
    };
    const QString first = pin("S0_0"), second = pin("S1_0"), other = pin("S3_0");
    ASSERT_FALSE(first.isEmpty() || second.isEmpty() || other.isEmpty());
    // Two gates of one chip: the wires are where they were, and meet the other gate's pins.
    const Design before = d.design;
    EXPECT_EQ(swapsFor(d.design, d.symbol(0)).size(), 3u + 4u); // the gates, not the supply pins
    ASSERT_EQ(swapPieces(d.design, d.symbol(0), {d.u1, 2, {}, {}}).problem, QString());
    settle(d.design);
    EXPECT_EQ((QStringList{pin("S0_0"), pin("S1_0"), pin("S3_0")}), (QStringList{second, first, other}));
    ASSERT_EQ(swapPieces(d.design, d.symbol(0), {d.u1, 1, {}, {}}).problem, QString());
    EXPECT_EQ(d.design.circuit.pages, before.circuit.pages);
    // Of two chips.
    ASSERT_EQ(swapPieces(d.design, d.symbol(0), {d.u2, 1, {}, {}}).problem, QString());
    settle(d.design);
    EXPECT_EQ((QStringList{pin("S0_0"), pin("S1_0"), pin("S3_0")}), (QStringList{other, second, first}));
    // With one that is not drawn yet: it takes the place. A part nothing is left of is gone, and that is said.
    const Swapped done = swapPieces(d.design, d.symbol(0), {d.u1, 4, {}, {}});
    EXPECT_EQ(done.problem, QString());
    EXPECT_EQ(done.leftOver, QStringList{"U2"});
    EXPECT_FALSE(component(d.design.circuit, d.u2));
    // Never the supply pins with a gate, nor another kind of part.
    d.put("opamp-dual", "U3", 60, 20);
    const Design now = d.design;
    EXPECT_NE(swapPieces(d.design, d.symbol(1), {d.u1, 5, {}, {}}).problem, QString());
    EXPECT_NE(swapPieces(d.design, d.symbol(1), {d.design.circuit.components.back().id, 1, {}, {}}).problem, QString());
    // The same symbol, but another chip: its gate would stand in the circuit of this one.
    d.put("gate-nand-quad", "U4", 90, 20);
    const QUuid u4 = d.design.circuit.components.back().id;
    const auto offers = [&](const QUuid& id) {
        const auto all = swapsFor(d.design, d.symbol(1));
        return std::ranges::find(all, id, &SymbolPiece::component) != all.end();
    };
    EXPECT_TRUE(offers(u4));
    d.design.circuit.components.back().partNumber = "CT-132";
    EXPECT_FALSE(offers(u4));
    EXPECT_NE(swapPieces(d.design, d.symbol(1), {u4, 1, {}, {}}).problem, QString());
    d.design.circuit.components.removeLast();
    d.design.circuit.pages.front().symbols.removeLast();
    EXPECT_NE(swapPieces(d.design, d.symbol(1), {d.u1, 2, {}, {}}).problem + swapPieces(d.design, d.symbol(1), {QUuid::createUuid(), 1, {}, {}}).problem, QString());
    EXPECT_TRUE(sameInput(d.design, now));
}

TEST(BoardNumbering, ReferencesOfTurnedPartsStandUpright) {
    Rig d;
    const QUuid id = d.put("resistor", "R1", 10, 10);
    d.part(id).footprint = "Chip";
    Footprint chip{.name = "Chip"};
    const planar::Point at{1'000'000, 2'000'000};
    for (const double angle : {0.0, 90.0}) {
        chip.prints << Print{{LayerKind::Silkscreen}, PrintText{at, "{reference}", 1'000'000, 150'000, angle}};
    }
    chip.prints << Print{{LayerKind::Silkscreen}, PrintText{at, "+", 1'000'000, 150'000}};
    d.design.footprints.insert(chip.name, std::make_shared<const Footprint>(chip));
    const Parts parts(d.design);
    for (const bool bottom : {false, true}) {
        for (int angle = 0; angle < 360; angle += 15) {
            const Placement placed{.id = QUuid::createUuid(), .component = id, .place = {{5'000'000, 0}, static_cast<double>(angle), bottom}};
            const std::vector<Print> prints = parts.prints(placed);
            ASSERT_EQ(prints.size(), 3u);
            for (int i = 0; i < 2; ++i) {
                const auto& text = std::get<PrintText>(prints[i].shape);
                EXPECT_EQ(text.text, "R1");
                EXPECT_EQ(text.at, placed.place.apply(at));
                // The way it is read, by whoever looks at that side: a mirrored text runs the other way, and so does what is
                // seen from below.
                const double a = text.angle * std::numbers::pi / 180.0, along = std::cos(a), up = bottom ? -std::sin(a) : std::sin(a);
                EXPECT_TRUE(along > 1e-9 || (std::abs(along) <= 1e-9 && up > 0)) << angle << " " << bottom << " " << text.angle;
            }
            // Marks belong to their place on the part, and turn with it.
            EXPECT_EQ(std::get<PrintText>(prints[2].shape).angle, turnOf(angle));
        }
    }
}

TEST(BoardPieces, CopiedDeletedAndUndone) {
    Gates d;
    BoardDocument document("Gates", d.design);
    const QUuid page = d.design.circuit.pages.front().id;
    const QSet<QUuid> whole{d.symbol(0), d.symbol(1), d.symbol(2)};
    // A copy of all pieces is one part again, with the same ones missing.
    ASSERT_TRUE(document.transact("Copy", [&](Design& x) { return !paste(x, page, excerpt(x, page, whole), {{0, -20 * kGrid}}).isEmpty(); }));
    ASSERT_EQ(document.circuit().components.size(), 3);
    const Component copy = document.circuit().components.back();
    EXPECT_EQ(copy.reference, "U3");
    EXPECT_EQ(freePieces(document.design(), copy.id), (QList<int>{3, 4}));
    // One piece less: the part stays. With the last one it goes.
    ASSERT_TRUE(document.transact("Delete", [&](Design& x) { return erase(x, page, {d.symbol(0)}); }));
    EXPECT_EQ(freePieces(document.design(), d.u1), (QList<int>{1, 3, 4}));
    ASSERT_TRUE(document.transact("Delete", [&](Design& x) { return erase(x, page, {d.symbol(1), d.symbol(2)}); }));
    EXPECT_FALSE(component(document.circuit(), d.u1));
    document.undo();
    EXPECT_EQ(freePieces(document.design(), d.u1), (QList<int>{1, 3, 4}));
    document.undo();
    document.undo();
    EXPECT_TRUE(sameInput(document.design(), d.design));
    document.redo();
    EXPECT_EQ(freePieces(document.design(), copy.id), (QList<int>{3, 4}));
}
