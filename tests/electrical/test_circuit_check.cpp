// The electrical check: every fault it knows, alone, by the thousand and all in one circuit; nothing in a right circuit; and what
// somebody has looked at stays quiet.

#include "bench/CheckFixture.h"
#include "board/BoardDocument.h"
#include "board/DesignFile.h"

#include <QTemporaryDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <set>

using namespace bl;
using namespace bl::board;
using bench::CheckedCircuit;
using bench::on;
using electrical::PinKind;

namespace {

QList<CircuitFinding> checked(Design design) {
    const Drawn drawn = settle(design);
    CircuitCheck check;
    return check.follow(design, drawn);
}

std::string listOf(const QList<CircuitFinding>& all) {
    QStringList lines;
    for (const CircuitFinding& f : all) {
        lines << QString::fromLatin1(keyOf(f.fault).data()) + ": " + f.text;
    }
    return lines.join('\n').toStdString();
}

bool speaksOf(const CircuitFinding& f, const QUuid& id) {
    return id.isNull() || f.item == id || std::ranges::any_of(f.pins, [&](const PinRef& pin) { return pin.component == id; });
}

const CircuitFinding* find(const QList<CircuitFinding>& all, CircuitFault fault, const QUuid& about = {}) {
    const auto it = std::ranges::find_if(all, [&](const CircuitFinding& f) { return f.fault == fault && speaksOf(f, about); });
    return it == all.end() ? nullptr : &*it;
}

// A page with parts whose pins have these kinds, each a part of its own, all on one wire.
QList<CircuitFinding> joined(const QList<PinKind>& kinds, const QStringList& names = {}, const QString& prefix = "U") {
    CheckedCircuit base(0);
    Design& d = base.design;
    addPage(d, "More");
    Page& page = d.circuit.pages.last();
    for (int i = 0; i < kinds.size(); ++i) {
        const QString name = QStringLiteral("own-%1").arg(i);
        d.keep(bench::boxOf(name, prefix, {Pin{"1", names.value(i), kinds[i], on(-2, 0), electrical::Side::Left, 2 * bench::kGrid}}, on(0, -1), on(2, 1)));
        const Component c{.id = QUuid::createUuid(), .reference = QStringLiteral("%1%2").arg(prefix).arg(50 + i), .value = "x", .symbol = name, .footprint = "Any"};
        d.circuit.components.append(c);
        page.symbols.append({QUuid::createUuid(), c.id, 1, {on(20, 10 + 6 * i)}});
    }
    electrical::addWire(page, {on(18, 10), on(18, 10 + 6 * static_cast<int>(kinds.size() - 1))});
    auto all = checked(d);
    all.removeIf([](const CircuitFinding& f) { return f.fault != CircuitFault::PinsClash; });
    return all;
}

} // namespace

TEST(BoardCircuitCheck, NothingInARightCircuit) {
    for (const int quads : {1, 2, 7}) {
        const auto all = checked(CheckedCircuit(quads).design);
        EXPECT_TRUE(all.isEmpty()) << listOf(all);
        EXPECT_EQ(summaryOf(all), "Nothing found");
    }
}

TEST(BoardCircuitCheck, EveryMistakeAlone) {
    const CheckedCircuit right(2);
    QRandomGenerator random(5);
    std::set<CircuitFault> tried;
    for (const bench::Mistake& mistake : bench::mistakes()) {
        Design wrong = right.design;
        const QUuid about = mistake.make(wrong, random);
        const auto all = checked(wrong);
        const CircuitFinding* found = find(all, mistake.fault, about);
        ASSERT_TRUE(found) << mistake.what << "\n" << listOf(all);
        EXPECT_FALSE(found->text.isEmpty() || found->help.isEmpty() || found->key.isEmpty()) << mistake.what;
        EXPECT_TRUE(found->text.endsWith('.') && found->help.endsWith('.')) << found->text.toStdString();
        EXPECT_FALSE(found->page.isNull() || found->item.isNull()) << mistake.what; // there is a place to go to
        tried.insert(mistake.fault);
    }
    EXPECT_EQ(tried.size(), std::size_t(kCircuitFaults)); // none is without an example
}

TEST(BoardCircuitCheck, AllMistakesInOneCircuit) {
    const Design right = CheckedCircuit(9).design;
    std::set<CircuitFault> expected, found;
    for (unsigned seed = 1; seed <= 10; ++seed) { // one may take away what another is about, but not each time
        Design wrong = right;
        QRandomGenerator random(seed);
        for (const bench::Mistake& mistake : bench::mistakes()) {
            if (mistake.fault != CircuitFault::NoSymbol && mistake.fault != CircuitFault::Reference) { // these two would hide others
                mistake.make(wrong, random);
                expected.insert(mistake.fault);
            }
        }
        QSet<QString> keys;
        for (const CircuitFinding& f : checked(wrong)) {
            EXPECT_FALSE(keys.contains(f.key)) << f.key.toStdString(); // each can be ignored by itself
            keys.insert(f.key);
            found.insert(f.fault);
        }
        EXPECT_GT(keys.size(), 10) << seed;
    }
    for (const CircuitFault fault : expected) {
        EXPECT_TRUE(found.contains(fault)) << keyOf(fault);
    }
}

// One after the other into the same check, which only looks at what changed: it has to say what a new one says.
TEST(BoardCircuitCheck, AThousandMistakesAtRandom) {
    const CheckedCircuit right(6);
    const auto all = bench::mistakes();
    QRandomGenerator random(1);
    CircuitCheck check;
    Design now = right.design;
    Drawn drawn = settle(now);
    ASSERT_TRUE(check.follow(now, drawn).isEmpty());
    for (int i = 0; i < 1000; ++i) {
        const bench::Mistake& mistake = all[random.bounded(static_cast<int>(all.size()))];
        Design wrong = right.design;
        const QUuid about = mistake.make(wrong, random);
        drawn = settle(wrong);
        const auto found = check.follow(wrong, drawn);
        ASSERT_TRUE(find(found, mistake.fault, about)) << i << ": " << mistake.what << "\n" << listOf(found);
        if (i % 20 == 0) {
            CircuitCheck fresh;
            ASSERT_EQ(listOf(found), listOf(fresh.follow(wrong, drawn))) << i << ": " << mistake.what;
        }
        if (i % 3 == 0) { // put right again
            now = right.design;
            drawn = settle(now);
            ASSERT_TRUE(check.follow(now, drawn).isEmpty()) << i << ": " << mistake.what;
        }
    }
}

TEST(BoardCircuitCheck, LooksOnlyAtWhatChanged) {
    BoardDocument d("Board", CheckedCircuit(30).design);
    EXPECT_TRUE(d.circuitFindings().isEmpty());
    Design design = d.design();
    CircuitCheck check;
    Drawn drawn = settle(design);
    check.follow(design, drawn);
    EXPECT_EQ(check.looked(), design.circuit.nets.size());
    check.follow(design, drawn);
    EXPECT_EQ(check.looked(), 0);
    design.circuit.pages[3].lines.removeFirst(); // the wire of one pin
    drawn = settle(design);
    EXPECT_FALSE(check.follow(design, drawn).isEmpty());
    EXPECT_LE(check.looked(), 3);
    auto& c = *std::ranges::find(design.circuit.components, "R1", &Component::reference);
    c.reference = "R99"; // its two nets speak of it by another name
    drawn = settle(design);
    check.follow(design, drawn);
    EXPECT_LE(check.looked(), 2);
}

TEST(BoardCircuitCheck, WhichPinsMayMeet) {
    using enum PinKind;
    EXPECT_EQ(joined({Output, Output}).size(), 1);
    EXPECT_EQ(joined({OpenCollector, OpenCollector, Input}).size(), 0);
    EXPECT_EQ(joined({Output, Passive, Input, Bidirectional}).size(), 0);
    EXPECT_EQ(joined({Output, TriState}).value(0).weight, FindingWeight::Warning);
    EXPECT_EQ(joined({PowerOutput, Ground}).value(0).weight, FindingWeight::Error);
    EXPECT_EQ(joined({NotConnected, Passive}).size(), 1);
    EXPECT_EQ(joined({PowerInput, Ground}, {"VCC", "GND"}).size(), 1);
    // The negative supply of an amplifier, and a ground pin whose symbol says only that it takes a supply.
    EXPECT_EQ(joined({PowerInput, Ground}, {"V-", "GND"}).size(), 0);
    EXPECT_EQ(joined({PowerInput, Ground}, {"GND", "GND"}).size(), 0);
    const auto many = joined({Output, Ground, Ground, Ground, Ground, Ground, Ground, Ground}); // what is wrong is the one
    ASSERT_EQ(many.size(), 1);
    EXPECT_EQ(many[0].pins.size(), 1);
    EXPECT_TRUE(many[0].text.contains("and 3 more")) << many[0].text.toStdString();
    EXPECT_EQ(joined({Output, Output, Output}).value(0).pins.size(), 3);
}

TEST(BoardCircuitCheck, OneOutputOnTwoPins) {
    CheckedCircuit base(0);
    Design& d = base.design;
    addPage(d, "More");
    Page& page = d.circuit.pages.last();
    const auto box = [&](PinKind kind, const QString& a, const QString& b) {
        d.keep(bench::boxOf("own", "U", {Pin{"1", a, kind, on(-2, 0), electrical::Side::Left, 2 * bench::kGrid}, Pin{"2", b, kind, on(-2, 2), electrical::Side::Left, 2 * bench::kGrid}},
                            on(0, -1), on(2, 3)));
    };
    box(PinKind::PowerOutput, "OUT", "TAB");
    const Component c{.id = QUuid::createUuid(), .reference = "U50", .value = "x", .symbol = "own", .footprint = "Any"};
    d.circuit.components.append(c);
    page.symbols.append({QUuid::createUuid(), c.id, 1, {on(20, 10)}});
    electrical::addWire(page, {on(18, 10), on(18, 12)});
    EXPECT_FALSE(find(checked(d), CircuitFault::PinsClash));
    box(PinKind::Output, "OUT", "OUT");
    EXPECT_FALSE(find(checked(d), CircuitFault::PinsClash));
    box(PinKind::Output, "A", "B");
    EXPECT_TRUE(find(checked(d), CircuitFault::PinsClash));
}

// What may bring in a supply, and what lets one through.
TEST(BoardCircuitCheck, WhatFeedsASupply) {
    const auto fed = [](const std::function<void(Design&)>& change) {
        Design d = CheckedCircuit(1).design;
        change(d);
        return !find(checked(d), CircuitFault::SupplyOpen);
    };
    const auto part = [](Design& d, const char* reference) -> Component& { return *std::ranges::find(d.circuit.components, QLatin1String(reference), &Component::reference); };
    EXPECT_TRUE(fed([](Design&) {}));
    EXPECT_FALSE(fed([&](Design& d) { part(d, "F1").reference = "R9"; part(d, "R9").value = "10k"; })); // the 9 V come through the fuse
    EXPECT_TRUE(fed([&](Design& d) { part(d, "F1").reference = "R9"; part(d, "R9").value = "1R"; }));
    EXPECT_FALSE(fed([&](Design& d) { part(d, "F1").doNotFit = true; }));
    EXPECT_FALSE(fed([&](Design& d) { part(d, "J1").reference = "TP1"; }));
    EXPECT_FALSE(fed([&](Design& d) { part(d, "U1").doNotFit = true; })); // no regulator, no 5 V
}

TEST(BoardCircuitCheck, NamesThatDifferOnPurpose) {
    const auto alike = [](const QString& one, const QString& other) {
        CheckedCircuit base(0);
        Page& page = base.design.circuit.pages.front();
        for (int i = 0; i < 2; ++i) { // each on two resistors, and written once
            const QUuid a = base.part("resistor", QStringLiteral("R%1").arg(20 + 2 * i), "1k", on(20 + 30 * i, 10)),
                        b = base.part("resistor", QStringLiteral("R%1").arg(21 + 2 * i), "1k", on(20 + 30 * i, 14));
            base.supply("+5V", a, "1"), base.supply("GND", b, "1");
            electrical::addWire(page, {on(22 + 30 * i, 10), on(22 + 30 * i, 14)});
            page.labels.append({.id = QUuid::createUuid(), .at = on(22 + 30 * i, 12), .text = i ? other : one});
        }
        return find(checked(base.design), CircuitFault::NamesAlike) != nullptr;
    };
    for (const auto& [one, other] : std::vector<std::pair<QString, QString>>{{"UART_TX", "UART_RX"}, {"USB_DP", "USB_DM"}, {"VDD", "VDDA"}, {"AGND", "DGND"}, {"CH1", "CH2"},
                                                                            {"LED_R", "LED_G"}, {"MOTA_IN", "MOTB_IN"}, {"SEL", "SELN"}, {"INH", "INL"}, {"SCK", "SCL"}}) {
        EXPECT_FALSE(alike(one, other)) << one.toStdString() << " " << other.toStdString();
    }
    for (const auto& [one, other] : std::vector<std::pair<QString, QString>>{{"Reset", "RESET"}, {"RESET", "REEST"}, {"ENABLE", "ENALE"}, {"CLOCK", "CLUCK"}}) {
        EXPECT_TRUE(alike(one, other)) << one.toStdString() << " " << other.toStdString();
    }
}

TEST(BoardCircuitCheck, IgnoredWithAReason) {
    QTemporaryDir dir;
    Design wrong = CheckedCircuit(2).design;
    QRandomGenerator random(3);
    for (const bench::Mistake& mistake : bench::mistakes()) {
        if (mistake.fault == CircuitFault::PinOpen || mistake.fault == CircuitFault::NoValue || QLatin1String(mistake.what) == QLatin1String("two outputs are joined")) {
            mistake.make(wrong, random);
        }
    }
    BoardDocument d("Board", wrong);
    const auto before = d.circuitFindings();
    ASSERT_GE(before.size(), 4);
    ASSERT_TRUE(d.transact("Ignore", [&](Design& design) {
        for (const CircuitFinding& f : before) {
            ignoreFinding(design, f.key, "Tried it");
        }
        return true;
    }));
    const auto quiet = [&](const QList<CircuitFinding>& all) {
        return all.size() == before.size() && std::ranges::all_of(all, [](const CircuitFinding& f) { return f.ignored == "Tried it"; });
    };
    EXPECT_TRUE(quiet(d.circuitFindings()));
    EXPECT_EQ(summaryOf(d.circuitFindings()), "Nothing found");
    for (const bool text : {false, true}) {
        const QString path = dir.filePath(text ? "text.blpcb" : "zip.blpcb");
        ASSERT_TRUE(saveDesign(d.design(), path, nullptr, {}, text));
        auto read = loadDesign(path);
        ASSERT_TRUE(read.ok) << read.error.toStdString();
        EXPECT_EQ(read.design.circuitRules, d.design().circuitRules);
        EXPECT_TRUE(quiet(checked(read.design)));
    }
    // A change elsewhere, and one on a net that an ignored finding is about.
    d.transact("Move", [](Design& design) {
        design.circuit.pages.last().symbols.last().pose.at = design.circuit.pages.last().symbols.last().pose.at + on(0, -6);
        return true;
    });
    for (const CircuitFinding& f : before) {
        const auto now = d.circuitFindings();
        const auto it = std::ranges::find(now, f.key, &CircuitFinding::key);
        ASSERT_NE(it, now.end()) << f.text.toStdString();
        EXPECT_FALSE(it->ignored.isEmpty());
    }
    d.undo();
    d.transact("Count again", [&](Design& design) { return ignoreFinding(design, before.front().key, {}); });
    EXPECT_NE(summaryOf(d.circuitFindings()), "Nothing found");
}

// A third output on a net whose two outputs somebody has let pass is another matter.
TEST(BoardCircuitCheck, AnIgnoredOneComesBackWhenItGetsWorse) {
    Design d = CheckedCircuit(2).design;
    const auto rename = [&](const QString& from, const QString& to) { // of the output: it stands on the right of its gate
        for (Page& page : d.circuit.pages) {
            for (electrical::Label& l : page.labels) {
                if (l.text == from && std::ranges::any_of(page.lines, [&](const electrical::Line& line) { return line.to == l.at && line.to.x > line.from.x; })) {
                    l.text = to;
                }
            }
        }
    };
    rename("S2", "S1");
    const auto first = checked(d);
    const CircuitFinding* clash = find(first, CircuitFault::PinsClash);
    ASSERT_TRUE(clash);
    ignoreFinding(d, clash->key, "Only one is fitted");
    EXPECT_FALSE(find(checked(d), CircuitFault::PinsClash)->ignored.isEmpty());
    rename("S3", "S1");
    EXPECT_TRUE(find(checked(d), CircuitFault::PinsClash)->ignored.isEmpty());
}

TEST(BoardCircuitCheck, RulesOfTheDesign) {
    Design d = CheckedCircuit(1).design;
    d.circuit.components.first().value.clear();
    EXPECT_EQ(find(checked(d), CircuitFault::NoValue)->weight, FindingWeight::Warning);
    d.circuitRules.setWeight(CircuitFault::NoValue, FindingWeight::Error);
    EXPECT_EQ(find(checked(d), CircuitFault::NoValue)->weight, FindingWeight::Error);
    d.circuitRules.setWeight(CircuitFault::NoValue, FindingWeight::Off);
    EXPECT_FALSE(find(checked(d), CircuitFault::NoValue));
    d.circuitRules.setPair(PinKind::Passive, PinKind::Input, FindingWeight::Warning); // the other way round as well
    EXPECT_TRUE(find(checked(d), CircuitFault::PinsClash));
    const CircuitRules again = circuitRulesFrom(toJson(d.circuitRules));
    EXPECT_EQ(again, d.circuitRules);
    EXPECT_TRUE(toJson(CircuitRules()).empty());
    EXPECT_THROW(circuitRulesFrom(nlohmann::json::parse(R"({"weights": {"no-value": "much"}})")), std::runtime_error);
    EXPECT_EQ(circuitRulesFrom(nlohmann::json::parse(R"({"weights": {"of-a-later-version": "error"}})")), CircuitRules());
}

// In a block used twice each pin is there twice, and what is wrong in the block is said for each.
TEST(BoardCircuitCheck, InBlocks) {
    CheckedCircuit base(0);
    Design& d = base.design;
    const Block block{QUuid::createUuid(), "Stage"};
    d.circuit.blocks.append(block);
    Page inside{.id = QUuid::createUuid(), .name = "Stage", .block = block.id};
    const Component r{.id = QUuid::createUuid(), .reference = "R9", .value = "1k", .symbol = "resistor", .footprint = "Any"};
    d.circuit.components.append(r);
    inside.symbols.append({QUuid::createUuid(), r.id, 1, {on(20, 20)}});
    inside.lines.append({QUuid::createUuid(), on(18, 20), on(16, 20)});
    inside.labels.append({.id = QUuid::createUuid(), .at = on(16, 20), .text = "IN", .port = true});
    d.circuit.pages.append(inside);
    for (int i = 0; i < 2; ++i) {
        d.circuit.pages.front().uses.append({QUuid::createUuid(), block.id, i ? "Right" : "Left", on(120, 20 + 10 * i), on(6, 4), {{"IN", on(0, 2)}}});
    }
    const auto all = checked(d);
    QStringList open;
    for (const CircuitFinding& f : all) {
        if (f.fault == CircuitFault::PinOpen) {
            open << f.text;
            EXPECT_EQ(f.page, inside.id);
        }
    }
    EXPECT_EQ(open, (QStringList{"Pin 2 of Left/R9 (passive) is connected to nothing.", "Pin 2 of Right/R9 (passive) is connected to nothing."})) << listOf(all);
}

TEST(BoardCircuitCheck, MarksOpenPins) {
    Design d = CheckedCircuit(1).design;
    d.circuit.pages.front().openMarks.clear();
    const auto all = checked(d);
    ASSERT_TRUE(find(all, CircuitFault::PinOpen)) << listOf(all);
    EXPECT_TRUE(markOpen(d, *find(all, CircuitFault::PinOpen)));
    EXPECT_TRUE(checked(d).isEmpty());
}
