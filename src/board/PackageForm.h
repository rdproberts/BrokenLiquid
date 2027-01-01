#pragma once

// The 3D body of a package, from the same dimensions as its footprint (Packages.h) and in the same place: pin 1 on pad 1.
// kernel::packageBody makes the shapes.

#include "board/Packages.h"
#include "kernel/PackageBody.h"

namespace bl::board {

enum class BodySize {
    Largest, // the greatest outline and height the data sheet allows, to see whether it fits
    Usual,
};

// The body is as thick and as wide as the data sheet says. What it does not say is a guess of ours, for the look of it:
// how much the sides lean, the air under a body on leads, the height of solder balls, the length of leads below the board.
// Throws std::runtime_error with the reason in plain words.
kernel::PackageForm formOf(const Package& package, BodySize size = BodySize::Largest);

gp_Trsf poseOf(const FootprintBody& body); // from the body's own place to where it stands on its footprint

// How the body stands on the footprint, in plain words: leads beside their pads or closer than `fillet` (mm) to the edge,
// leads that miss their hole, pads with no lead, a body that reaches out of the courtyard. The place is
// Footprint::body's.
QStringList faultsOf(const Footprint& footprint, const kernel::PackageBody& body, double fillet = 0.0);

// All that decides it of the body: to be kept while only the pads change, as it takes a while with hundreds of leads.
struct Footing {
    std::vector<kernel::PackageFoot> feet;
    planar::Bounds extent; // of the whole body, seen from above
    bool marked = false;
    bool sunk = false; // housing only, through leads may stand below the surface
};
Footing footingOf(const kernel::PackageBody& body, const FootprintBody& at);
QStringList faultsOf(const Footprint& footprint, const Footing& footing, double fillet = 0.0);

} // namespace bl::board
