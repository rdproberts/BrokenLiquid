// Wire and cable types, their tables and colours, and how thick a bundle gets.

#include "bench/BundleFixture.h"
#include "doc/Csv.h"
#include "electrical/WireTypes.h"
#include "route/Bundle.h"

#include <QFile>
#include <gtest/gtest.h>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

using namespace bl;
using namespace bl::electrical;
using route::bundleDiameter;
using route::packed;
using route::Packing;

namespace {

constexpr double kTiny = 1e-9;

std::vector<double> equal(int n, double d = 1.0) { return std::vector<double>(static_cast<size_t>(n), d); }

// None overlap and none stick out.
void expectSound(const std::vector<double>& wires, const Packing& p) {
    ASSERT_EQ(p.places.size(), wires.size());
    for (size_t i = 0; i < wires.size(); ++i) {
        EXPECT_LE(std::hypot(p.places[i].x, p.places[i].y) + 0.5 * wires[i], 0.5 * p.diameter + kTiny);
        for (size_t j = i + 1; j < wires.size(); ++j) {
            EXPECT_GE(std::hypot(p.places[i].x - p.places[j].x, p.places[i].y - p.places[j].y), 0.5 * (wires[i] + wires[j]) - kTiny)
                << i << " and " << j;
        }
    }
}

// Another way to the same answer: puts the wires in one after the other, in every order, each where it touches two
// things already there. Slow, and it only says whether they fit into a ring of this size.
class SlowSearch {
public:
    static double diameter(std::vector<double> wires) {
        std::ranges::sort(wires);
        double low = wires.back(), high = 0.0;
        for (const double d : wires) {
            high += d;
        }
        while (high - low > 1e-5 * high) {
            const double middle = 0.5 * (low + high);
            (fits(wires, middle) ? high : low) = middle;
        }
        return high;
    }

private:
    struct Disc {
        double x, y, r;
    };
    static bool fits(std::vector<double> wires, double ring) {
        SlowSearch s;
        s.m_ring = 0.5 * ring;
        do {
            const double r = 0.5 * wires[0];
            s.m_in = {{s.m_ring - r, 0.0, r}};
            if (s.next(wires, 1)) {
                return true;
            }
        } while (std::ranges::next_permutation(wires).found);
        return false;
    }
    bool next(const std::vector<double>& wires, size_t at) {
        if (at == wires.size()) {
            return true;
        }
        const double r = 0.5 * wires[at];
        for (size_t i = 0; i < m_in.size(); ++i) {
            for (size_t j = i; j < m_in.size(); ++j) { // j == i stands for the ring
                const Disc a = m_in[i], b = i == j ? Disc{0, 0, 0} : m_in[j];
                const double toA = a.r + r, toB = i == j ? m_ring - r : b.r + r;
                const double dx = b.x - a.x, dy = b.y - a.y, apart = std::hypot(dx, dy);
                const double along = (toA * toA - toB * toB + apart * apart) / (2 * apart), square = toA * toA - along * along;
                if (apart < 1e-12 || square < 0.0) {
                    continue;
                }
                for (const double side : {std::sqrt(square), -std::sqrt(square)}) {
                    const Disc c{a.x + (along * dx - side * dy) / apart, a.y + (along * dy + side * dx) / apart, r};
                    const bool free = std::hypot(c.x, c.y) + r <= m_ring + 1e-9 && std::ranges::all_of(m_in, [&](const Disc& o) {
                                          return std::hypot(o.x - c.x, o.y - c.y) >= o.r + r - 1e-9;
                                      });
                    if (free) {
                        m_in.push_back(c);
                        if (next(wires, at + 1)) {
                            return true;
                        }
                        m_in.pop_back();
                    }
                }
            }
        }
        return false;
    }

    double m_ring = 0;
    std::vector<Disc> m_in;
};

QByteArray resource(const char* name) {
    QFile file{QLatin1String(name)};
    EXPECT_TRUE(file.open(QIODevice::ReadOnly)) << name;
    return file.readAll();
}

std::string reason(auto&& what) {
    try {
        what();
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    return "nothing was refused";
}

} // namespace

TEST(RouteBundle, UpToSevenEqualWiresAreExact) {
    const double exact[]{1.0, 2.0, 1 + 2 / std::sqrt(3.0), 1 + std::sqrt(2.0), 1 + std::sqrt(2 * (1 + 1 / std::sqrt(5.0))), 3.0, 3.0};
    for (int n = 1; n <= 7; ++n) {
        const Packing p = packed(equal(n, 1.7));
        EXPECT_NEAR(p.diameter, 1.7 * exact[n - 1], 1e-12) << n;
        expectSound(equal(n, 1.7), p);
    }
}

// The best packings known of 8 to 12 equal circles; those of 8, 9 and 11 can be written down.
TEST(RouteBundle, MoreEqualWiresReachTheBestPackingsKnown) {
    const double best[]{1 + 1 / std::sin(std::numbers::pi / 7), 1 + std::sqrt(2 * (2 + std::sqrt(2.0))), 3.8130256, 1 + 1 / std::sin(std::numbers::pi / 9), 4.0296019};
    for (int n = 8; n <= 12; ++n) {
        const Packing p = packed(equal(n));
        EXPECT_NEAR(p.diameter, best[n - 8], 1e-5) << n;
        expectSound(equal(n), p);
    }
    const Packing p = packed(equal(19));
    EXPECT_LT(p.diameter, (1 + std::sqrt(2.0) + std::sqrt(6.0)) * 1.02);
    expectSound(equal(19), p);
}

// The ring around three circles that all touch each other: the theorem of Descartes.
TEST(RouteBundle, ThreeDifferentWiresAreExact) {
    for (const auto& w : std::vector<std::vector<double>>{{3, 2, 1.8}, {4, 5, 4.4}, {2, 2, 1.5}, {1.3, 0.9, 1.1}}) {
        const double a = 2 / w[0], b = 2 / w[1], c = 2 / w[2];
        const double around = 2 / (2 * std::sqrt(a * b + b * c + c * a) - a - b - c);
        const Packing p = packed(w);
        EXPECT_NEAR(p.diameter, around, 1e-5 * around);
        expectSound(w, p);
    }
    EXPECT_NEAR(packed(std::vector{4.0, 4.0, 1.0}).diameter, 8.0, 1e-5); // the thin one lies beside the two
    EXPECT_NEAR(packed(std::vector{1.5, 4.0}).diameter, 5.5, 1e-12);
}

TEST(RouteBundle, MixedWiresAreAsTightAsASlowSearchFinds) {
    for (const auto& w : std::vector<std::vector<double>>{{2, 2, 1, 1}, {3, 1, 1, 1}, {5, 3, 2.2, 1.4}, {1.6, 1.6, 2.4, 1.1, 1.1}, {4, 2, 2, 2, 1}, {2.1, 1.8, 1.6, 1.4, 1.3}}) {
        const double slow = SlowSearch::diameter(w), ours = packed(w).diameter;
        EXPECT_LE(ours, slow * 1.0001);
        EXPECT_GE(ours, slow * 0.999);
    }
}

TEST(RouteBundle, PackedWiresNeverOverlapAndLieInside) {
    std::mt19937 random(7);
    for (int round = 0; round < 40; ++round) {
        std::vector<double> wires(3 + random() % 12);
        for (double& d : wires) {
            d = 0.8 + 0.01 * (random() % (round % 2 ? 60 : 700));
        }
        const Packing p = packed(wires), again = packed(wires);
        expectSound(wires, p);
        EXPECT_EQ(p.diameter, again.diameter);
        double square = 0;
        for (const double d : wires) {
            square += d * d;
        }
        EXPECT_GT(p.diameter, std::sqrt(square));
        EXPECT_LT(p.diameter, 1.5 * std::sqrt(square) + 0.5 * std::ranges::max(wires));
    }
}

// Factors by number of wires from the "Wire Bundle Diameter Calculator" of Glenair's reference guide, page Intro-22.
TEST(RouteBundle, ManyWiresMeetAPublishedTable) {
    const std::pair<int, double> factors[]{{24, 6.0}, {28, 6.5}, {32, 6.9}, {36, 7.4}, {40, 7.7}, {50, 8.5}, {60, 9.3}, {75, 10.5}, {100, 12.2}, {150, 15.0}, {200, 17.2}, {300, 21.0}};
    for (const auto& [n, factor] : factors) {
        EXPECT_NEAR(bundleDiameter(equal(n, 1.5)), 1.5 * factor, 0.02 * 1.5 * factor) << n;
    }
}

TEST(RouteBundle, HardlyEverShrinksWhenAWireIsAdded) {
    std::mt19937 random(3);
    for (int round = 0; round < 6; ++round) {
        std::vector<double> wires;
        double before = 0;
        for (int i = 0; i < 24; ++i) {
            wires.push_back(round == 0 ? 1.0 : 1.0 + 0.1 * (random() % (10 * round)));
            const double now = bundleDiameter(wires);
            EXPECT_GE(now, before * 0.99) << "round " << round << ", wire " << i; // the search is not perfect
            before = std::max(before, now);
        }
    }
}

// The benchmark's bundles, against what their area alone would give.
TEST(RouteBundle, AHundredBundlesOfAHarness) {
    for (const auto& wires : bench::bundles()) {
        double square = 0;
        for (const double d : wires) {
            square += d * d;
        }
        const Packing p = packed(wires);
        expectSound(wires, p);
        EXPECT_EQ(bundleDiameter(wires), p.diameter);
        EXPECT_GT(square / (p.diameter * p.diameter), 0.5);
        EXPECT_LT(square / (p.diameter * p.diameter), 0.95);
    }
}

TEST(RouteBundle, AThickWireAmongThinOnes) {
    auto wires = equal(30, 0.5);
    wires.push_back(10);
    EXPECT_GE(bundleDiameter(wires), 10.5);
    EXPECT_LE(bundleDiameter(wires), 11.0); // a single ring of them all around it
    EXPECT_NEAR(bundleDiameter(wires, {.packed = 12, .fill = 0.5}), bundleDiameter(wires), 0.5);
    EXPECT_EQ(bundleDiameter({}), 0.0);
    EXPECT_EQ(bundleDiameter(std::vector<double>{0.0, 2.0, NAN, -1.0}), 2.0);
    EXPECT_EQ(packed(std::vector{0.0, 2.0}).places.size(), 2u);
}

TEST(ElectricalWires, GaugeAgainstSquareMillimetres) {
    // Diameter in mm and cross-section in mm², as tables of the American wire gauge print them.
    const std::tuple<int, double, double> known[]{{-3, 11.684, 107.2}, {0, 8.251, 53.49}, {10, 2.588, 5.261}, {12, 2.053, 3.309}, {18, 1.024, 0.8230},
                                                  {22, 0.6438, 0.3255}, {24, 0.5106, 0.2047}, {30, 0.2546, 0.05093}, {36, 0.1270, 0.01267}, {40, 0.07987, 0.005010}};
    for (const auto& [gauge, diameter, area] : known) {
        const WireSize size{WireSize::Unit::Awg, static_cast<double>(gauge)};
        EXPECT_NEAR(size.copperDiameter(), diameter, 6e-4 * diameter) << gauge;
        EXPECT_NEAR(size.mm2(), area, 6e-4 * area) << gauge;
        EXPECT_NEAR((WireSize{WireSize::Unit::Mm2, size.mm2()}).awg(), gauge, 1e-9);
    }
}

TEST(ElectricalWires, SizesAreReadAsPeopleWriteThem) {
    using enum WireSize::Unit;
    const std::pair<const char*, WireSize> sizes[]{{"0.75 mm²", {Mm2, 0.75}}, {"0,75", {Mm2, 0.75}},  {"1.5mm2", {Mm2, 1.5}},  {" 22 AWG ", {Awg, 22}},
                                                   {"AWG22", {Awg, 22}},      {"awg 4/0", {Awg, -3}}, {"1/0 AWG", {Awg, 0}}, {"2/0", {Awg, -1}}};
    for (const auto& [text, size] : sizes) {
        EXPECT_EQ(wireSize(QString::fromUtf8(text)), size) << text;
        EXPECT_EQ(wireSize(textOf(size)), size) << text;
    }
    EXPECT_EQ(textOf({Awg, -3}), QStringLiteral("4/0 AWG"));
    EXPECT_EQ(textOf({Mm2, 0.75}), QString::fromUtf8("0.75 mm²"));
    for (const char* bad : {"", "0", "-1", "AWG 99", "0/0 AWG", "22 swg", "1.2.3", "mm²"}) {
        EXPECT_FALSE(wireSize(QString::fromUtf8(bad))) << bad;
    }
}

TEST(ElectricalWires, ColoursByNameAndCode) {
    EXPECT_EQ(codeOf(kGreenYellow), QStringLiteral("GNYE"));
    EXPECT_EQ(nameOf(kGreenYellow), QStringLiteral("Green/yellow"));
    for (const char* text : {"GNYE", "gn/ye", "green-yellow", "Green and yellow", "GN YE"}) {
        EXPECT_EQ(wireColour(QLatin1String(text)), kGreenYellow) << text;
    }
    EXPECT_EQ(wireColour(QStringLiteral("gray")), (WireColour{Colour::Grey, {}}));
    EXPECT_EQ(wireColour(QStringLiteral("pink")), (WireColour{Colour::Pink, {}}));
    for (int i = 0; i < kColours; ++i) {
        for (int k = -1; k < kColours; ++k) {
            const WireColour c{static_cast<Colour>(i), k < 0 ? std::nullopt : std::optional(static_cast<Colour>(k))};
            EXPECT_EQ(wireColour(codeOf(c)), c);
            EXPECT_EQ(wireColour(nameOf(c)), c);
        }
        for (int k = 0; k < i; ++k) {
            EXPECT_NE(rgbOf(static_cast<Colour>(i)), rgbOf(static_cast<Colour>(k)));
        }
    }
    for (const char* bad : {"", "blurple", "RDX", "RD/", "RD/BU/WH", "XXYY"}) {
        const auto c = wireColour(QLatin1String(bad));
        EXPECT_TRUE(!c || std::string(bad) == "RD/") << bad;
    }
}

TEST(ElectricalWires, EveryLineOfTheStarterTableMakesSense) {
    const WireLibrary& library = standardWires();
    EXPECT_GE(library.wires.size(), 26);
    EXPECT_GE(library.cables.size(), 100);
    for (const WireType& t : library.wires) {
        EXPECT_TRUE(faultsOf(t).isEmpty()) << faultsOf(t).join('\n').toStdString();
        EXPECT_FALSE(t.source.isEmpty()) << t.name.toStdString();
        ASSERT_TRUE(t.diameter);
        EXPECT_GT(*t.diameter, t.size.copperDiameter());
        if (t.fixedBend) {
            EXPECT_GE(t.fixedBend->mm(*t.diameter), *t.diameter);
        }
    }
    for (const CableType& t : library.cables) {
        EXPECT_TRUE(faultsOf(t).isEmpty()) << faultsOf(t).join('\n').toStdString();
        EXPECT_FALSE(t.source.isEmpty()) << t.name.toStdString();
        ASSERT_TRUE(t.diameter && t.fixedBend && t.movingBend);
        EXPECT_GE(t.fixedBend->mm(*t.diameter), *t.diameter);
        // Insulation and jacket take room, but a cable is no pipe.
        const double copper = std::sqrt(4 / std::numbers::pi * t.cores.size() * t.cores.front().wire.size.mm2());
        EXPECT_GT(*t.diameter, 1.6 * copper) << t.name.toStdString();
        EXPECT_LT(*t.diameter, 9 * copper) << t.name.toStdString();
    }
    // Within a family, more of the same cores make a thicker and heavier cable.
    for (qsizetype i = 1; i < library.cables.size(); ++i) {
        const CableType &a = library.cables[i - 1], &b = library.cables[i];
        if (a.source == b.source && a.cores.front().wire.size == b.cores.front().wire.size) {
            EXPECT_GT(*b.diameter, *a.diameter) << b.name.toStdString();
            EXPECT_GT(*b.mass, *a.mass) << b.name.toStdString();
        }
    }
    const CableType* pairs = library.cable(QString::fromUtf8("LiYCY (TP) 4 x 2 x 0.25 mm²"));
    ASSERT_TRUE(pairs);
    ASSERT_EQ(pairs->cores.size(), 8);
    EXPECT_EQ(pairs->cores[2].twist, pairs->cores[3].twist);
    EXPECT_NE(pairs->cores[3].twist, pairs->cores[4].twist);
    EXPECT_EQ(pairs->shield, Shield::Braid);
    EXPECT_EQ(codeOf(*pairs->cores[1].wire.colour), QStringLiteral("BN"));
}

TEST(ElectricalWires, TablesAreWrittenAndReadBack) {
    WireLibrary library = standardWires();
    WireType odd;
    odd.name = QStringLiteral("Special, \"thin\"\nred; or blue");
    odd.size = {WireSize::Unit::Awg, -1};
    odd.diameter = 12.5;
    odd.colour = kGreenYellow;
    odd.fixedBend = Bend{25, false};
    odd.coldest = -60;
    library.wires << odd;
    CableType mixed;
    mixed.name = QStringLiteral("Mixed");
    for (int i = 0; i < 9; ++i) {
        Core c;
        c.wire.size = {WireSize::Unit::Mm2, i < 3 ? 2.5 : 0.5};
        c.wire.diameter = i < 3 ? 3.5 : 1.6;
        c.number = i == 4 ? QString() : QString::number(i + 1);
        c.twist = i < 5 ? 0 : i < 7 ? 1 : 2;
        mixed.cores << c;
    }
    mixed.cores[0].wire.colour = kGreenYellow;
    mixed.shield = Shield::FoilAndBraid;
    mixed.twistShield = Shield::Foil;
    mixed.drain = WireSize{WireSize::Unit::Awg, 24};
    mixed.jacket = WireColour{Colour::Black, {}};
    library.cables << mixed;
    EXPECT_EQ(wiresFrom(wiresCsv(library.wires)), library.wires);
    EXPECT_EQ(cablesFrom(cablesCsv(library.cables)), library.cables);
    EXPECT_TRUE(cablesCsv({mixed}).contains("3 x 2.5 mm² + 2 x 0.5 mm² + 2 x 2 x 0.5 mm²"));

    // The files that come with the program are as we would write them.
    const auto plain = [](QByteArray csv) { return csv.replace("\r\n", "\n").replace("\xEF\xBB\xBF", ""); };
    EXPECT_EQ(plain(wiresCsv(standardWires().wires)), plain(resource(":/electrical/wires.csv")));
    EXPECT_EQ(plain(cablesCsv(standardWires().cables)), plain(resource(":/electrical/cables.csv")));
}

TEST(ElectricalWires, TablesFromOtherPrograms) {
    // Inches with the sign that also quotes cells, columns in another order, one of their own.
    const auto wires = wiresFrom("Shelf,Diameter,SIZE,Name,Colour\r\n4,\"0.063\"\"\",22 AWG,\"Hook-up, thin\",white/blue\r\n\r\n,1.6 mm,\"0,5\",Other,\r\n");
    ASSERT_EQ(wires.size(), 2);
    EXPECT_NEAR(*wires[0].diameter, 1.6002, 1e-9);
    EXPECT_EQ(wires[0].name, QStringLiteral("Hook-up, thin"));
    EXPECT_EQ(codeOf(*wires[0].colour), QStringLiteral("WHBU"));
    EXPECT_EQ(wires[1].size, (WireSize{WireSize::Unit::Mm2, 0.5}));
    EXPECT_FALSE(wires[1].colour || wires[1].mass);

    // Semicolons and decimal commas, a column in inches.
    const auto more = wiresFrom("sep=;\nName;Size;Diameter (in);Fixed bend\nA;0,75;0,1;4x\nB;18 AWG;0,1;12,7 mm\n");
    EXPECT_NEAR(*more[0].diameter, 2.54, 1e-9);
    EXPECT_NEAR(more[0].fixedBend->mm(*more[0].diameter), 10.16, 1e-9);
    EXPECT_NEAR(more[1].fixedBend->mm(*more[1].diameter), 12.7, 1e-9);

    const auto cable = cablesFrom("Name,Cores,Colours,Shield\nY,7G1.5,BK,Braid\n");
    EXPECT_EQ(cable[0].cores.size(), 7);
    EXPECT_EQ(cable[0].cores[6].wire.size, (WireSize{WireSize::Unit::Mm2, 1.5}));
    EXPECT_EQ(cable[0].cores[6].wire.colour, (WireColour{Colour::Black, {}}));

    const std::pair<const char*, const char*> bad[]{
        {"", "empty"}, {"Name\nA", "no column \"size\""}, {"Name,Size\n\"A,1", "quotes"}, {"Name,Size\nA,big", "Line 2: \"big\""},
        {"Name,Size\nA,1\nA,2", "Line 3: \"A\" is there twice"}, {"Name,Size\n,1", "name is missing"}, {"Name,Size\nA,", "size is missing"},
        {"Name,Size,Size\nA,1,1", "twice"}, {"Name,Size,Resistance (ohm/kft)\nA,1,1", "ohm/kft"}, {"Name,Size,Diameter (ft)\nA,1,1", "in ft"},
        {"Name,Size\nA,1,5", "more cells"}, {"Name,Size,Diameter\nA,1,-2", "\"-2\""}, {"Name,Size,Mass (kg/km)\nA,1,0", "\"0\""}};
    for (const auto& [csv, why] : bad) {
        const std::string said = reason([&] { wiresFrom(csv); });
        EXPECT_NE(said.find(why), std::string::npos) << csv << "\n" << said;
    }
    EXPECT_NE(reason([] { cablesFrom("Name,Cores,Colours\nA,3 x 1,BK BN"); }).find("3 cores, but 2"), std::string::npos);
    EXPECT_NE(reason([] { cablesFrom("Name,Cores\nA,9999 x 1"); }).find("9999"), std::string::npos);
}

TEST(ElectricalWires, WhatCannotBeRightIsSaid) {
    WireType t;
    t.name = QStringLiteral("T");
    t.size = {WireSize::Unit::Mm2, 1.5};
    t.diameter = 1.2;
    t.mass = 5;
    t.resistance = 40;
    t.fixedBend = Bend{0.5, true};
    t.coldest = 80, t.hottest = 20;
    EXPECT_EQ(faultsOf(t).size(), 5);
    EXPECT_EQ(faultsOf(WireType{}).size(), 1);
    EXPECT_EQ(faultsOf(CableType{}).size(), 1);
    CableType c;
    c.name = QStringLiteral("C");
    c.cores = {Core{t, QStringLiteral("1"), 1}, Core{t, QStringLiteral("1"), 0}, Core{t, {}, 1}};
    c.drain = t.size;
    c.diameter = 2;
    const QString said = faultsOf(c).join('\n');
    for (const char* part : {"number 1", "follow each other", "do not fit", "drain", "thicker than the core"}) {
        EXPECT_TRUE(said.contains(QLatin1String(part))) << part << "\n" << said.toStdString();
    }
}

TEST(ElectricalWires, YourOwnTableTakesThePlaceOfOurs) {
    WireLibrary library = standardWires();
    const auto count = library.wires.size();
    WireType own = library.wires.front(), other = own;
    own.diameter = 9;
    other.name = QStringLiteral("Mine");
    library.add({{own, other}, {}});
    EXPECT_EQ(library.wires.size(), count + 1);
    EXPECT_EQ(library.wire(own.name)->diameter, 9);
    EXPECT_TRUE(library.wire(QStringLiteral("Mine")));
    EXPECT_FALSE(library.wire(QStringLiteral("Nobody's")) || library.cable(QStringLiteral("Mine")));
}

TEST(ElectricalWires, ColourRules) {
    for (const ColourRules& rules : colourPresets()) {
        EXPECT_FALSE(rules.name.isEmpty() || rules.source.isEmpty() || rules.colours.empty());
        const ColourRules back = colourRulesFrom(colourRulesCsv(rules));
        EXPECT_EQ(back.colours, rules.colours);
    }
    EXPECT_EQ(colourPresets().front().colourOf(CircuitKind::ProtectiveEarth), kGreenYellow);
    EXPECT_FALSE(colourPresets().front().colourOf(CircuitKind::Signal));
    for (int i = 0; i < kCircuitKinds; ++i) {
        const auto kind = static_cast<CircuitKind>(i);
        EXPECT_EQ(circuitKind(keyOf(kind)), kind);
        EXPECT_FALSE(nameOf(kind).isEmpty());
    }
    EXPECT_NE(reason([] { colourRulesFrom("Circuit,Colour\nsupply,red\nsupply,blue"); }).find("twice"), std::string::npos);
    EXPECT_NE(reason([] { colourRulesFrom("Circuit,Colour\nsteam,red"); }).find("steam"), std::string::npos);
}

TEST(ElectricalWires, TablesOfAnyMaker) {
    const auto rows = doc::csv::read("a\t\"b\tc\"\r\n\r\n\"d\"\"e\"\tf");
    ASSERT_TRUE(rows);
    EXPECT_EQ(rows->rows, (QList<QStringList>{{"a", "b\tc"}, {"d\"e", "f"}}));
    EXPECT_EQ(doc::csv::line({"a", "b,c", "0.1\"", " d"}), QStringLiteral("a,\"b,c\",\"0.1\"\"\",\" d\""));
    EXPECT_FALSE(doc::csv::read("a,\"b\nc"));
    EXPECT_FALSE(doc::csv::read("a,b\"c"));
}
