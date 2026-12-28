#pragma once

// Packages for tests, benchmarks and pictures.

#include "board/Packages.h"

#include <vector>

namespace bl::bench {

using namespace board;

// Dimensions from the makers' drawings: CRCW chip resistors (Vishay 28773), DO-214AC (Vishay 88746), DO-219AB (Vishay 95572),
// DO-204AL (Vishay 88503), SOT-23, TSSOP-8 and DFN 3x3 (Alpha & Omega PO-00001, PO-00003, PO-00136), M8.15, M16.3, Q48.7x7A,
// L32.5x5B, BJG100, E8.3 and N44.65 (Renesas). SOT-223, the film resistor and the upright cylinders have common sizes.
inline Package chip(const char* name, Range length, Range width, Range ends, Range height) {
    Package p;
    p.name = name;
    p.span = length, p.leadWidth = width, p.foot = ends, p.height = height;
    return p;
}
inline Package leaded(PackageKind kind, const char* name, int pins, double pitch, Range span, Range foot, Range width, Range across, Range along, Range height) {
    Package p;
    p.name = name;
    p.kind = kind, p.pins = pins, p.pitch = pitch;
    p.span = span, p.foot = foot, p.leadWidth = width, p.bodyAcross = across, p.bodyAlong = along, p.height = height;
    return p;
}

inline Package sma() { return leaded(PackageKind::Moulded, "SMA", 2, 0, {4.93, 5.28}, {0.76, 1.52}, {1.25, 1.65}, {3.99, 4.5}, {2.54, 2.79}, {1.98, 2.29}); }
inline Package sot23() {
    Package p = leaded(PackageKind::SmallOutline, "SOT-23", 6, 0.95, {2.6, 3.0}, {0.3, 0.6}, {0.3, 0.5}, {1.4, 1.8}, {2.8, 3.1}, {0.9, 1.25});
    p.without = {"2", "4", "6"};
    return p;
}
inline Package soic8() { return leaded(PackageKind::SmallOutline, "SOIC-8", 8, 1.27, {5.8, 6.2}, {0.4, 1.27}, {0.33, 0.51}, {3.8, 4.0}, {4.8, 5.0}, {1.35, 1.75}); }
inline Package soic16() { return leaded(PackageKind::SmallOutline, "SOIC-16W", 16, 1.27, {10.0, 10.65}, {0.4, 1.27}, {0.33, 0.51}, {7.4, 7.6}, {10.1, 10.5}, {2.35, 2.65}); }
inline Package tssop8() { return leaded(PackageKind::SmallOutline, "TSSOP-8", 8, 0.65, 6.4, {0.45, 0.75}, {0.19, 0.3}, {4.3, 4.5}, {2.9, 3.1}, 1.2); }
inline Package lqfp48() { return leaded(PackageKind::Quad, "LQFP-48", 48, 0.5, 9.0, {0.45, 0.75}, {0.17, 0.27}, 7.0, 7.0, 1.6); }
inline Package qfn32() {
    Package p = leaded(PackageKind::NoLeadFour, "QFN-32", 32, 0.5, {4.95, 5.05}, {0.3, 0.5}, {0.18, 0.3}, {}, {}, {0.8, 1.0});
    p.thermalAcross = p.thermalAlong = {3.15, 3.45};
    return p;
}
inline Package dfn8() { return leaded(PackageKind::NoLeadTwo, "DFN-8", 8, 0.65, {2.9, 3.1}, {0.27, 0.37}, {0.35, 0.45}, {}, {2.9, 3.1}, {0.7, 0.8}); }
inline Package bga100() { return leaded(PackageKind::BallGrid, "BGA-100", 100, 0.8, {}, {}, {0.419, 0.519}, {8.9, 9.1}, {8.9, 9.1}, {0.99, 1.19}); }
inline Package dip8() {
    Package p = leaded(PackageKind::DualInLine, "DIP-8", 8, 2.54, 7.62, {}, {0.356, 0.558}, {6.1, 7.11}, {9.01, 10.16}, 5.33);
    p.leadThickness = {0.204, 0.355};
    return p;
}
inline Package header(int pins, int columns = 1) {
    Package p = leaded(PackageKind::Header, "Header", pins, 2.54, {}, {}, {0.62, 0.66}, {}, {}, 8.5);
    p.pinsAcross = columns;
    return p;
}

inline Package resistor0402() { return chip("0402", {0.9, 1.1}, {0.45, 0.55}, {0.1, 0.3}, {0.25, 0.35}); }
inline Package resistor0603() { return chip("0603", {1.5, 1.7}, {0.7, 0.9}, {0.1, 0.5}, {0.35, 0.55}); }
inline Package resistor0805() { return chip("0805", {1.9, 2.1}, {1.1, 1.4}, {0.15, 0.55}, {0.4, 0.6}); }
inline Package resistor1206() { return chip("1206", {2.95, 3.15}, {1.45, 1.65}, {0.25, 0.65}, {0.5, 0.65}); }
// It touches the board 0.6 to 1.4 mm from the outside of its leads; the soldered part is taken to be 0.3 mm longer.
inline Package plcc44() {
    Package p = leaded(PackageKind::Quad, "PLCC-44", 44, 1.27, {17.4, 17.65}, {0.9, 1.7}, {0.33, 0.53}, {16.51, 16.66}, {16.51, 16.66}, {4.2, 4.57});
    p.lead = LeadForm::J;
    return p;
}
inline Package smf() {
    Package p = leaded(PackageKind::Moulded, "SMF", 2, 0, {3.5, 3.9}, {0.35, 0.85}, {0.8, 1.2}, {2.7, 2.9}, {1.7, 1.9}, {0.88, 1.08});
    p.lead = LeadForm::Flat;
    p.leadThickness = {0.1, 0.25};
    return p;
}
inline Package sot223() {
    Package p = leaded(PackageKind::SmallOutline, "SOT-223", 4, 2.3, {6.7, 7.3}, {0.75, 1.15}, {0.6, 0.84}, {3.3, 3.7}, {6.3, 6.7}, 1.8);
    p.tab = {2.9, 3.15};
    return p;
}
inline Package cylinder(PackageKind kind, const char* name, double holes, Range lead, Range across, Range along, Range height) {
    return leaded(kind, name, 2, 0, holes, {}, lead, across, along, height);
}
inline Package do41() {
    Package p = cylinder(PackageKind::Lying, "DO-41", 10.16, {0.71, 0.86}, {4.1, 5.2}, {2.0, 2.7}, {});
    p.polarised = true;
    return p;
}
inline Package film0207() { return cylinder(PackageKind::Lying, "R-0207", 10.16, 0.6, {6.0, 6.5}, {2.3, 2.5}, {}); }
inline Package upright(double diameter, double height, double holes, double lead) {
    Package p = cylinder(PackageKind::Upright, "C-round", holes, lead, diameter, {}, height);
    p.polarised = true;
    return p;
}

// All kinds and sizes, more than anybody has a drawing for here.
inline std::vector<Package> manyPackages() {
    std::vector<Package> all{sma(), sot23(), soic8(), soic16(), tssop8(), lqfp48(), qfn32(), dfn8(), bga100(), dip8(), header(1), header(2), header(5), header(40, 2), header(12, 3)};
    for (const Package& p : {resistor0402(), resistor0603(), resistor0805(), resistor1206(), plcc44(), smf(), do41(), film0207(), upright(6.3, 11.0, 2.5, 0.5), upright(10.0, 20.0, 5.0, 0.6), sot223()}) {
        all.push_back(p);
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

// 30 kinds, as a board with 500 parts might have them.
inline std::vector<Package> thirtyPackages() {
    std::vector<Package> all{resistor0402(), resistor0603(), resistor0805(), resistor1206(), chip("2512", {6.2, 6.5}, {3.0, 3.3}, {0.4, 0.8}, 0.7),
                             sma(), smf(), sot23(), sot223(), soic8(), soic16(), tssop8(), lqfp48(), qfn32(), dfn8(), bga100(), dip8(), plcc44(),
                             header(1), header(4), header(10, 2), header(40, 2), do41(), film0207(), upright(5.0, 11.0, 2.0, 0.5),
                             upright(6.3, 11.0, 2.5, 0.5), upright(10.0, 20.0, 5.0, 0.6), upright(16.0, 25.0, 7.5, 0.8)};
    all.push_back(leaded(PackageKind::Quad, "LQFP-100", 100, 0.5, 16.0, {0.45, 0.75}, {0.17, 0.27}, 14.0, 14.0, 1.6));
    all.push_back(leaded(PackageKind::BallGrid, "BGA-256", 256, 1.0, {}, {}, {0.5, 0.7}, 17.0, 17.0, 1.7));
    return all;
}

} // namespace bl::bench
