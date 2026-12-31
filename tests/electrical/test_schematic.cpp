// The pages of a circuit: what is done with the things on them, and how they are shown.

#include "bench/LibraryFixture.h"
#include "bench/SchematicFixture.h"
#include "board/CircuitCopy.h"
#include "board/Component.h"
#include "board/DesignFile.h"
#include "drawing/Output.h"

#include <QFile>
#include <QTemporaryDir>
#include <gtest/gtest.h>

#include <set>

using namespace bl;
using namespace bl::board;
using electrical::kGrid;
using electrical::PlacedSymbol;
using electrical::Pose;
using electrical::SymbolStyle;

namespace {

using bench::needFonts;

Point at(int x, int y) { return {x * kGrid, y * kGrid}; }
drawing::P2 mm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

// A page with one of everything: two resistors joined by a wire, a dual amplifier, a label, a supply and the box of a block.
struct Sample {
    Design design = newDesign({}, drawing::DraftingStandard::Iso);
    QUuid page = design.circuit.pages.front().id;
    QUuid r1, r2, one, two, wire, label, supply, mark, box;

    QUuid put(const char* symbol, const char* reference, Point where, int unit = 1, QUuid part = {}) {
        const electrical::Symbol& s = *electrical::standardSymbols().find(QLatin1String(symbol));
        if (!design.symbols->find(s.name)) {
            design.keep(s);
        }
        if (part.isNull()) {
            part = QUuid::createUuid();
            design.circuit.components.append({.id = part, .reference = reference, .value = "10k", .symbol = s.name});
        }
        design.circuit.pages.front().symbols.append({QUuid::createUuid(), part, unit, {where}});
        return design.circuit.pages.front().symbols.back().id;
    }
    Sample() {
        r1 = put("resistor", "R1", at(20, 30));
        r2 = put("resistor", "R2", at(30, 30));
        one = put("opamp-dual", "U1", at(20, 50));
        two = put("opamp-dual", "U1", at(40, 50), 2, design.circuit.components.back().id);
        design.keep(*electrical::standardSymbols().find(QStringLiteral("ground")));
        Page& on = design.circuit.pages.front();
        const auto pins = design.symbols->pins(QStringLiteral("resistor"), 1);
        on.lines.append({wire = QUuid::createUuid(), on.symbols[0].pose.apply(pins.back().at), on.symbols[1].pose.apply(pins.front().at)});
        on.labels.append({.id = label = QUuid::createUuid(), .at = on.lines[0].from, .text = "OUT"});
        on.supplies.append({supply = QUuid::createUuid(), "GND", "ground", {at(18, 20)}});
        on.openMarks.append({mark = QUuid::createUuid(), at(50, 50)});
        const Block block{.id = QUuid::createUuid(), .name = "Filter"};
        design.circuit.blocks.append(block);
        design.circuit.pages.append({.id = QUuid::createUuid(), .name = "Filter", .block = block.id});
        design.circuit.pages.front().uses.append({.id = box = QUuid::createUuid(), .block = block.id, .name = "Left", .at = at(60, 30), .size = at(10, 8)});
    }
    Page& on() { return design.circuit.pages.front(); }
    const PlacedSymbol& symbol(const QUuid& id) { return *std::ranges::find(on().symbols, id, &PlacedSymbol::id); }
};

const drawing::Label* label(const std::vector<drawing::Item>& items, const QUuid& id) {
    for (const drawing::Item& item : items) {
        if (const auto* l = std::get_if<drawing::Label>(&item.shape); l && item.owner == id) {
            return l;
        }
    }
    return nullptr;
}

// The board of a circuit, by what is on its nets: not which ids they have.
std::set<std::set<QString>> netsOf(Design design) {
    settle(design);
    std::set<std::set<QString>> all;
    for (const Net& net : design.circuit.nets) {
        std::set<QString> pins;
        for (const PinRef& pin : net.pins) {
            pins.insert(component(design.circuit, pin.component)->reference + "." + pin.number);
        }
        all.insert(pins);
    }
    return all;
}

} // namespace

TEST(BoardPages, TurningFourTimesAndMirroringTwiceChangesNothing) {
    Sample s;
    const Design before = s.design;
    const QSet<QUuid> all = electrical::idsOn(s.on());
    ASSERT_EQ(all.size(), 9);
    const Point middle = middleOf(s.design, s.page, all);
    EXPECT_EQ(middle.x % kGrid, 0);
    EXPECT_EQ(middle.y % kGrid, 0);
    const auto nets = netsOf(s.design);
    for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(transform(s.design, s.page, all, electrical::about(middle, 1, false)));
        EXPECT_EQ(netsOf(s.design), nets) << "after " << i + 1 << " turns";
        EXPECT_EQ(middleOf(s.design, s.page, all), middle);
    }
    EXPECT_EQ(s.on(), before.circuit.pages.front());
    // Whatever is taken, and wherever its middle lies between the points of the grid.
    for (const QSet<QUuid>& some : {QSet<QUuid>{s.r1, s.r2}, {s.r1, s.one}, {s.r2, s.one, s.wire}, {s.r1, s.supply}, {s.r1, s.mark}, {s.box, s.r1}, {s.one, s.two}, {s.wire}, {s.box}}) {
        for (const Point by : {at(0, 0), at(1, 0), at(0, 1), at(1, 1)}) {
            transform(s.design, s.page, all, {by});
            const Page start = s.on();
            for (int i = 0; i < 4; ++i) { // as the key does it: about the middle there is each time
                ASSERT_TRUE(transform(s.design, s.page, some, electrical::about(middleOf(s.design, s.page, some), 1, false)));
            }
            EXPECT_EQ(s.on(), start);
            for (int i = 0; i < 2; ++i) {
                ASSERT_TRUE(transform(s.design, s.page, some, electrical::about(middleOf(s.design, s.page, some), 0, true)));
            }
            EXPECT_EQ(s.on(), start);
        }
    }
    s.design = before;
    ASSERT_TRUE(transform(s.design, s.page, all, electrical::about(middle, 0, true)));
    EXPECT_NE(s.on(), before.circuit.pages.front());
    EXPECT_EQ(netsOf(s.design), nets);
    ASSERT_TRUE(transform(s.design, s.page, all, electrical::about(middle, 0, true)));
    EXPECT_EQ(s.on(), before.circuit.pages.front());
    // A single symbol stays where it is.
    ASSERT_TRUE(transform(s.design, s.page, {s.r1}, electrical::about(middleOf(s.design, s.page, {s.r1}), 1, false)));
    EXPECT_EQ(s.symbol(s.r1).pose, (Pose{at(20, 30), 1}));
    EXPECT_FALSE(transform(s.design, s.page, {QUuid::createUuid()}, {at(1, 1)}));
    EXPECT_FALSE(transform(s.design, QUuid::createUuid(), all, {at(1, 1)}));
}

TEST(BoardPages, ATextMovesAloneAndTurnsWithItsSymbol) {
    needFonts();
    Sample s;
    const QUuid value = electrical::textId(s.r1, "value"), other = electrical::textId(s.r1, "reference");
    const auto drawnAt = [&](const QUuid& id) { return label(itemsOf(s.design, s.on(), SymbolStyle::Iec), id)->at; };
    const drawing::P2 before = drawnAt(value), name = drawnAt(other);
    ASSERT_EQ(textOf(s.design, s.on(), value)->field, "value");
    EXPECT_EQ(textOf(s.design, s.on(), value)->symbol, s.r1);
    EXPECT_FALSE(textOf(s.design, s.on(), s.r1));
    ASSERT_TRUE(transform(s.design, s.page, {value}, {{3'000'000, -2'000'000}}));
    drawing::P2 now = drawnAt(value);
    EXPECT_NEAR(now.x, before.x + 3, 1e-6);
    EXPECT_NEAR(now.y, before.y - 2, 1e-6);
    EXPECT_EQ(s.symbol(s.r1).pose, Pose{at(20, 30)});
    EXPECT_NEAR(drawnAt(other).x, name.x, 1e-9);
    // Along with its symbol it moves once, not twice.
    ASSERT_TRUE(transform(s.design, s.page, {s.r1, value}, {at(2, 0)}));
    EXPECT_NEAR(drawnAt(value).x, now.x + 2 * 2.54, 1e-6);
    // Four turns bring it back.
    now = drawnAt(value);
    for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(transform(s.design, s.page, {s.r1}, electrical::about(s.symbol(s.r1).pose.at, 1, false)));
    }
    EXPECT_NEAR(drawnAt(value).x, now.x, 1e-6);
    EXPECT_NEAR(drawnAt(value).y, now.y, 1e-6);
    // Deleting it puts it back beside the symbol.
    ASSERT_TRUE(erase(s.design, s.page, {value}));
    EXPECT_NEAR(drawnAt(value).x, before.x + 2 * 2.54, 1e-6);
    EXPECT_FALSE(erase(s.design, s.page, {value}));
    EXPECT_EQ(s.design.circuit.components.size(), 3);
    // Kept in the file.
    transform(s.design, s.page, {value}, {{1'500'000, 0}});
    const auto read = designFrom(plainTextOf(s.design));
    ASSERT_TRUE(read);
    EXPECT_EQ(read->circuit.pages, s.design.circuit.pages);
    EXPECT_FALSE(designFrom("{}"));
    EXPECT_FALSE(designFrom("no circuit"));
}

TEST(BoardPages, CopiesAreTheSameCircuitWithOtherReferences) {
    Sample s;
    const auto nets = netsOf(s.design);
    const QSet<QUuid> all = electrical::idsOn(s.on());
    const Design copied = excerpt(s.design, s.page, all);
    EXPECT_EQ(copied.circuit.components.size(), 3);
    EXPECT_EQ(copied.symbols->names(), s.design.symbols->names());

    // Into the same design: new ids everywhere, the next references, both units of the amplifier one component.
    const QList<QUuid> made = paste(s.design, s.page, copied, {at(0, 40)});
    ASSERT_EQ(made.size(), all.size());
    EXPECT_EQ(electrical::idsOn(s.on()).size(), 2 * all.size());
    QStringList references;
    for (const Component& c : s.design.circuit.components) {
        references << c.reference;
    }
    EXPECT_EQ(references, (QStringList{"R1", "R2", "U1", "R3", "R4", "U2"}));
    EXPECT_EQ(s.on().uses.back().name, "Left 2");
    const Page added = electrical::only(s.on(), {made.begin(), made.end()});
    EXPECT_EQ(added.symbols[2].part, added.symbols[3].part);
    EXPECT_EQ(added.symbols[0].pose.at, at(20, 70));

    // Into an empty design: the same references and nets, and everything it is made of, the block with its page too.
    Design other = newDesign({}, drawing::DraftingStandard::Ansi);
    const QUuid page = other.circuit.pages.front().id;
    EXPECT_EQ(paste(other, page, *designFrom(plainTextOf(copied)), {}).size(), all.size());
    EXPECT_EQ(netsOf(other), nets);
    EXPECT_EQ(other.circuit.components.size(), 3);
    EXPECT_EQ(other.symbols->names(), s.design.symbols->names());
    ASSERT_EQ(other.circuit.blocks.size(), 1);
    EXPECT_EQ(other.circuit.blocks.front().name, "Filter");
    ASSERT_EQ(other.circuit.pages.size(), 2);
    EXPECT_EQ(other.circuit.pages.back().block, other.circuit.blocks.front().id);

    // A box through a file, as the clipboard has it.
    EXPECT_EQ(paste(s.design, s.page, *designFrom(plainTextOf(copied)), {at(0, 80)}).size(), all.size());
    EXPECT_EQ(s.on().uses.back().name, "Left 3");
    EXPECT_EQ(s.design.circuit.blocks.size(), 1);

    // A block does not go into itself.
    const QUuid inner = s.design.circuit.pages.back().id;
    EXPECT_TRUE(paste(s.design, inner, excerpt(s.design, s.page, {s.box}), {}).isEmpty());
    EXPECT_FALSE(paste(s.design, inner, excerpt(s.design, s.page, {s.r1}), {}).isEmpty());
    EXPECT_TRUE(paste(s.design, QUuid::createUuid(), copied, {}).isEmpty());
}

TEST(BoardPages, ComponentsBringTheirPartAndFootprint) {
    Sample s;
    const auto whole = bench::resistorFamily();
    const Component& placed = take(s.design, whole, "4k7", {});
    const QUuid part = placed.id;
    const QString footprint = placed.footprint;
    s.on().symbols.append({QUuid::createUuid(), part, 1, {at(10, 10)}});
    const Design copied = excerpt(s.design, s.page, {s.on().symbols.back().id});
    EXPECT_EQ(copied.parts.size(), 1);
    EXPECT_EQ(copied.footprints.size(), 1);

    // Where another footprint has the name, the copy gets one of its own, and its component knows.
    Design other = newDesign({}, drawing::DraftingStandard::Iso);
    Footprint clash = *s.design.footprints.value(footprint);
    clash.pads.removeLast();
    other.keep(clash);
    ASSERT_EQ(paste(other, other.circuit.pages.front().id, copied, {}).size(), 1);
    const Component& c = other.circuit.components.front();
    EXPECT_EQ(c.value, "4k7");
    EXPECT_NE(c.footprint, footprint);
    EXPECT_EQ(other.footprints.value(c.footprint)->pads.size(), clash.pads.size() + 1);
    EXPECT_TRUE(other.parts.value(c.part)->choice(c.footprint));
    // Again: nothing is there twice.
    paste(other, other.circuit.pages.front().id, copied, {at(5, 5)});
    EXPECT_EQ(other.footprints.size(), 2);
    EXPECT_EQ(other.parts.size(), 1);
    EXPECT_NE(other.circuit.components.back().reference, c.reference);
}

TEST(BoardPages, DeletingTakesComponentsThatAreDrawnNowhereElse) {
    Sample s;
    ASSERT_TRUE(erase(s.design, s.page, {s.one, s.r1}));
    EXPECT_FALSE(component(s.design.circuit, s.design.circuit.components.front().id)->reference == "R1");
    EXPECT_EQ(s.design.circuit.components.size(), 2) << "the amplifier has another unit";
    ASSERT_TRUE(erase(s.design, s.page, {s.two, s.wire, s.box}));
    EXPECT_EQ(s.design.circuit.components.size(), 1);
    EXPECT_TRUE(s.on().lines.isEmpty() && s.on().uses.isEmpty());
    EXPECT_EQ(s.on().labels.size(), 1);
    EXPECT_FALSE(erase(s.design, s.page, {s.two}));
}

TEST(BoardPages, OrderPaperAndUndo) {
    needFonts();
    BoardDocument document("Board", newDesign({UnitSystem::Inch}, drawing::DraftingStandard::Ansi));
    QUuid second, third;
    document.transact("New Page", [&](Design& d) {
        EXPECT_EQ(d.drafting.symbols, SymbolStyle::Ansi);
        EXPECT_EQ(d.circuit.pages.front().paper, drawing::Paper::AnsiB);
        d.circuit.pages.front().portrait = true;
        second = addPage(d, "Second");
        return true;
    });
    document.transact("New Page", [&](Design& d) { return third = addPage(d, "Third"), true; });
    EXPECT_TRUE(document.circuit().pages.back().portrait) << "like the last one";
    ASSERT_TRUE(document.transact("Move Page", [&](Design& d) { return movePage(d.circuit, third, 0); }));
    EXPECT_EQ(pageAt(document.circuit(), third), 0);
    EXPECT_EQ(pageAt(document.circuit(), second), 2);
    EXPECT_FALSE(document.transact("Move Page", [&](Design& d) { return movePage(d.circuit, third, -1) || movePage(d.circuit, third, 3) || movePage(d.circuit, third, 0); }));
    document.undo();
    EXPECT_EQ(pageAt(document.circuit(), third), 2);

    // The title block knows the page's name, its number and what all pages say.
    document.transact("Edit Title Block", [](Design& d) { return d.drafting.title = {{"Title", "Bench Supply"}}, true; });
    const QString svg = QString::fromUtf8(drawing::svgOf(displayOf(document.design(), 1, "supply")));
    for (const char* text : {"Second", "2 / 3", "Bench Supply", "supply"}) {
        EXPECT_TRUE(svg.contains(QLatin1String(text))) << text;
    }

    // Both kinds of file keep it.
    QTemporaryDir folder;
    for (const bool plainText : {false, true}) {
        QString error;
        const QString file = folder.filePath(plainText ? "text.blpcb" : "board.blpcb");
        ASSERT_TRUE(saveDesign(document.design(), file, &error, {}, plainText)) << error.toStdString();
        const LoadedDesign loaded = loadDesign(file);
        ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
        EXPECT_EQ(loaded.design.drafting, document.design().drafting);
        EXPECT_EQ(loaded.design.circuit.pages, document.circuit().pages);
    }
}

TEST(BoardPages, ThePageLooksAsApproved) {
    Sample s;
    s.design.drafting.title = {{"Title", "Sample"}, {"DrawnBy", "Contoso"}};
    transform(s.design, s.page, {s.r2}, electrical::about(s.symbol(s.r2).pose.at, 1, false));
    transform(s.design, s.page, {s.two}, electrical::about(s.symbol(s.two).pose.at, 0, true));
    transform(s.design, s.page, {electrical::textId(s.r1, "value")}, {{-8'000'000, 2'000'000}});
    s.on().paper = drawing::Paper::A4;
    for (const auto& [style, name] : {std::pair(SymbolStyle::Iec, "schematic-iec.svg"), std::pair(SymbolStyle::Ansi, "schematic-ansi.svg")}) {
        s.design.drafting.symbols = style;
        s.design.drafting.standard = style == SymbolStyle::Ansi ? drawing::DraftingStandard::Ansi : drawing::DraftingStandard::Iso;
        const drawing::Display sheet = displayOf(s.design, 0, "sample");
        const QByteArray made = drawing::svgOf(sheet, "Page 1");
        QFile golden(QStringLiteral(BL_GOLDEN "/") + QLatin1String(name));
        if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
            ASSERT_TRUE(golden.open(QIODevice::WriteOnly));
            golden.write(made);
            needFonts();
            drawing::imageOf(sheet, 150).save(QStringLiteral(BL_GOLDEN "/../../build/") + QString(name).replace("svg", "png"));
            continue;
        }
        ASSERT_TRUE(golden.open(QIODevice::ReadOnly));
        EXPECT_TRUE(golden.readAll().replace("\r", "") == made) << name << " has changed: look at it, then set BL_UPDATE_GOLDEN";
    }
}

TEST(BoardPages, DraggingOnTheCanvas) {
    needFonts();
    BoardDocument document("Board", bench::schematicOf(200));
    bench::SchematicFixture canvas(document);
    const PlacedSymbol symbol = document.circuit().pages.front().symbols.at(77);
    const drawing::P2 from = mm(symbol.pose.at);
    canvas.press(from);
    ASSERT_EQ(canvas.selection(), QList<QUuid>{symbol.id}) << "picked in its middle, not on a line";

    canvas.dragTo({from.x + 1.0, from.y});
    EXPECT_EQ(canvas.painted, 0u) << "still at the same point of the grid";
    canvas.dragTo({from.x + 11.0, from.y - 6.0});
    EXPECT_GT(canvas.painted, 0u);
    EXPECT_LT(canvas.painted, 150u);
    EXPECT_EQ(document.circuit().pages.front().symbols.at(77), symbol) << "the design changes when it is dropped";
    canvas.drop(false);
    EXPECT_EQ(canvas.image, canvas.full());
    EXPECT_FALSE(document.canUndo());

    canvas.press(from);
    canvas.dragTo({from.x + 11.0, from.y - 6.0});
    const QImage dragged = canvas.image;
    canvas.drop();
    EXPECT_EQ(document.circuit().pages.front().symbols.at(77).pose.at, symbol.pose.at + at(4, -2));
    EXPECT_EQ(dragged, canvas.full()) << "what is seen while dragging is what comes out";
    document.undo();
    EXPECT_EQ(document.circuit().pages.front().symbols.at(77), symbol);

    // A text goes anywhere, a rectangle takes symbols and not their texts, and the arrow keys go along the grid.
    const QUuid value = electrical::textId(symbol.id, "value");
    const drawing::P2 text = label(itemsOf(document.design(), document.circuit().pages.front(), SymbolStyle::Iec), value)->at;
    canvas.owner.previewMove({value}, {}, {0.3, 0.2});
    canvas.owner.finishMove({value}, {}, true);
    EXPECT_NEAR(label(itemsOf(document.design(), document.circuit().pages.front(), SymbolStyle::Iec), value)->at.x, text.x + 0.3, 1e-6);
    EXPECT_EQ(canvas.inside({0, 0, 420, 297}).size(), 200);
    canvas.owner.nudge({symbol.id}, {0, -10});
    EXPECT_EQ(document.circuit().pages.front().symbols.at(77).pose.at, symbol.pose.at + at(0, -10));
}
