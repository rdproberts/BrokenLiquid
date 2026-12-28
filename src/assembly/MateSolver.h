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
#include <memory>
#include <string>
#include <utility>
#include <vector>

namespace bl::assembly {

enum class MateType {
    Coincident,
    Parallel,
    Perpendicular,
    Tangent,
    Concentric,
    Distance,
    Angle,
    Lock,
    // Mechanical (PLAN.md 12.1): parts that turn and slide together.
    Gear,       // two axes turn at the ratio of their pitch diameters: opposite ways, or the same with `flip`
    RackPinion, // a pinion's turn moves a rack along a straight edge: pi times its pitch diameter a turn
    Screw,      // concentric, and turning one in the other moves it along by the pitch a turn (`flip`: left-handed)
    Hinge,      // concentric (circular edges: their centres together), turning between limits if it has them
    Slot,       // a pin (an axis or a point) kept in a straight slot, between its ends
    Cam,        // a follower (a point, sphere, roller or circular edge) kept on a cam's outline
};

// Whether a mate keeps a value between a smallest and a largest one instead of at one value.
bool hasLimits(MateType type); // Distance, Angle, Hinge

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

// A cam's outline across `direction`, in its part's coordinates: straight pieces and arcs (other
// curves as straight pieces short enough to follow them), in x and y from `origin`.
struct Profile {
    struct Piece {
        Eigen::Vector2d from = Eigen::Vector2d::Zero(), to = Eigen::Vector2d::Zero();
        Eigen::Vector2d outward = Eigen::Vector2d::Zero(); // straight: its side away from the material
        bool round = false; // an arc: round `centre` from angle `start` anticlockwise through `sweep`
        Eigen::Vector2d centre = Eigen::Vector2d::Zero();
        double radius = 0.0, start = 0.0, sweep = 0.0;
        double away = 1.0; // an arc: 1 when the material is inside it, -1 when outside
    };
    Vec3 origin = Vec3::Zero();
    Vec3 direction = Vec3::UnitZ(), x = Vec3::UnitX(), y = Vec3::UnitY(); // x and y across it
    std::vector<Piece> pieces;
    // How far `p` (part coordinates) is from the outline across `direction`: negative in the material.
    double distance(const Vec3& p) const;
};

// The geometry one side of a mate holds on to, in its part's coordinates.
struct Primitive {
    enum class Kind {
        Plane,    // point on it, unit normal
        Line,     // a straight edge: point on it, unit direction
        Point,    // a vertex
        Frame,    // origin, Z direction and X direction
        Circle,   // a circular edge: centre, unit normal, radius
        Cylinder, // a cylindrical face: point on the axis, unit axis direction, radius
        Cone,     // a conical face: point on the axis, unit axis direction
        Sphere,   // a spherical face: centre, radius
        Slot,     // a straight slot: centre of one end, unit depth direction, half its width, `end`
        Cam,      // a cam: a point in it, the unit direction it runs along, `profile`
    };
    Kind kind = Kind::Plane;
    Vec3 point = Vec3::Zero();
    Vec3 direction = Vec3::UnitZ();
    double radius = 0.0;
    Vec3 end = Vec3::Zero();                // Slot: the centre of its other end
    std::shared_ptr<const Profile> profile; // Cam
    Vec3 xAxis = Vec3::UnitX();             // Frame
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
    // Gear: the second's pitch diameter (`value` the first's); RackPinion: `value` is the pinion's;
    // Screw: `value` is the pitch, mm a turn.
    double value2 = 0.0;
    // Distance (mm), Angle and Hinge (degrees): kept between these instead of at `value`.
    bool limited = false;
    double minimum = 0.0, maximum = 0.0;
    std::optional<double> drivenTurn; // by a motor: hinge, concentric or angle mate, degrees
    // Angle, driven: the turn it stood at (radians) and what it was counted round, from the last solve
    // (Result::turns). Two directions tell their angle only from 0 to 180 degrees; a motor goes on.
    std::optional<std::pair<double, Vec3>> turned;
    // Hinge: a direction across each side's axis (in its part's coordinates); its angle is 0 where they
    // line up.
    std::array<Vec3, 2> across{Vec3::UnitX(), Vec3::UnitX()};
};

// Whether `type` joins these two kinds of geometry; if not, why (for the user).
bool supports(MateType type, Primitive::Kind first, Primitive::Kind second, std::string* why = nullptr);

// The alignment and flip a new mate should start with to move its parts the least: from where the
// parts sit now.
struct Orientation {
    Alignment alignment = Alignment::Aligned;
    bool flip = false;
};
// Whether turning the mate over (`flip`) or facing it the other way (`alignment`) makes it another one.
struct Matters {
    bool flip = false, alignment = false;
};
Matters whatMatters(const Mate& mate);
Orientation closestOrientation(const Mate& mate, const std::vector<Part>& parts, std::optional<bool> flip = {}); // `flip`: as given

// Pulls a point of a part towards a place (dragging): the mates still hold; the part comes as close
// as they let it.
struct Target {
    int part = -1;
    Vec3 local = Vec3::Zero(); // the point, in the part's coordinates
    Vec3 world = Vec3::Zero(); // where it should go
    // Unit direction: anywhere on the line through `world` along it will do (what the eye sees under
    // the pointer). Zero: `world` itself.
    Vec3 along = Vec3::Zero();
    // More points of the part (its coordinates) and where they should go: turning a part pulls three.
    std::vector<std::pair<Vec3, Vec3>> also;

    int rows() const { return static_cast<int>(3 * (1 + also.size())); }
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
    std::vector<Vec3> turned;           // per part: how far it was turned on the way (radians about the world's axes)
    std::vector<std::optional<std::pair<double, Vec3>>> turns; // per angle mate that holds: see Mate::turned
    bool solved = true;                 // every mate but the conflicting ones holds
    int iterations = 0;
};

Result solve(const std::vector<Part>& parts, const std::vector<Mate>& mates, const std::optional<Target>& drag = {});

} // namespace solver
} // namespace bl::assembly
