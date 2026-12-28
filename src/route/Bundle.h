#pragma once

// How thick a bundle of wires gets, and where each wire lies in it.
//
// Few wires: the smallest ring found around them. The wires are springs that push each other apart where they overlap,
// and the ring is pulled closed around them. That is the "quasi-physical" method of W. Huang and S. Zhan (1982), as
// H. Wang, W. Huang, Q. Zhang and D. Xu use it for circles of different sizes: "An improved algorithm for the packing of
// unequal circles within a larger containing circle", European Journal of Operational Research 141 (2002), 440-453.
// Nothing is taken out and put back in elsewhere to make the ring smaller, which is what US patent 7,480,594 describes.
//
// Many wires: from the area of all of them and a filling factor. Nobody lays thirty wires as tight as they could go.

#include <span>
#include <vector>

namespace bl::route {

struct BundleRules {
    int packed = 12; // up to so many wires are packed, more are worked out from their area
    // How much of the room around the thickest wire is wire. 0.67 meets the factors for 24 to 300 equal wires in the
    // "Wire Bundle Diameter Calculator" of Glenair's reference guide (page Intro-22, 2022) to 2%.
    double fill = 0.67;

    bool operator==(const BundleRules&) const = default;
};

struct Place {
    double x = 0, y = 0; // of a wire's middle, from the middle of the bundle
};
struct Packing {
    double diameter = 0;
    std::vector<Place> places; // in the order of the wires
};

// Wires with these diameters side by side in a ring: none overlap, none stick out. No smaller ring exists for one or two
// wires, for three that all touch, and for up to seven equal ones; for up to 19 equal ones it is the smallest known.
// For 5 to 12 wires of mixed sizes it was 0.3% above what a ten times longer search finds, and never more than 2.5%.
// The same wires always give the same answer, in 10 to 20 ms for twelve of them: keep it.
// A diameter that is not above zero takes up no room.
Packing packed(std::span<const double> diameters);

// The diameter of the bundle by these rules: never less than its thickest wires need.
double bundleDiameter(std::span<const double> diameters, const BundleRules& rules = {});

} // namespace bl::route
