#pragma once

// Curves in space (PLAN.md 12.1): helices and spirals, sketches projected onto faces, and the
// curves where faces meet. They are paths for sweeps, pipes and springs.

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pln.hxx>

#include <optional>
#include <string>
#include <vector>

namespace bl::kernel {

struct HelixSizes {
    double radius = 10.0;     // at the start
    double pitch = 5.0;       // a helix: rise per turn; a spiral: how much further out each turn is
    double turns = 4.0;
    double taper = 0.0;       // a helix: degrees, the radius growing as it rises when positive
    double startAngle = 0.0;  // degrees from the x axis of the plane
    bool clockwise = false;   // seen from the side the plane's normal points to (a helix: left-handed)

    bool operator==(const HelixSizes&) const = default;
};

// A helix round the z axis of `place` (its origin the centre), starting in its xy plane `radius`
// out at `startAngle` and rising along z. Null, with `error`, for sizes it cannot have. Each edge
// winds round at most `turnsPerEdge` times: fewer make sweeps along it easier to cut with.
TopoDS_Wire helix(const gp_Ax3& place, const HelixSizes& sizes, std::string& error, double turnsPerEdge = 8.0);

// A flat spiral in the xy plane of `place` round its origin, from `radius` out at `startAngle`,
// each turn `pitch` further out (inwards for a negative pitch, while it stays clear of the centre).
TopoDS_Wire spiral(const gp_Ax3& place, const HelixSizes& sizes, std::string& error);

// Why a helix or spiral of these sizes cannot be made, or nothing.
std::string helixSizeError(const HelixSizes& sizes, bool spiral);

// The curves projected onto the faces along `along` (both ways): wires lying on the faces. Null,
// with `error`, when none lands on them.
TopoDS_Shape projectOnto(const std::vector<TopoDS_Edge>& curves, const std::vector<TopoDS_Face>& faces,
                         const gp_Dir& along, std::string& error);

// The curves where the faces meet the plane, or (with no plane) the other faces: wires. Null,
// with `error`, when they do not meet.
TopoDS_Shape intersection(const std::vector<TopoDS_Face>& faces, const std::optional<gp_Pln>& plane,
                          const std::vector<TopoDS_Face>& others, std::string& error);

// The one wire a path needs: the shape itself or its only wire. Null when there are none or several.
TopoDS_Wire onlyWire(const TopoDS_Shape& curves);

} // namespace bl::kernel
