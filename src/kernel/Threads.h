#pragma once

// Modelled threads (PLAN.md §12.1): the helical groove of a screw thread, cut into a shaft or the
// wall of a hole.

#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Ax3.hxx>

#include <optional>
#include <string>

namespace bl::kernel {

// A straight thread of the symmetric V form: ISO metric and unified (60°, crest P/8, root P/4) or
// Whitworth pipe threads (55°, flats of a sixth of the triangle's height). All lengths in mm.
struct ThreadForm {
    double major = 6.0;   // major diameter
    double pitch = 1.0;
    double angle = 60.0;  // degrees across the flanks
    double crest = 0.125; // the external thread's flat at the major diameter, in pitches
    double root = 0.25;   // its flat at the minor diameter, in pitches

    bool operator==(const ThreadForm&) const = default;
};

// The depth of the thread's flanks, major to minor radius.
double threadDepth(const ThreadForm& form);

struct ThreadCut {
    ThreadForm form;
    double length = 10.0;   // along the axis from the start
    double clearance = 0.0; // radial play for 3D printing: an external thread shrinks by it, an internal one grows
    bool internal = false;  // in the wall of a hole (else on a shaft)
    bool leftHand = false;
    // Whether each end is a free one, that the thread runs out of. Else it stays between the two: a
    // shoulder, the floor of a hole, or a thread on part of a shaft.
    bool openStart = true, openEnd = false;

    bool operator==(const ThreadCut&) const = default;
};

// Where a thread can go: a cylindrical face, round `axes`'s z axis from `from` to `to` along it.
struct ThreadSeat {
    gp_Ax3 axes;
    double radius = 0.0;
    double from = 0.0, to = 0.0;
    bool internal = false; // the wall of a hole (it faces the axis), not a shaft
    bool openFrom = false, openTo = false; // whether nothing but air follows the face at each end
};
// `face` as it sits in `body`; without the body the ends are not looked at.
std::optional<ThreadSeat> threadSeat(const TopoDS_Face& face, const TopoDS_Shape& body = TopoDS_Shape());

// The solid to cut away for a thread on the cylinder of radius `radius` whose axis is `start`'s:
// it starts at `start`'s location and goes `length` along its direction, and a pitch further at an
// open end, so it runs out of it. On a shaft it takes the cylinder down to the thread; in a
// hole it is the groove. Null, with `error` set, when the sizes are wrong.
TopoDS_Shape threadGroove(const gp_Ax3& start, double radius, const ThreadCut& thread, std::string& error);

} // namespace bl::kernel
