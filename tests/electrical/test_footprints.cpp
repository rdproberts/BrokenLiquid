// Footprints: worked out from package dimensions, checked, written and read.

#include "board/Packages.h"
#include "drawing/Output.h"

#include <QCoreApplication>
#include <QFile>
#include <QGuiApplication>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>

using namespace bl;
using namespace bl::board;
using nlohmann::json;
using planar::Area;

namespace {

constexpr Length operator""_mm(long double mm) { return static_cast<Length>(mm * 1e6L + (mm < 0 ? -0.5L : 0.5L)); }

// Dimensions from the makers' drawings: CRCW chip resistors (Vishay 28773), DO-214AC (Vishay 88746), SOT-23, TSSOP-8 and
// DFN 3x3 (Alpha & Omega PO-00001, PO-00003, PO-00136), M8.15, M16.3, Q48.7x7A, L32.5x5B, BJG100 and E8.3 (Renesas).
Package chip(const char* name, Range length, Range width, Range ends, Range height) {
    Package p;
    p.name = name;
    p.span = length, p.leadWidth = width, p.foot = ends, p.height = height;
    return p;
}
Package leaded(PackageKind kind, const char* name, int pins, double pitch, Range span, Range foot, Range width, Range across, Range along, Range height) {
    Package p;
    p.name = name;
    p.kind = kind, p.pins = pins, p.pitch = pitch;
    p.span = span, p.foot = foot, p.leadWidth = width, p.bodyAcross = across, p.bodyAlong = along, p.height = height;
    return p;
}

Package sma() { return leaded(PackageKind::Moulded, "SMA", 2, 0, {4.93, 5.28}, {0.76, 1.52}, {1.25, 1.65}, {3.99, 4.5}, {2.54, 2.79}, {1.98, 2.29}); }
Package sot23() {
    Package p = leaded(PackageKind::SmallOutline, "SOT-23", 6, 0.95, {2.6, 3.0}, {0.3, 0.6}, {0.3, 0.5}, {1.4, 1.8}, {2.8, 3.1}, {0.9, 1.25});
    p.without = {"2", "4", "6"};
    return p;
}
Package soic8() { return leaded(PackageKind::SmallOutline, "SOIC-8", 8, 1.27, {5.8, 6.2}, {0.4, 1.27}, {0.33, 0.51}, {3.8, 4.0}, {4.8, 5.0}, {1.35, 1.75}); }
Package soic16() { return leaded(PackageKind::SmallOutline, "SOIC-16W", 16, 1.27, {10.0, 10.65}, {0.4, 1.27}, {0.33, 0.51}, {7.4, 7.6}, {10.1, 10.5}, {2.35, 2.65}); }
Package tssop8() { return leaded(PackageKind::SmallOutline, "TSSOP-8", 8, 0.65, 6.4, {0.45, 0.75}, {0.19, 0.3}, {4.3, 4.5}, {2.9, 3.1}, 1.2); }
Package lqfp48() { return leaded(PackageKind::Quad, "LQFP-48", 48, 0.5, 9.0, {0.45, 0.75}, {0.17, 0.27}, 7.0, 7.0, 1.6); }
Package qfn32() {
    Package p = leaded(PackageKind::NoLeadFour, "QFN-32", 32, 0.5, {4.95, 5.05}, {0.3, 0.5}, {0.18, 0.3}, {}, {}, {0.8, 1.0});
    p.thermalAcross = p.thermalAlong = {3.15, 3.45};
    return p;
}
Package dfn8() { return leaded(PackageKind::NoLeadTwo, "DFN-8", 8, 0.65, {2.9, 3.1}, {0.27, 0.37}, {0.35, 0.45}, {}, {2.9, 3.1}, {0.7, 0.8}); }
Package bga100() { return leaded(PackageKind::BallGrid, "BGA-100", 100, 0.8, {}, {}, {0.419, 0.519}, {8.9, 9.1}, {8.9, 9.1}, {0.99, 1.19}); }
Package dip8() {
    Package p = leaded(PackageKind::DualInLine, "DIP-8", 8, 2.54, 7.62, {}, {0.356, 0.558}, {6.1, 7.11}, {9.01, 10.16}, 5.33);
    p.leadThickness = {0.204, 0.355};
    return p;
}
Package header(int pins, int columns = 1) {
    Package p = leaded(PackageKind::Header, "Header", pins, 2.54, {}, {}, {0.62, 0.66}, {}, {}, 8.5);
    p.pinsAcross = columns;
    return p;
}

struct Case {
    Package package;
    double length, width, x, y;  // pad 1 worked out by hand with the formulas, apart from the program: its size and place
    double outer, inner, across; // the land pattern its maker recommends: over the rows, between them, width of a pad
    const char* why = nullptr;   // an edge is more than 0.1 mm from it
};
std::vector<Case> cases() {
    return {
        {chip("0402", {0.9, 1.1}, {0.45, 0.55}, {0.1, 0.3}, {0.25, 0.35}), 0.573, 0.623, -0.486, 0, 1.50, 0.40, 0.60},
        {chip("0603", {1.5, 1.7}, {0.7, 0.9}, {0.1, 0.5}, {0.35, 0.55}), 0.931, 0.945, -0.807, 0, 2.50, 0.70, 1.00},
        {chip("0805", {1.9, 2.1}, {1.1, 1.4}, {0.15, 0.55}, {0.4, 0.6}), 0.981, 1.432, -0.982, 0, 2.80, 1.00, 1.45},
        {chip("1206", {2.95, 3.15}, {1.45, 1.65}, {0.25, 0.65}, {0.5, 0.65}), 1.081, 1.695, -1.457, 0, 4.05, 1.75, 1.80},
        {sma(), 2.128, 1.874, -1.690, 0, 4.92, 1.88, 1.68, "the maker gives the least length of a pad and the greatest gap"},
        {sot23(), 1.566, 0.645, -1.229, 0.95, 3.20, 1.60, 0.80, "the maker's pads barely reach past the feet, for the closest boards"},
        {soic8(), 2.124, 0.659, -2.550, 1.905, 7.40, 3.00, 0.60},
        {soic16(), 2.207, 0.659, -4.729, 4.445, 10.617, 7.417, 0.61, "the maker leaves no room for a fillet at the toe of the longest leads"},
        {tssop8(), 1.638, 0.450, -2.952, 0.975, 7.00, 5.00, 0.40, "the maker's pads are as long as the feet and no longer"},
        {lqfp48(), 1.488, 0.300, -4.327, 2.75, 9.80, 6.60, 0.30, "the maker gives the heel more and the toe less"},
        {qfn32(), 0.620, 0.300, -2.352, 1.75, 5.40, 4.20, 0.23},
        {dfn8(), 0.673, 0.450, -1.336, 0.975, 3.21, 2.31, 0.45, "ours reach further under the body, for the shortest contacts"},
    };
}

const Pad& pad(const Footprint& f, const QString& number) {
    for (const Pad& p : f.pads) {
        if (p.number == number) {
            return p;
        }
    }
    throw std::runtime_error("no pad " + number.toStdString());
}

template <class F> std::string reason(F&& f) {
    try {
        f();
    } catch (const std::runtime_error& e) {
        return e.what();
    }
    return "accepted";
}

std::string faults(const Footprint& f) { return faultsOf(f).join("; ").toStdString(); }

// Packages of all kinds and sizes, more than anybody has a drawing for here.
std::vector<Package> many() {
    std::vector<Package> all{sma(), sot23(), soic8(), soic16(), tssop8(), lqfp48(), qfn32(), dfn8(), bga100(), dip8(), header(1), header(2), header(5), header(40, 2), header(12, 3)};
    for (const Case& c : cases()) {
        all.push_back(c.package);
    }
    all.push_back(chip("0201", {0.57, 0.63}, {0.27, 0.33}, {0.1, 0.2}, 0.3));
    all.push_back(chip("2512", {6.2, 6.5}, {3.0, 3.3}, {0.4, 0.8}, 0.7));
    all.push_back(chip("LED", {1.5, 1.7}, {0.7, 0.9}, {0.2, 0.4}, 0.7));
    all.back().polarised = true;
    for (int pins = 4; pins <= 56; pins += 4) {
        for (const auto& [pitch, width] : {std::pair(1.27, Range(0.33, 0.51)), std::pair(0.65, Range(0.19, 0.3)), std::pair(0.5, Range(0.17, 0.27)), std::pair(0.4, Range(0.13, 0.23))}) {
            const double along = pins / 2 * pitch + 0.4;
            all.push_back(leaded(PackageKind::SmallOutline, "SO", pins, pitch, {6.2, 6.6}, {0.45, 0.75}, width, {4.3, 4.5}, {along - 0.1, along + 0.1}, 1.2));
        }
        for (const auto& [pitch, width] : {std::pair(0.65, Range(0.25, 0.35)), std::pair(0.5, Range(0.18, 0.3)), std::pair(0.4, Range(0.15, 0.25))}) {
            const double size = (pins / 4 - 1) * pitch + 1.5, pad = size - 1.7;
            all.push_back(leaded(PackageKind::NoLeadFour, "QFN", pins, pitch, {size - 0.1, size + 0.1}, {0.3, 0.5}, width, {}, {}, 0.9));
            if (pad > 0.3) {
                all.back().thermalAcross = all.back().thermalAlong = {pad - 0.1, pad + 0.1};
            }
            const double body = (pins / 4 - 1) * pitch + 1.6;
            all.push_back(leaded(PackageKind::Quad, "QFP", pins, pitch, {body + 1.8, body + 2.2}, {0.45, 0.75}, width, body, body, 1.6));
        }
    }
    all.push_back(leaded(PackageKind::BallGrid, "BGA", 1156, 1.0, {}, {}, {0.5, 0.7}, 35.0, 35.0, 2.4));
    all.push_back(leaded(PackageKind::BallGrid, "WLCSP", 8, 0.5, {}, {}, {0.23, 0.29}, 1.0, 2.0, 0.6));
    all.back().pinsAcross = 2;
    return all;
}

drawing::P2 mmOf(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

// The footprints of the cases in a row of cells, ten times as large.
drawing::Display sheetOf(const std::vector<Package>& packages) {
    drawing::Display sheet{420, 297, {}};
    double x = 6, y = 291, row = 0;
    const auto outline = [&](const Area& area, Point at, drawing::Layer on, double scale, drawing::P2 to) {
        for (const auto& ring : area.rings()) {
            std::vector<drawing::P2> points;
            for (Point p : ring) {
                points.push_back(to + mmOf(p - at) * scale);
            }
            points.push_back(points.front());
            sheet.items.push_back({on, {}, -1, drawing::Curve2::polyline(std::move(points))});
        }
    };
    for (const Package& p : packages) {
        const Footprint f = footprintOf(p);
        const double width = 2 * planar::toMm(f.courtyard[2].x), height = 2 * planar::toMm(f.courtyard[2].y), scale = width > 9 || height > 9 ? 5.0 : 10.0;
        const double w = std::max(width * scale, 45.0) + 5, h = (height + 3.6) * scale + 6;
        if (x + w > 414) {
            x = 6, y -= row, row = 0;
        }
        sheet.items.push_back({drawing::Layer::Format, {}, -1, drawing::Label{{x, y - 3}, f.name, 2.5}});
        const drawing::P2 middle{x + 0.5 * w, y - 6 - (0.5 * height + 1.8) * scale};
        for (const Pad& pad : f.pads) {
            outline(copperOf(pad), {}, drawing::Layer::Visible, scale, middle);
            outline(holeOf(pad), {}, drawing::Layer::Visible, scale, middle);
        }
        for (const Print& print : f.prints) {
            outline(areaOf(print), {}, print.layer.kind == LayerKind::Silkscreen ? drawing::Layer::Visible : drawing::Layer::Hidden, scale, middle);
        }
        outline(Area({f.courtyard.begin(), f.courtyard.end()}), {}, drawing::Layer::Centre, scale, middle);
        x += w, row = std::max(row, h);
    }
    return sheet;
}

} // namespace

TEST(BoardFootprints, PadsAreAsWorkedOutByHand) {
    const auto near = [](Length made, double mm, const char* what) { EXPECT_LE(std::abs(planar::toMm(made) - mm), 0.0100001) << what; };
    for (const Case& c : cases()) {
        SCOPED_TRACE(c.package.name.toStdString());
        const Pad one = pad(footprintOf(c.package), "1");
        near(one.size.x, c.length, "length");
        near(one.size.y, c.width, "width");
        near(one.at.x, c.x, "x");
        near(one.at.y, c.y, "y");
    }
    // Balls of 0.469 mm less a fifth; the maker gives 0.365.
    const Pad ball = pad(footprintOf(bga100()), "A1");
    near(ball.size.x, 0.375, "ball");
    near(ball.at.x, -3.6, "x");
    near(ball.at.y, 3.6, "y");
    // The greatest diagonal of the leads, 0.661 and 0.933 mm, with 0.2 mm of room, to the next 0.05 mm; 0.3 mm round it.
    const Pad lead = pad(footprintOf(dip8()), "1"), pin = pad(footprintOf(header(4)), "1");
    near(lead.hole->width, 0.90, "hole");
    near(lead.size.x, 1.50, "pad");
    near(lead.at.x, -3.81, "x");
    near(lead.at.y, 3.81, "y");
    near(pin.hole->width, 1.15, "hole");
    near(pin.size.x, 1.75, "pad");
    near(pin.at.x, 0.0, "x");
    near(pin.at.y, 3.81, "y");
}

TEST(BoardFootprints, PadsAgreeWithTheirMakers) {
    for (const Case& c : cases()) {
        const Pad one = pad(footprintOf(c.package), "1");
        const double x = -planar::toMm(one.at.x), half = 0.5 * planar::toMm(one.size.x);
        const double outer = x + half - 0.5 * c.outer, inner = x - half - 0.5 * c.inner, side = 0.5 * (planar::toMm(one.size.y) - c.across);
        const double most = std::max({std::abs(outer), std::abs(inner), std::abs(side)});
        EXPECT_EQ(most > 0.1, c.why != nullptr) << c.package.name.toStdString() << ": outside " << outer << ", inside " << inner << ", sides " << side;
        EXPECT_LT(most, 0.55) << c.package.name.toStdString();
    }
}

TEST(BoardFootprints, NumbersGoRoundThePackage) {
    const auto at = [](const Footprint& f, const char* number) { return mmOf(pad(f, number).at); };
    const auto lqfp = footprintOf(lqfp48());
    ASSERT_EQ(lqfp.pads.size(), 48);
    for (const auto& [number, x, y] : {std::tuple("1", -1, 2.75), std::tuple("12", -1, -2.75), std::tuple("25", 1, -2.75), std::tuple("36", 1, 2.75)}) {
        EXPECT_EQ(at(lqfp, number).x > 0, x > 0) << number;
        EXPECT_NEAR(at(lqfp, number).y, y, 1e-9) << number;
    }
    for (const auto& [number, x, y] : {std::tuple("13", -2.75, -1), std::tuple("24", 2.75, -1), std::tuple("37", 2.75, 1), std::tuple("48", -2.75, 1)}) {
        EXPECT_NEAR(at(lqfp, number).x, x, 1e-9) << number;
        EXPECT_EQ(at(lqfp, number).y > 0, y > 0) << number;
    }
    const auto qfn = footprintOf(qfn32());
    EXPECT_EQ(qfn.pads.size(), 33);
    EXPECT_EQ(pad(qfn, "33").at, Point{});
    EXPECT_EQ(pad(qfn, "33").size, (Point{3.3_mm, 3.3_mm}));

    // Not square: 7 above and below, 12 on the sides.
    Package oblong = leaded(PackageKind::Quad, "QFP-38", 38, 0.5, 6.0, {0.45, 0.75}, {0.17, 0.27}, 4.0, 7.0, 1.6);
    oblong.spanAlong = 9.0;
    oblong.pinsAcross = 7;
    const auto quad = footprintOf(oblong);
    EXPECT_NEAR(at(quad, "12").y, -2.75, 1e-9);
    EXPECT_NEAR(at(quad, "13").x, -1.5, 1e-9);
    EXPECT_NEAR(at(quad, "20").y, -2.75, 1e-9);
    EXPECT_NEAR(at(quad, "38").x, -1.5, 1e-9);
    EXPECT_NEAR(at(quad, "13").y + 1.5, at(quad, "1").x, 0.011);

    // Three leads, five leads, seven with the number of the missing one kept, and one wide lead opposite.
    const auto three = footprintOf(sot23());
    ASSERT_EQ(three.pads.size(), 3);
    EXPECT_NEAR(at(three, "2").y, -0.95, 1e-9);
    EXPECT_TRUE(at(three, "3").x > 0 && at(three, "3").y == 0.0);
    Package five = sot23();
    five.without = {"5"};
    const auto sot5 = footprintOf(five);
    EXPECT_TRUE(at(sot5, "4").y < 0 && at(sot5, "5").y > 0 && at(sot5, "5").x > 0);
    Package seven = soic8();
    seven.without = {"6"};
    seven.closeUp = false;
    const auto so7 = footprintOf(seven);
    EXPECT_EQ(so7.pads.size(), 7);
    EXPECT_NEAR(at(so7, "7").y, 0.635, 1e-9);
    EXPECT_THROW(pad(so7, "6"), std::runtime_error);
    Package tab = leaded(PackageKind::SmallOutline, "SOT-223", 4, 2.3, {6.7, 7.3}, {0.75, 1.15}, {0.6, 0.84}, {3.3, 3.7}, {6.3, 6.7}, 1.8);
    tab.tab = {2.9, 3.15};
    const auto sot223 = footprintOf(tab);
    ASSERT_EQ(sot223.pads.size(), 4);
    EXPECT_TRUE(at(sot223, "4").x > 0 && at(sot223, "4").y == 0.0 && pad(sot223, "4").size.y > 3.0_mm);
    EXPECT_NEAR(at(sot223, "3").y, -2.3, 1e-9);
    EXPECT_EQ(faults(sot223), "");

    const auto bga = footprintOf(bga100());
    EXPECT_EQ(bga.pads.size(), 100);
    EXPECT_NEAR(at(bga, "A10").x, 3.6, 1e-9);
    EXPECT_NEAR(at(bga, "K1").y, -3.6, 1e-9);
    EXPECT_THROW(pad(bga, "I1"), std::runtime_error);
    EXPECT_EQ(ballRow(1), "A");
    EXPECT_EQ(ballRow(9), "J");
    EXPECT_EQ(ballRow(20), "Y");
    EXPECT_EQ(ballRow(21), "AA");
    EXPECT_EQ(ballRow(41), "BA");
    Package open = bga100();
    open.without = {"E5", "E6", "F5", "F6"};
    EXPECT_EQ(footprintOf(open).pads.size(), 96);

    const auto dip = footprintOf(dip8());
    EXPECT_TRUE(at(dip, "4").x < 0 && at(dip, "4").y < 0 && at(dip, "5").x > 0 && at(dip, "5").y < 0 && at(dip, "8").y > 0);
    EXPECT_EQ(pad(dip, "1").shape, PadShape::Rectangle);
    EXPECT_EQ(pad(dip, "2").shape, PadShape::Circle);
    const auto pins = footprintOf(header(10, 2));
    EXPECT_TRUE(at(pins, "2").x > 0 && at(pins, "2").y == at(pins, "1").y && at(pins, "3").x < 0 && at(pins, "3").y < at(pins, "1").y);
}

TEST(BoardFootprints, WrongDimensionsAreRefused) {
    const auto why = [](Package p) { return reason([&] { footprintOf(p); }); };
    const auto with = [&](auto&& change) {
        Package p = soic8();
        change(p);
        return why(p);
    };
    EXPECT_EQ(with([](Package&) {}), "accepted");
    EXPECT_EQ(with([](Package& p) { p.foot = {1.27, 0.4}; }), "Length of the soldered part: the smallest size is larger than the greatest. Swap them.");
    EXPECT_EQ(with([](Package& p) { p.leadWidth = {}; }), "Lead width is missing.");
    EXPECT_EQ(with([](Package& p) { p.leadWidth = {-0.1, 0.3}; }), "Lead width must be above zero and at most 200 mm.");
    EXPECT_EQ(with([](Package& p) { p.span = {5.8, NAN}; }), "Span over the leads must be above zero and at most 200 mm.");
    EXPECT_EQ(with([](Package& p) { p.name.clear(); }), "The package has no name.");
    EXPECT_EQ(with([](Package& p) { p.pins = 0; }), "The number of pins must be from 1 to 5000.");
    EXPECT_EQ(with([](Package& p) { p.pins = 7; }), "There is a different number of pins on both sides.");
    EXPECT_EQ(with([](Package& p) { p.pitch = 0; }), "The pitch must be above zero.");
    EXPECT_EQ(with([](Package& p) { p.pitch = 0.5; }), "The pins are wider than their pitch.");
    EXPECT_EQ(with([](Package& p) { p.pins = 16; }), "The pins do not fit along the body. Check the pitch, and which side of the body is the longer one.");
    EXPECT_EQ(with([](Package& p) { p.span = {3.6, 3.7}; }), "The leads end inside the body. Give the span from the end of one lead to the end of the lead opposite.");
    EXPECT_EQ(with([](Package& p) { p.foot = {3.0, 3.2}; }), "The soldered parts of two leads opposite are longer than the package.");
    EXPECT_EQ(with([](Package& p) { p.thermalAcross = 2.0; }), "The thermal pad needs both sizes.");
    EXPECT_EQ(with([](Package& p) { p.thermalAcross = 6.9, p.thermalAlong = 3.0; }),
              "There is no room for the pads. Check the length of the soldered part and the size of the thermal pad.");
    EXPECT_EQ(with([](Package& p) { p.without = {"9"}; }), "There is no place 9 to leave empty.");
    EXPECT_EQ(with([](Package& p) { p.without = {"1", "2", "3", "4", "5", "6", "7", "8"}; }), "No pins are left.");

    Package quad = lqfp48();
    quad.pins = 46;
    EXPECT_EQ(why(quad), "The pins do not go round evenly. Say how many are on the upper side.");
    Package balls = bga100();
    balls.pins = 90;
    EXPECT_EQ(why(balls), "The balls do not fill their rows. Give the number of columns, and leave places empty where no ball is.");
    balls = bga100();
    balls.pitch = 1.27;
    EXPECT_EQ(why(balls), "The balls do not fit under the body. Check the pitch.");
    Package pins = header(7, 2);
    EXPECT_EQ(why(pins), "The pins do not fill their rows.");
    pins = header(8, 2);
    pins.pitch = 1.0;
    EXPECT_EQ(why(pins), "The holes are too close to each other for pads round them.");
    Package two = sma();
    two.pins = 3;
    EXPECT_EQ(why(two), "A package of this kind has two pins.");
}

class BoardFootprintDensity : public testing::TestWithParam<Density> {};
INSTANTIATE_TEST_SUITE_P(All, BoardFootprintDensity, testing::Values(Density::Compact, Density::Normal, Density::Generous));

TEST_P(BoardFootprintDensity, EveryFootprintPassesItsCheck) {
    for (const Package& p : many()) {
        const Footprint f = footprintOf(p, GetParam());
        ASSERT_EQ(faults(f), "") << p.name.toStdString() << " with " << p.pins << " pins, pitch " << p.pitch;
        ASSERT_EQ(footprintFrom(json::parse(toJson(f).dump())), f) << p.name.toStdString();
    }
}

TEST(BoardFootprints, DensitiesAndRules) {
    const auto compact = footprintOf(soic8(), Density::Compact), normal = footprintOf(soic8()), generous = footprintOf(soic8(), Density::Generous);
    EXPECT_LT(compact.pads[0].size.x, normal.pads[0].size.x);
    EXPECT_LT(normal.pads[0].size.x, generous.pads[0].size.x);
    EXPECT_LT(normal.courtyard[2].x, generous.courtyard[2].x);

    LandRules rules;
    EXPECT_EQ(toJson(landRulesFrom(json::object())), toJson(rules));
    rules.goals[LandRules::Gull][1].toe = 0.6;
    rules.gap = 0.15;
    const LandRules read = landRulesFrom(json::parse(toJson(rules).dump()));
    EXPECT_EQ(toJson(read), toJson(rules));
    const Pad wider = pad(footprintOf(soic8(), Density::Normal, read), "1");
    EXPECT_NEAR(planar::toMm(wider.size.x / 2 - wider.at.x) - planar::toMm(normal.pads[0].size.x / 2 - normal.pads[0].at.x), 0.1, 0.011);
    EXPECT_EQ(landRulesFrom(json::parse(R"({"goals": {"gull-wing": {"normal": {"toe": 0.6}}}})")).goals[LandRules::Gull][1].heel, 0.35);
    EXPECT_EQ(reason([] { landRulesFrom(json::parse(R"({"gap": "wide"})")); }), "\"gap\" is not a number that can be used here");
    EXPECT_EQ(reason([] { landRulesFrom(json::parse(R"({"goals": {"gull-wing": {"normal": {"toe": 99}}}})")); }), "\"toe\" is not a number that can be used here");
    EXPECT_EQ(reason([] { landRulesFrom(json::parse(R"({"goals": 3})")); }), "the rules for pads cannot be read");
}

TEST(BoardFootprints, ThermalPadsGetTheirPasteInWindows) {
    const Footprint f = footprintOf(qfn32());
    std::vector<Area> windows;
    for (const Print& print : f.prints) {
        if (print.layer.kind == LayerKind::Paste) {
            windows.push_back(areaOf(print));
        }
    }
    ASSERT_EQ(windows.size(), 4u);
    const Area pad33 = copperOf(pad(f, "33")), all = Area::join(windows);
    EXPECT_FALSE(pad(f, "33").hasPaste);
    EXPECT_TRUE(all.subtract(pad33).empty());
    EXPECT_NEAR(all.area() / pad33.area(), 0.65, 0.02);
    EXPECT_GT(windows[0].distance(windows[1]), 200'000.0);
}

TEST(BoardFootprints, PadsHaveTheirShapes) {
    const auto area = [](const Pad& p) { return copperOf(p).area() / 1e12; };
    Pad p;
    p.at = {1.0_mm, 2.0_mm};
    p.size = {2.0_mm, 1.0_mm};
    EXPECT_DOUBLE_EQ(area(p), 2.0);
    p.angle = 90;
    EXPECT_EQ(copperOf(p), Area::rectangle({0.5_mm, 1.0_mm}, {1.5_mm, 3.0_mm}));
    p.angle = 30;
    EXPECT_NEAR(area(p), 2.0, 1e-5);
    EXPECT_TRUE(copperOf(p).contains(p.at + Point{0.85_mm, 0.48_mm}));
    EXPECT_FALSE(copperOf(p).contains(p.at + Point{0.85_mm, -0.48_mm}));
    p.shape = PadShape::Rounded;
    p.corner = 0.25_mm;
    EXPECT_NEAR(area(p), 2.0 - (4 - std::numbers::pi) * 0.0625, 1e-3);
    p.shape = PadShape::Obround;
    EXPECT_NEAR(area(p), 1.0 + std::numbers::pi / 4, 2e-3);
    p.shape = PadShape::Circle;
    EXPECT_NEAR(area(p), std::numbers::pi, 4e-3);
    p.shape = PadShape::Polygon;
    p.outline = {{0, 0}, {1.0_mm, 0}, {0, 1.0_mm}};
    p.angle = 180;
    EXPECT_DOUBLE_EQ(area(p), 0.5);
    EXPECT_TRUE(copperOf(p).contains({0.75_mm, 1.75_mm}));

    Pad slot;
    slot.shape = PadShape::Obround;
    slot.size = {3.0_mm, 1.6_mm};
    slot.hole = Hole{2.2_mm, 0.8_mm};
    slot.angle = 90;
    EXPECT_NEAR(holeOf(slot).area() / 1e12, 1.4 * 0.8 + std::numbers::pi * 0.16, 2e-3);
    EXPECT_EQ(holeOf(slot).bounds().high, (Point{0.4_mm, 1.1_mm}));
    Pad screw;
    screw.shape = PadShape::Circle;
    screw.size = {3.2_mm, 3.2_mm};
    screw.hole = Hole{3.2_mm, 3.2_mm, false};
    EXPECT_TRUE(copperOf(screw).empty());
    EXPECT_FALSE(holeOf(screw).empty());

    const auto ink = [](decltype(Print::shape) shape) { return areaOf(Print{{LayerKind::Silkscreen}, std::move(shape)}).area() / 1e12; };
    EXPECT_NEAR(ink(PrintLine{{}, {}, 1.0_mm}), std::numbers::pi / 4, 2e-3);
    EXPECT_NEAR(ink(PrintArc{{}, 1.0_mm, 0.2_mm}), std::numbers::pi * 0.4, 4e-3);
    EXPECT_NEAR(ink(PrintArc{{}, 1.0_mm, 0.2_mm, 90, 180}), std::numbers::pi * 0.21, 4e-3);
}

TEST(BoardFootprints, TheCheckFindsMistakes) {
    const Footprint good = footprintOf(soic8());
    EXPECT_EQ(faults(good), "");
    const auto with = [&](auto&& change) {
        Footprint f = good;
        change(f);
        return faults(f);
    };
    EXPECT_EQ(with([](Footprint& f) { f.name.clear(); }), "The footprint has no name");
    EXPECT_EQ(with([](Footprint& f) { f.pads[1].at = f.pads[0].at + Point{0.1_mm, 0}; }), "The pads 1 and 2 touch");
    EXPECT_EQ(with([](Footprint& f) { f.pads[1].at = f.pads[0].at - Point{0, 0.71_mm}; }), "The pads 1 and 2 are only 0.05 mm apart");
    EXPECT_EQ(with([](Footprint& f) { f.pads[1].at = f.pads[0].at, f.pads[1].bottom = true; }), "");
    EXPECT_EQ(with([](Footprint& f) { f.pads[1].number = "1"; }), "The number 1 is on two pads");
    EXPECT_EQ(with([](Footprint& f) { f.pads[1].number = "1", f.shared = {"1"}; }), "");
    EXPECT_EQ(with([](Footprint& f) {
                  Pad bridge = f.pads[0]; // touches both, so all three are one
                  bridge.at.y -= 0.635_mm;
                  f.pads[1].number = "1";
                  f.pads << bridge;
              }), "");
    EXPECT_EQ(with([](Footprint& f) { f.pads[2].size = {}; }), "Pad 3 has no size");
    EXPECT_EQ(with([](Footprint& f) { f.pads[2].hole = Hole{0.7_mm, 0.7_mm}; }), "The hole of pad 3 leaves no copper round it");
    EXPECT_EQ(with([](Footprint& f) { f.prints << Print{{LayerKind::Silkscreen}, PrintLine{{-5.0_mm, 1.9_mm}, {-1.0_mm, 1.9_mm}, 0.12_mm}}; }), "There is print on pad 1");
    EXPECT_EQ(with([](Footprint& f) { f.prints << Print{{LayerKind::Silkscreen, true}, PrintLine{{-5.0_mm, 1.9_mm}, {-1.0_mm, 1.9_mm}, 0.12_mm}}; }), "");
    EXPECT_EQ(with([](Footprint& f) { f.pinOne.reset(); }), "There is no mark for pin 1");
    EXPECT_EQ(with([](Footprint& f) { f.prints.clear(); }), "There is no mark for pin 1");
    EXPECT_EQ(with([](Footprint& f) { f.courtyard.clear(); }), "There is no courtyard");
    EXPECT_EQ(with([](Footprint& f) { f.courtyard[2].x = f.courtyard[1].x = 3.0_mm; }),
              "Pad 5 reaches out of the courtyard; Pad 6 reaches out of the courtyard; Pad 7 reaches out of the courtyard; Pad 8 reaches out of the courtyard");
    EXPECT_EQ(with([](Footprint& f) { f.courtyard[2].y = f.courtyard[3].y = 2.3_mm; }), "The part's outline reaches out of the courtyard");
    EXPECT_EQ(faults(Footprint{}), "The footprint has no name; The footprint has no pads; There is no courtyard");
}

TEST(BoardFootprints, FilesKeepEverythingAndSayWhatIsWrong) {
    Footprint f = footprintOf(qfn32());
    f.shared = {"33"};
    f.body = {"body", {0.1, 0.2, 0.3}, {90, 0, 180}, 1.0};
    Pad odd;
    odd.shape = PadShape::Polygon;
    odd.at = {-12.345678_mm, 7.0_mm};
    odd.outline = {{0, 0}, {1.0_mm, 0}, {0, 1.0_mm}};
    odd.angle = 12.5;
    odd.bottom = true;
    odd.mask = -0.05_mm;
    odd.hasPaste = false;
    f.pads << odd;
    Pad slot;
    slot.shape = PadShape::Obround;
    slot.size = {3.0_mm, 1.6_mm};
    slot.hole = Hole{2.2_mm, 0.8_mm, false};
    slot.hasMask = false;
    slot.paste = 0.1_mm;
    f.pads << slot;
    f.prints << Print{{LayerKind::Notes, true}, PrintArc{{1, 2}, 3.0_mm, 0.1_mm, 45, 90}} << Print{{LayerKind::Mask}, PrintArea{{{0, 0}, {1, 0}, {0, 1}}}};
    EXPECT_EQ(footprintFrom(json::parse(toJson(f).dump())), f);

    const auto why = [&](const char* patch) {
        json j = toJson(footprintOf(soic8()));
        j.merge_patch(json::parse(patch));
        return reason([&] { footprintFrom(j); });
    };
    EXPECT_EQ(why("{}"), "accepted");
    EXPECT_EQ(why(R"({"schema": 9})"), "it was made by a newer BrokenLiquid");
    EXPECT_EQ(why(R"({"schema": null})"), "it is no footprint: its \"schema\" cannot be read");
    EXPECT_EQ(why(R"({"name": null})"), "it has no \"name\"");
    EXPECT_EQ(why(R"({"pads": 3})"), "\"pads\" is not a list");
    EXPECT_EQ(why(R"({"pads": [{"shape": "star", "at": [0, 0]}]})"), "\"star\" is no shape of pads");
    EXPECT_EQ(why(R"({"pads": [{"shape": "circle", "size": 1}]})"), "\"at\" is missing");
    EXPECT_EQ(why(R"({"pads": [{"shape": "circle", "at": [0, 0], "size": 0}]})"), "\"size\" is not above zero");
    EXPECT_EQ(why(R"({"pads": [{"shape": "rounded", "at": [0, 0], "size": [1, 1], "corner": 0.6}]})"), "the corners of a pad are rounder than it is wide");
    EXPECT_EQ(why(R"({"pads": [{"shape": "rectangle", "at": [0, 1e9], "size": [1, 1]}]})"), "a length is not a number, or too large");
    EXPECT_EQ(why(R"({"pads": [{"shape": "circle", "at": [0, 0], "size": 1, "hole": -1}]})"), "a hole has no size");
    EXPECT_EQ(why(R"({"pads": [{"shape": "circle", "at": [0, 0], "size": 1, "mask": "open"}]})"), "a length is not a number, or too large");
    EXPECT_EQ(why(R"({"prints": [{"layer": "sky", "line": [[0, 0], [1, 1]], "width": 1}]})"), "\"sky\" is no layer");
    EXPECT_EQ(why(R"({"prints": [{"layer": "top-silkscreen"}]})"), "something is drawn that is no line, arc, area or text");
    EXPECT_EQ(why(R"({"courtyard": [[0, 0], [1, 1]]})"), "\"courtyard\" has fewer than three corners");
    EXPECT_EQ(why(R"({"body": {"offset": [1, 2]}})"), "\"offset\" is not three numbers");
}

TEST(BoardFootprints, TheSheetLooksAsApproved) {
    std::vector<Package> packages;
    for (const Case& c : cases()) {
        packages.push_back(c.package);
    }
    packages.insert(packages.end(), {bga100(), dip8(), header(10, 2)});
    const auto sheet = sheetOf(packages);
    for (const auto& item : sheet.items) {
        ASSERT_GT(item.box().y0, 2.0) << "the sheet is too small";
    }
    const QByteArray made = drawing::svgOf(sheet, "Footprints");
    QFile golden(QStringLiteral(BL_GOLDEN "/footprints.svg"));
    if (qEnvironmentVariableIsSet("BL_UPDATE_GOLDEN")) {
        ASSERT_TRUE(golden.open(QIODevice::WriteOnly));
        golden.write(made);
        if (!QCoreApplication::instance()) { // for the texts
            static int argc = 1;
            static char program[] = "bl_tests", *argv[] = {program, nullptr};
            new QGuiApplication(argc, argv);
        }
        EXPECT_TRUE(drawing::imageOf(sheet, 200).save(QStringLiteral(BL_GOLDEN "/../../build/footprints.png")));
        return;
    }
    ASSERT_TRUE(golden.open(QIODevice::ReadOnly));
    EXPECT_TRUE(golden.readAll().replace("\r", "") == made) << "footprints.svg has changed: look at it, then set BL_UPDATE_GOLDEN";
}
