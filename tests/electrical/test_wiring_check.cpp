// The check of a wiring project: nothing in a right one, every fault it knows alone, by the thousand and all in one, what the parts
// around the wires say, and what somebody has looked at stays quiet.

#include "bench/HarnessFixture.h"
#include "bench/WiringCheckFixture.h"
#include "doc/Rebuild.h"

#include <QDir>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <set>

using namespace bl;
using namespace bl::electrical;

namespace {

QList<WiringFinding> checked(const Project& p, const WiringFit& fit = {}) { return wiringFindings(WiringDocument("Wiring", p), fit); }

std::string listOf(const QList<WiringFinding>& all) {
    std::string out;
    for (const WiringFinding& f : all) {
        out += std::string(keyOf(f.fault)) + ": " + f.text.toStdString() + "\n";
    }
    return out;
}

const WiringFinding* find(const Project& p, const QList<WiringFinding>& all, WiringFault fault, const QUuid& about) {
    const auto it = std::ranges::find_if(all, [&](const WiringFinding& f) { return f.fault == fault && bench::speaksOf(p, f, about); });
    return it == all.end() ? nullptr : &*it;
}

// Two devices, each with one pin of these, and a wire between them.
QList<WiringFinding> joined(const DevicePin& a, const DevicePin& b, const WiringRules& rules = {}) {
    Project p;
    p.rules = rules;
    p.devices << Device{.tag = "D1", .pins = {a}} << Device{.tag = "D2", .pins = {b}};
    p.devices[0].pins[0].number = p.devices[1].pins[0].number = "1";
    p.wires << Wire{.number = "W1", .from = p.devices[0].pins[0].id, .to = p.devices[1].pins[0].id};
    return checked(p);
}
QList<WiringFinding> joined(const char* a, const char* b) { return joined(DevicePin{.name = a}, DevicePin{.name = b}); }

} // namespace

TEST(ElectricalWiringCheck, NothingInARightProject) {
    for (const int pairs : {1, 3, 40}) {
        const auto all = checked(bench::rightProject(pairs));
        EXPECT_TRUE(all.isEmpty()) << listOf(all);
        EXPECT_EQ(summaryOf(all), "Nothing found");
    }
    EXPECT_TRUE(checked({}).isEmpty());
}

TEST(ElectricalWiringCheck, EveryMistakeAlone) {
    QRandomGenerator random(3);
    for (const bench::WiringMistake& mistake : bench::wiringMistakes()) {
        Project p = bench::rightProject(2);
        const QUuid about = mistake.make(p, random);
        const auto all = checked(p);
        const WiringFinding* f = find(p, all, mistake.fault, about);
        ASSERT_TRUE(f) << mistake.what << "\n" << listOf(all);
        EXPECT_FALSE(f->text.isEmpty() || f->help.isEmpty() || f->key.isEmpty());
        EXPECT_TRUE(f->text.endsWith('.')) << f->text.toStdString();
    }
}

TEST(ElectricalWiringCheck, SupplyAndGroundSwappedBetweenTwoBoards) {
    Project p = bench::rightProject();
    std::swap(p.wires[0].to, p.wires[1].to);
    const auto all = checked(p);
    ASSERT_EQ(all.size(), 2) << listOf(all);
    EXPECT_EQ(all[0].text, "Wire W1 joins 5V (A1.J1.1) to GND (A2.J1.2).");
    EXPECT_EQ(all[1].text, "Wire W2 joins GND (A1.J1.2) to 5V (A2.J1.1).");
    for (const WiringFinding& f : all) {
        EXPECT_EQ(f.fault, WiringFault::SupplyToGround);
        EXPECT_EQ(f.weight, FindingWeight::Error);
        EXPECT_FALSE(f.help.contains("safe"));
    }
}

TEST(ElectricalWiringCheck, APlugCountedFromTheOtherEnd) {
    Project p = bench::rightProject();
    for (int k = 0; k < 5; ++k) std::swap(p.wires[k].to, p.wires[9 - k].to);
    auto all = checked(p);
    const auto turned = std::ranges::find(all, WiringFault::PlugTurned, &WiringFinding::fault);
    ASSERT_NE(turned, all.end()) << listOf(all);
    EXPECT_EQ(turned->text, "A1.J1 and A2.J1 look as if one of them were counted from the wrong end.");
    EXPECT_EQ(turned->wires.size(), 10);
    // A plug that is meant to be like that has its signals in that order too.
    auto& pins = p.devices[1].pins;
    QStringList names;
    for (int k = 0; k < 10; ++k) names << pins[k].signal;
    for (int k = 0; k < 10; ++k) pins[k].signal = names[9 - k];
    EXPECT_TRUE(checked(p).isEmpty()) << listOf(checked(p));
}

TEST(ElectricalWiringCheck, ThousandMistakes) {
    const auto mistakes = bench::wiringMistakes();
    const Project right = bench::rightProject(4);
    std::set<std::string> seen;
    for (unsigned i = 0; i < 1'000; ++i) {
        QRandomGenerator random(i);
        const bench::WiringMistake& mistake = mistakes[i % mistakes.size()];
        Project p = right;
        const QUuid about = mistake.make(p, random);
        const auto all = checked(p);
        ASSERT_TRUE(find(p, all, mistake.fault, about)) << i << ": " << mistake.what << "\n" << listOf(all);
        ASSERT_LE(all.size(), 12) << i << ": " << mistake.what << "\n" << listOf(all); // and not half of the project with it
        seen.insert(mistake.what);
    }
    EXPECT_EQ(seen.size(), mistakes.size());
}

TEST(ElectricalWiringCheck, AllOfThemInOneProject) {
    Project p = bench::rightProject(60);
    QRandomGenerator random(8);
    std::vector<std::pair<WiringFault, QUuid>> made;
    const auto mistakes = bench::wiringMistakes();
    for (std::size_t i = 0; i < mistakes.size(); ++i) {
        // Each in pairs of its own, so that none undoes another.
        Project part;
        QRandomGenerator own(static_cast<quint32>(i));
        const auto first = static_cast<qsizetype>(3 * i);
        part.devices = p.devices.mid(4 * first, 4), part.wires = p.wires.mid(14 * first, 14);
        part.harnesses << Harness{.name = "Main"};
        for (const Wire& w : part.wires) part.harnesses.front().wires << w.id;
        made.emplace_back(mistakes[i].fault, mistakes[i].make(part, own));
        for (qsizetype k = 0; k < 4; ++k) p.devices[4 * first + k] = part.devices[k];
        for (qsizetype k = 0; k < 14; ++k) p.wires[14 * first + k] = part.wires[k];
        p.devices << part.devices.mid(4);
        for (Wire w : part.wires.mid(14)) p.wires << w, p.harnesses.front().wires << w.id;
        for (const Wire& w : part.wires) {
            if (!part.harnesses.front().wires.contains(w.id)) p.harnesses.front().wires.removeOne(w.id);
        }
    }
    const auto all = checked(p);
    for (const auto& [fault, about] : made) {
        EXPECT_TRUE(find(p, all, fault, about)) << keyOf(fault) << "\n" << listOf(all);
    }
    EXPECT_TRUE(std::ranges::is_sorted(all, {}, [](const WiringFinding& f) { return std::pair(f.fault, -int(f.weight)); }));
    std::set<QString> keys;
    for (const WiringFinding& f : all) EXPECT_TRUE(keys.insert(f.key).second) << f.key.toStdString();
}

TEST(ElectricalWiringCheck, WhatNamesSay) {
    const WiringRules rules;
    const auto said = [&](const char* name) { return saidBy(name, rules.words); };
    using enum SignalMeaning;
    for (const char* name : {"GND", "gnd", "AGND", "GND_1", "GND2", "0V", "5V_GND", "VSS", "POWER GROUND", "USB-GND"}) EXPECT_EQ(said(name).meaning, Ground) << name;
    for (const char* name : {"VCC", "+5V", "5V", "3V3", "+3.3V", "VCC_3V3", "SENSOR_5V", "VBAT", "V+", "VDD1", "-12V", "24V", "USB/VBUS"}) EXPECT_EQ(said(name).meaning, Supply) << name;
    for (const char* name : {"", "SDA", "5V_EN", "GND_DETECT", "VBUS_SENSE", "A0", "INPUT", "RESERVED", "TXRX", "RX_TX", "MOSI", "NC", "VREF", "CANH", "10", "+", "-"}) EXPECT_EQ(said(name).meaning, Nothing) << name;
    for (const char* name : {"TX", "TXD", "UART_TX", "TX1", "uart2-txd"}) EXPECT_EQ(said(name).meaning, Sends) << name;
    for (const char* name : {"RX", "RXD0", "UART.RX"}) EXPECT_EQ(said(name).meaning, Receives) << name;
    EXPECT_DOUBLE_EQ(said("3V3").volts.value(), 3.3);
    EXPECT_DOUBLE_EQ(said("+3.3V").volts.value(), 3.3);
    EXPECT_DOUBLE_EQ(said("VCC_1V25").volts.value(), 1.25);
    EXPECT_DOUBLE_EQ(said("-12V").volts.value(), -12);
    EXPECT_FALSE(said("VBAT").volts);
}

TEST(ElectricalWiringCheck, WhichPinsMayMeet) {
    EXPECT_TRUE(joined("5V", "+5V").isEmpty());
    EXPECT_TRUE(joined("3V3", "3.3V").isEmpty());
    EXPECT_TRUE(joined("VCC", "5V").isEmpty()); // nobody knows what the first one is
    EXPECT_TRUE(joined("TX", "RXD").isEmpty());
    EXPECT_TRUE(joined("LED", "GND").isEmpty());
    EXPECT_TRUE(joined("SDA", "SDA").isEmpty());
    EXPECT_EQ(listOf(joined("-12V", "12V")), "supplies-meet: Wire W1 joins -12V (D1.1) to 12V (D2.1).\n");
    EXPECT_EQ(listOf(joined("RX", "RX")), "same-direction: RX (D1.1) and RX (D2.1) both seem to receive, and nothing sends.\n");
    EXPECT_EQ(joined("TX", "TX").value(0).weight, FindingWeight::Warning);
    // A kind that is given counts more than the name.
    EXPECT_TRUE(joined(DevicePin{.name = "TX", .kind = PinKind::Input}, DevicePin{.name = "TX", .kind = PinKind::Output}).isEmpty());
    EXPECT_EQ(joined(DevicePin{.name = "L", .kind = PinKind::PowerInput}, DevicePin{.name = "N", .kind = PinKind::Ground}).value(0).fault, WiringFault::SupplyToGround);
    EXPECT_EQ(joined(DevicePin{.kind = PinKind::Output}, DevicePin{.kind = PinKind::Ground}).value(0).fault, WiringFault::PinsClash);
    // The table of names and the pairs can be changed.
    WiringRules rules;
    rules.words.insert("L1", SignalMeaning::Supply), rules.words.insert("CHASSIS", SignalMeaning::Ground);
    EXPECT_EQ(joined(DevicePin{.name = "L1"}, DevicePin{.name = "chassis"}, rules).value(0).fault, WiringFault::SupplyToGround);
    rules.setWeight(WiringFault::SupplyToGround, FindingWeight::Off);
    EXPECT_TRUE(joined(DevicePin{.name = "L1"}, DevicePin{.name = "chassis"}, rules).isEmpty());
    rules.pairs.set(PinKind::Passive, PinKind::Passive, FindingWeight::Warning);
    const auto both = joined(DevicePin{.kind = PinKind::Passive}, DevicePin{.kind = PinKind::Passive}, rules);
    ASSERT_EQ(both.size(), 1);
    EXPECT_EQ(both[0].weight, FindingWeight::Warning);
}

TEST(ElectricalWiringCheck, OverASplice) {
    Project p;
    p.devices << Device{.tag = "D1", .pins = {DevicePin{.number = "1", .name = "12V"}}} << Device{.tag = "D2", .pins = {DevicePin{.number = "1", .name = "GND"}}};
    p.splices << Splice{.tag = "S1"};
    p.wires << Wire{.number = "W1", .from = p.devices[0].pins[0].id, .to = p.splices[0].id} << Wire{.number = "W2", .from = p.splices[0].id, .to = p.devices[1].pins[0].id};
    const auto all = checked(p);
    EXPECT_EQ(listOf(all), "supply-to-ground: 12V (D1.1) is joined to GND (D2.1).\n");
    EXPECT_EQ(all[0].wires, (QList<QUuid>{p.wires[0].id, p.wires[1].id}));
}

TEST(ElectricalWiringCheck, WhatTerminalsTake) {
    const auto range = [](const QStringList& sizes) { return copperRange(sizes).value_or(CopperRange{-1, -1}); };
    EXPECT_EQ(range({"0.5 mm²", "1 mm²"}), (CopperRange{0.5, 1}));
    EXPECT_EQ(range({"0.25-0.75 mm²"}), (CopperRange{0.25, 0.75}));
    EXPECT_EQ(range({"0,5 mm² to 1,5 mm²"}), (CopperRange{0.5, 1.5}));
    const WireSize thick{WireSize::Unit::Awg, 22}, thin{WireSize::Unit::Awg, 26};
    for (const QStringList& sizes : {QStringList{"22 AWG", "26 AWG"}, {"AWG 22-26"}, {"26 - 22 AWG"}, {"22 AWG to 26 AWG"}, {"26AWG-22AWG"}}) {
        EXPECT_NEAR(range(sizes).least, thin.mm2(), 1e-9) << sizes.join("|").toStdString();
        EXPECT_NEAR(range(sizes).most, thick.mm2(), 1e-9) << sizes.join("|").toStdString();
    }
    EXPECT_FALSE(copperRange({"any"}));
    EXPECT_FALSE(copperRange({}));

    Project p = bench::rightProject();
    WiringFit fit;
    WiringFit::Place& place = fit.devices[p.devices[0].id];
    place.copper = CopperRange{thin.mm2(), thick.mm2()}, place.sizes = "22-26 AWG";
    EXPECT_TRUE(checked(p, fit).isEmpty()) << listOf(checked(p, fit)); // 0.25 mm² is between them
    p.wires[2].size = WireSize{.value = 1.5};
    p.wires[3].size = WireSize{WireSize::Unit::Awg, 30};
    p.wires[4].size = WireSize{.value = 0.34}; // as good as 22 AWG
    EXPECT_EQ(listOf(checked(p, fit)), "wire-size: Wire W3 with 1.5 mm² is too thick for the terminal of SDA (A1.J1.3).\n"
                                       "wire-size: Wire W4 with 30 AWG is too thin for the terminal of SCL (A1.J1.4).\n");
    // A terminal that is made for two.
    p = bench::rightProject();
    p.wires << Wire{.number = "X1", .from = p.devices[0].pins[2].id, .to = p.devices[1].pins[2].id};
    p.harnesses[0].wires << p.wires.last().id;
    EXPECT_EQ(checked(p).size(), 2) << listOf(checked(p));
    for (int i = 0; i < 2; ++i) fit.devices[p.devices[i].id].wiresPerPin = 2;
    EXPECT_TRUE(checked(p, fit).isEmpty()) << listOf(checked(p, fit));
}

TEST(ElectricalWiringCheck, WhatTheAssemblyAndTheHarnessSay) {
    bench::HarnessFixture f(3);
    const auto open = [&] { return std::vector<doc::DocumentBase*>{f.assembly.get()}; };
    const auto now = [&] { return wiringFindings(*f.wiring, fitOf(f.wiring->project(), f.cache, open())); };
    const auto count = [&](WiringFault fault) { return std::ranges::count(now(), fault, &WiringFinding::fault); };
    const QDir folder(f.folder.path());
    EXPECT_EQ(count(WiringFault::NoHarness), 0); // there is none yet
    f.make("Motor", 1, 2);
    auto all = now();
    EXPECT_EQ(count(WiringFault::NoHarness), 1) << listOf(all);
    EXPECT_EQ(count(WiringFault::HarnessOld), 0) << listOf(all);
    EXPECT_EQ(count(WiringFault::NoComponent), 0) << listOf(all);
    f.wiring->transact("Colour", [](Project& p) {
        p.wires[0].colour = WireColour{Colour::Blue};
        return true;
    });
    EXPECT_EQ(count(WiringFault::HarnessOld), 1) << listOf(now());
    f.wiring->undo();
    EXPECT_EQ(count(WiringFault::HarnessOld), 0) << listOf(now());
    f.wiring->transact("Loosen", [](Project& p) {
        p.devices[0].component = {};
        p.devices[1].component = {QUuid::createUuid()};
        return true;
    });
    EXPECT_EQ(count(WiringFault::NoComponent), 2) << listOf(now());
    f.wiring->undo();
    // A file that is gone, with the assembly closed.
    f.wiring->transact("Elsewhere", [&](Project& p) {
        p.harnesses[0].part = {QUuid::createUuid(), folder.filePath("gone.blpart")};
        return true;
    });
    EXPECT_EQ(count(WiringFault::FileMissing), 1) << listOf(now());
}

TEST(ElectricalWiringCheck, BundleAndBend) {
    Project p = bench::rightProject();
    WiringFit fit;
    const QUuid harness = p.harnesses[0].id;
    fit.bundles << WiringFit::Bundle{harness, "P1/Clip1", 8.25, 6, {p.wires[0].id, p.wires[1].id}};
    fit.bends << WiringFit::Bend{harness, 5, 12, {p.wires[0].id}};
    fit.missing.insert(harness, "main.blpart cannot be read");
    fit.old << harness;
    EXPECT_EQ(listOf(checked(p, fit)), "bundle-size: The bundle of harness Main is 8.25 mm thick at P1/Clip1, which holds 6 mm.\n"
                                       "bend-tight: Wire W1 in harness Main: a bend has a radius of 5 mm, and needs 12 mm.\n"
                                       "harness-old: Harness Main is not as the connection table has it.\n"
                                       "file-missing: The part of harness Main is missing: main.blpart cannot be read.\n");
}

TEST(ElectricalWiringCheck, IgnoredStaysInTheFileAndCanBeUndone) {
    Project p = bench::rightProject();
    std::swap(p.wires[4].to, p.wires[5].to);
    WiringDocument d("Wiring", p);
    const auto all = wiringFindings(d);
    ASSERT_EQ(all.size(), 2) << listOf(all);
    d.transact("Ignore", [&](Project& next) { return ignoreFinding(next.rules.ignored, all[0].key, " named from the cable "); });
    auto now = wiringFindings(d);
    EXPECT_EQ(now[0].ignored, "named from the cable");
    EXPECT_EQ(summaryOf(now), "1 warning");
    const Project again = projectFrom(toJson(d.project()));
    EXPECT_EQ(again.rules, d.project().rules);
    d.undo();
    EXPECT_EQ(summaryOf(wiringFindings(d)), "2 warnings");
    d.redo();
    // Other edits leave it; once it is another fault, it counts again.
    d.transact("Number", [](Project& next) {
        next.wires[4].number = "X77";
        return true;
    });
    EXPECT_EQ(summaryOf(wiringFindings(d)), "1 warning");
    d.transact("Count", [&](Project& next) { return ignoreFinding(next.rules.ignored, all[0].key, {}); });
    EXPECT_EQ(summaryOf(wiringFindings(d)), "2 warnings");
    EXPECT_FALSE(d.transact("Count", [&](Project& next) { return ignoreFinding(next.rules.ignored, all[0].key, {}); }));
}

TEST(ElectricalWiringCheck, RulesInTheFile) {
    EXPECT_TRUE(toJson(WiringRules()).empty());
    EXPECT_FALSE(toJson(bench::rightProject()).contains("check")); // files of before stay as they are
    WiringRules rules;
    rules.setWeight(WiringFault::NoHarness, FindingWeight::Off);
    rules.pairs.set(PinKind::Output, PinKind::Output, FindingWeight::Warning);
    rules.words.remove("VSS"), rules.words.insert("PE", SignalMeaning::Ground), rules.words.insert("VCC", SignalMeaning::Nothing);
    rules.ignored.insert("wire-open|x", "spare");
    EXPECT_EQ(wiringRulesFrom(toJson(rules)), rules) << toJson(rules).dump(1);
    EXPECT_THROW(wiringRulesFrom({{"weights", {{"wire-open", "heavy"}}}}), std::runtime_error);
    for (int i = 0; i < kWiringFaults; ++i) {
        EXPECT_EQ(wiringFault(keyOf(WiringFault(i))), WiringFault(i));
        EXPECT_FALSE(titleOf(WiringFault(i)).isEmpty());
    }
    for (int i = 0; i < kSignalMeanings; ++i) EXPECT_EQ(signalMeaning(keyOf(SignalMeaning(i))), SignalMeaning(i));
}
