#pragma once

// The mate solver (ADR 0005, PLAN.md 6.8): places the floating parts of an assembly so that its
// mates hold, moving them as little as possible, and tells how much freedom each part has left,
// which mates add nothing and which ones cannot hold together with the others.
//
// Free of OCCT and Qt: it works on simple geometry (planes, lines, axes, points) in each part's own
// coordinates, so it is tested on its own. MateGeometry turns faces and edges into that geometry.

#include <Eigen/Core>
#include <Eigen/Geometry>

#include <array>
#include <optional>
#include <string>
#include <vector>

namespace bl::assembly {

enum class MateType { Coincident, Parallel, Perpendicular, Tangent, Concentric, Distance, Angle, Lock };

// How two directions a mate makes parallel point: the same way or opposite ways.
enum class Alignment { Aligned, AntiAligned };

const char* mateTypeName(MateType type); // "Coincident", ...

namespace solver {

using Vec3 = Eigen::Vector3d;

// Where a part sits: its point p is at rotation * p + position.
struct Pose {
    Eigen::Quaterniond rotation = Eigen::Quaterniond::Identity();
    Vec3 position = Vec3::Zero();

    Vec3 point(const Vec3& p) const { return rotation * p + position; }
    Vec3 direction(const Vec3& d) const { return rotation * d; }
};

// The geometry one side of a mate holds on to, in its part's coordinates.
struct Primitive {
    enum class Kind {
        Plane,    // point on it, unit normal
        Line,     // a straight edge: point on it, unit direction
        Point,    // a vertex
        Circle,   // a circular edge: centre, unit normal, radius
        Cylinder, // a cylindrical face: point on the axis, unit axis direction, radius
        Cone,     // a conical face: point on the axis, unit axis direction
        Sphere,   // a spherical face: centre, radius
    };
    Kind kind = Kind::Plane;
    Vec3 point = Vec3::Zero();
    Vec3 direction = Vec3::UnitZ();
    double radius = 0.0;
};

const char* kindName(Primitive::Kind kind); // "plane", "straight edge", ...

// One part of the assembly as the solver sees it.
struct Part {
    Pose pose;
    bool fixed = false;
    Vec3 pivot = Vec3::Zero(); // turns happen about this point (in the part's coordinates): its middle
    double size = 10.0;        // about how far its geometry reaches from the pivot, mm
};

// A mate between two parts (index into the parts, or -1 for the assembly itself, which never moves).
struct Mate {
    MateType type = MateType::Coincident;
    Alignment alignment = Alignment::Aligned;
    bool flip = false;  // Distance and Tangent: the other side; Angle: the supplementary angle
    double value = 0.0; // Distance: mm; Angle: degrees
    std::array<int, 2> parts{-1, -1};
    std::array<Primitive, 2> geometry;
    // Lock: three points of the first part and where they sit in the second part's coordinates.
    std::array<Vec3, 3> lockFirst{}, lockSecond{};
};

// Whether `type` joins these two kinds of geometry; if not, why (for the user).
bool supports(MateType type, Primitive::Kind first, Primitive::Kind second, std::string* why = nullptr);

// The alignment and flip a new mate should start with to move its parts the least: from where the
// parts sit now.
struct Orientation {
    Alignment alignment = Alignment::Aligned;
    bool flip = false;
};
Orientation closestOrientation(const Mate& mate, const std::vector<Part>& parts);

// Pulls a point of a part towards a place (dragging): the mates still hold; the part comes as close
// as they let it.
struct Target {
    int part = -1;
    Vec3 local = Vec3::Zero(); // the point, in the part's coordinates
    Vec3 world = Vec3::Zero(); // where it should go
    // Unit direction: anywhere on the line through `world` along it will do (what the eye sees under
    // the pointer). Zero: `world` itself.
    Vec3 along = Vec3::Zero();
};

enum class MateStatus {
    Ok,
    Redundant,   // holds, but the other mates already fix everything it would
    Conflicting, // cannot hold together with the others; left out of the solution
    Unsupported, // the mate type does not join these kinds of geometry
};

struct Result {
    std::vector<Pose> poses;            // per part
    std::vector<int> freedom;           // per part: degrees of freedom left (0 for fixed parts)
    std::vector<MateStatus> mates;      // per mate
    std::vector<std::vector<int>> with; // per conflicting mate: the mates it conflicts with
    bool solved = true;                 // every mate but the conflicting ones holds
    int iterations = 0;
};

Result solve(const std::vector<Part>& parts, const std::vector<Mate>& mates, const std::optional<Target>& drag = {});

} // namespace solver
} // namespace bl::assembly
