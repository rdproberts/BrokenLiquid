#include "assembly/MateSolver.h"

#include <Eigen/Dense>
#include <Eigen/Sparse>
#include <Eigen/SparseCholesky>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <limits>
#include <map>
#include <numbers>
#include <numeric>

namespace bl::assembly {

const char* mateTypeName(MateType type) {
    switch (type) {
    case MateType::Coincident: return "Coincident";
    case MateType::Parallel: return "Parallel";
    case MateType::Perpendicular: return "Perpendicular";
    case MateType::Tangent: return "Tangent";
    case MateType::Concentric: return "Concentric";
    case MateType::Distance: return "Distance";
    case MateType::Angle: return "Angle";
    case MateType::Lock: return "Lock";
    case MateType::Gear: return "Gear";
    case MateType::RackPinion: return "RackPinion";
    case MateType::Screw: return "Screw";
    case MateType::Hinge: return "Hinge";
    case MateType::Slot: return "Slot";
    case MateType::Cam: return "Cam";
    }
    return "Mate";
}

bool hasLimits(MateType type) { return type == MateType::Distance || type == MateType::Angle || type == MateType::Hinge; }

namespace solver {

const char* kindName(Primitive::Kind kind) {
    switch (kind) {
    case Primitive::Kind::Plane: return "plane";
    case Primitive::Kind::Line: return "straight edge";
    case Primitive::Kind::Point: return "point";
    case Primitive::Kind::Frame: return "coordinate system";
    case Primitive::Kind::Circle: return "circular edge";
    case Primitive::Kind::Cylinder: return "cylinder";
    case Primitive::Kind::Cone: return "cone";
    case Primitive::Kind::Sphere: return "sphere";
    case Primitive::Kind::Slot: return "slot";
    case Primitive::Kind::Cam: return "cam";
    }
    return "geometry";
}

double Profile::distance(const Vec3& p) const {
    const Vec3 r = p - origin;
    const Eigen::Vector2d q(r.dot(x), r.dot(y));
    double best = std::numeric_limits<double>::infinity();
    Eigen::Vector2d at = Eigen::Vector2d::Zero(), out = Eigen::Vector2d::Zero(); // the nearest point, and outward there
    for (const Piece& piece : pieces) {
        Eigen::Vector2d nearest, normal; // the nearest point of the piece, and its outward normal there
        if (piece.round) {
            const Eigen::Vector2d d = q - piece.centre;
            const double past = std::remainder(std::atan2(d.y(), d.x()) - piece.start - 0.5 * piece.sweep, 2.0 * std::numbers::pi);
            const double angle = piece.start + 0.5 * piece.sweep + std::clamp(past, -0.5 * piece.sweep, 0.5 * piece.sweep);
            normal = Eigen::Vector2d(std::cos(angle), std::sin(angle));
            nearest = piece.centre + piece.radius * normal;
            normal *= piece.away;
        } else {
            const Eigen::Vector2d along = piece.to - piece.from;
            const double t = std::clamp((q - piece.from).dot(along) / along.squaredNorm(), 0.0, 1.0);
            nearest = piece.from + t * along;
            normal = piece.outward;
        }
        const double d = (q - nearest).norm();
        if (std::abs(d - best) < 1e-9 && (nearest - at).norm() < 1e-7) {
            out += normal; // the corner two pieces share: which side of it is told by both
        } else if (d < best) {
            at = nearest;
            out = normal;
        }
        best = std::min(best, d);
    }
    return (q - at).dot(out) < 0.0 ? -best : best;
}

namespace {

using Mat3 = Eigen::Matrix3d;
using Kind = Primitive::Kind;

// [v]x: [v]x * a = v x a.
Mat3 crossMatrix(const Vec3& v) {
    Mat3 m;
    m << 0, -v.z(), v.y(), v.z(), 0, -v.x(), -v.y(), v.x(), 0;
    return m;
}

bool hasDirection(Kind k) { return k != Kind::Point && k != Kind::Sphere; }
bool isPointLike(Kind k) { return k == Kind::Point || k == Kind::Sphere; }
bool isAxis(Kind k) { return k == Kind::Line || k == Kind::Cylinder || k == Kind::Cone; } // a line in space
bool isRound(Kind k) { return k == Kind::Circle || k == Kind::Cylinder || k == Kind::Cone || k == Kind::Sphere; }
bool turnsRound(Kind k) { return isAxis(k) || k == Kind::Circle; }                            // has an axis to turn about
bool roundAxis(Kind k) { return k == Kind::Circle || k == Kind::Cylinder || k == Kind::Cone; } // a round face or edge

// One block of equations of a mate, between two "roles" (which side plays which part of the
// equation is decided when the mate is read). Values in world coordinates P0, D0, P1, D1:
enum class TermKind {
    Parallel,      // D0 - sign * D1                 (3 rows)
    Perpendicular, // D0 . D1                        (1)
    OnPlane,       // (P0 - P1) . D1 - value         (1) point 0 on (or `value` off) plane 1
    OnLine,        // (P0 - P1) x D1                 (3) point 0 on line 1
    SamePoint,     // P0 - P1                        (3)
    PointDistance, // |P0 - P1| - value              (1)
    LineDistance,  // |(P0 - P1) x D1| - value       (1) point 0 `value` from line 1
    Angle,         // angle from D0 to sign * D1 - value (1) radians, counted on past 0 and 180 degrees
    // Turns and moves compared (1 row each); worked out from the poses, their derivatives by small
    // moves. Turns are counted on from where the solve started (see Count).
    Gear,       // r0 * turn0 + sign * r1 * turn1     (each round its own axis)
    RackPinion, // move1 - sign * r0 * turn0          (the rack along its edge, the pinion round its axis)
    Screw,      // move1 - sign * pitch * turn1 / 2pi (both along and round axis 0)
    Turn,       // angle of U1 from U0 round D0 - value (radians; a hinge's limits)
    Follow,     // how far point 0 is from cam 1's outline, less radius 0
};

// The turns a term compares, as far as they have gone: a pose alone tells them only to a whole turn,
// and an angle between directions not even which way round it is. Each step of a solve knows how far
// it turns the parts, which carries them on.
struct Count {
    std::array<double, 2> turn{0.0, 0.0};  // radians: each side's (gears), or the one there is
    Vec3 axis = Vec3::Zero();              // Angle: what it is counted round, in side 0's part coordinates
};

bool numeric(TermKind k) {
    return k == TermKind::Gear || k == TermKind::RackPinion || k == TermKind::Screw || k == TermKind::Turn ||
           k == TermKind::Follow;
}
bool counts(TermKind k) { return k == TermKind::Angle || (numeric(k) && k != TermKind::Follow); }
// Whether its rows compare directions or angles, not lengths.
bool angular(TermKind k) {
    return k == TermKind::Parallel || k == TermKind::Perpendicular || k == TermKind::Angle || k == TermKind::Turn;
}

// Where a gear's angles are counted from: the line between the axes (parallel axes), the other
// axis (crossing axes), or a fixed direction (axes in line, or a rack along a pinion's axis).
enum class Frame { Between, Other, Fixed };

struct Term {
    TermKind kind = TermKind::Parallel;
    std::array<int, 2> parts{-1, -1};
    std::array<Vec3, 2> point{Vec3::Zero(), Vec3::Zero()};
    std::array<Vec3, 2> direction{Vec3::UnitZ(), Vec3::UnitZ()};
    double value = 0.0;
    double sign = 1.0;
    // Gear, RackPinion, Screw, Turn: a direction across each side's axis (part coordinates), the
    // sides' sizes (pitch radii; a screw's pitch), and where the solve started.
    std::array<Vec3, 2> across{Vec3::UnitX(), Vec3::UnitX()};
    std::array<double, 2> size{1.0, 1.0};
    std::array<double, 2> zero{0.0, 0.0};
    Count start;         // Angle, Gear, RackPinion, Screw, Turn: the turns where the solve started
    double weight = 1.0; // of its rows in the equations: angles and directions count as moves of the parts' far sides
    Frame frame = Frame::Between;
    Vec3 fixed = Vec3::UnitX(); // Frame::Fixed, in world coordinates
    // A limit: the value it measures (`value` plus its residual) stays between low and high; held at
    // one of them (`value`) while active, left out while not.
    bool limit = false;
    bool active = false;
    double low = 0.0, high = 0.0;
    std::shared_ptr<const Profile> profile; // Follow: the cam's
    double radius = 0.0;                    // Follow: the follower's

    int rows() const {
        switch (kind) {
        case TermKind::Parallel:
        case TermKind::OnLine:
        case TermKind::SamePoint: return 3;
        default: return 1;
        }
    }
};

// Builds the terms of a mate from its two sides.
class Reader {
public:
    Reader(const Mate& mate, std::vector<Term>& out) : m_mate(mate), m_out(out) {}

    Term role(TermKind kind, int i, int j) const {
        Term t;
        t.kind = kind;
        t.parts = {m_mate.parts[i], m_mate.parts[j]};
        t.point = {m_mate.geometry[i].point, m_mate.geometry[j].point};
        t.direction = {m_mate.geometry[i].direction, m_mate.geometry[j].direction};
        return t;
    }
    double alignmentSign() const { return m_mate.alignment == Alignment::Aligned ? 1.0 : -1.0; }
    double side() const { return m_mate.flip ? -1.0 : 1.0; }

    void parallel(int i, int j) {
        Term t = role(TermKind::Parallel, i, j);
        t.sign = alignmentSign();
        m_out.push_back(t);
    }
    void perpendicular(int i, int j) { m_out.push_back(role(TermKind::Perpendicular, i, j)); }
    void onPlane(int point, int plane, double offset) {
        Term t = role(TermKind::OnPlane, point, plane);
        t.value = offset;
        m_out.push_back(t);
    }
    void onLine(int point, int line) { m_out.push_back(role(TermKind::OnLine, point, line)); }
    void samePoint(int i, int j) { m_out.push_back(role(TermKind::SamePoint, i, j)); }
    void pointDistance(int i, int j, double d) {
        if (d == 0.0) {
            samePoint(i, j);
            return;
        }
        Term t = role(TermKind::PointDistance, i, j);
        t.value = d;
        m_out.push_back(t);
    }
    void lineDistance(int point, int line, double d) {
        if (d == 0.0) {
            onLine(point, line);
            return;
        }
        Term t = role(TermKind::LineDistance, point, line);
        t.value = d;
        m_out.push_back(t);
    }
    void angle(int i, int j, double degrees) {
        const double radians = m_mate.drivenTurn.value_or(degrees) * std::numbers::pi / 180.0;
        if (!m_mate.limited && !m_mate.drivenTurn && std::abs(std::sin(radians)) < 1e-9) {
            Term t = role(TermKind::Parallel, i, j); // 0 or 180 degrees hold the direction, not only an angle
            t.sign = std::cos(radians) * side();
            t.sign = t.sign < 0.0 ? -1.0 : 1.0;
            m_out.push_back(t);
            return;
        }
        Term t = role(TermKind::Angle, i, j);
        t.sign = side();
        t.value = radians;
        t.zero[0] = m_mate.drivenTurn && m_mate.turned ? m_mate.turned->first : radians; // counted from the turn nearest this
        t.start.axis = m_mate.turned ? m_mate.turned->second : Vec3(Vec3::Zero());
        m_out.push_back(t);
    }
    Term coupling(TermKind kind, int i, int j) const {
        Term t = role(kind, i, j);
        t.across = {t.direction[0].unitOrthogonal(), t.direction[1].unitOrthogonal()};
        t.sign = side();
        return t;
    }
    bool refuse(std::string* why, const char* because) const {
        if (why) {
            *why = because;
        }
        return false;
    }

    // The equations for sides i and j in that order; false if this order has no rule (the caller
    // then tries the other order).
    bool read(int i, int j, std::string* why) {
        const Kind a = m_mate.geometry[i].kind;
        const Kind b = m_mate.geometry[j].kind;
        const double v = m_mate.value;
        if (a == Kind::Frame || b == Kind::Frame) {
            if (a != b || m_mate.type != MateType::Coincident) {
                return refuse(why, "Join two whole coordinate systems with Coincident, or pick an axis or plane");
            }
            samePoint(i, j);
            parallel(i, j);
            Term x = role(TermKind::Parallel, i, j);
            x.direction = {m_mate.geometry[i].xAxis, m_mate.geometry[j].xAxis};
            x.sign = 1.0;
            m_out.push_back(x);
            return true;
        }
        switch (m_mate.type) {
        case MateType::Coincident:
            if (a == Kind::Plane && b == Kind::Plane) {
                parallel(i, j);
                onPlane(i, j, 0.0);
            } else if (a == Kind::Plane && isAxis(b)) {
                perpendicular(j, i);
                onPlane(j, i, 0.0);
            } else if (a == Kind::Plane && isPointLike(b)) {
                onPlane(j, i, 0.0);
            } else if (a == Kind::Plane && b == Kind::Circle) {
                parallel(i, j);
                onPlane(j, i, 0.0);
            } else if (isAxis(a) && isAxis(b)) {
                parallel(i, j);
                onLine(i, j);
            } else if (isAxis(a) && isPointLike(b)) {
                onLine(j, i);
            } else if (isAxis(a) && b == Kind::Circle) {
                parallel(i, j);
                onLine(j, i);
            } else if (a == Kind::Circle && b == Kind::Circle) {
                parallel(i, j);
                samePoint(i, j);
            } else if ((a == Kind::Circle || isPointLike(a)) && isPointLike(b)) {
                samePoint(i, j);
            } else {
                return false;
            }
            return true;
        case MateType::Parallel:
        case MateType::Perpendicular: {
            if (!hasDirection(a) || !hasDirection(b)) {
                if (why) {
                    *why = "a point has no direction";
                }
                return false;
            }
            // A line is parallel to a plane when it is perpendicular to the plane's normal.
            const bool planeAndLine = (a == Kind::Plane) != (b == Kind::Plane) && (isAxis(a) || isAxis(b));
            const bool directionsParallel = (m_mate.type == MateType::Parallel) != planeAndLine;
            if (directionsParallel) {
                parallel(i, j);
            } else {
                perpendicular(i, j);
            }
            return true;
        }
        case MateType::Concentric:
            if ((isRound(a) || isAxis(a)) && !isPointLike(a) && (isRound(b) || isAxis(b)) && !isPointLike(b) &&
                (isRound(a) || isRound(b))) {
                parallel(i, j);
                onLine(i, j);
                if (m_mate.drivenTurn) {
                    turn(i, j);
                }
            } else if ((isAxis(a) || a == Kind::Circle) && b == Kind::Sphere) {
                onLine(j, i);
            } else if (a == Kind::Sphere && isPointLike(b)) {
                samePoint(i, j);
            } else {
                if (why) {
                    *why = "Concentric needs round faces or edges";
                }
                return false;
            }
            return true;
        case MateType::Distance:
            if (a == Kind::Plane && (b == Kind::Plane || b == Kind::Circle)) {
                parallel(i, j);
                onPlane(j, i, side() * v);
            } else if (a == Kind::Plane && isPointLike(b)) {
                onPlane(j, i, side() * v);
            } else if (a == Kind::Plane && isAxis(b)) {
                perpendicular(j, i);
                onPlane(j, i, side() * v);
            } else if ((isAxis(a) || a == Kind::Circle) && (isAxis(b) || b == Kind::Circle)) {
                parallel(i, j);
                lineDistance(i, j, v);
            } else if ((isAxis(a) || a == Kind::Circle) && isPointLike(b)) {
                lineDistance(j, i, v);
            } else if (isPointLike(a) && isPointLike(b)) {
                pointDistance(i, j, v);
            } else {
                return false;
            }
            return true;
        case MateType::Angle:
            if (!hasDirection(a) || !hasDirection(b)) {
                if (why) {
                    *why = "a point has no direction";
                }
                return false;
            }
            angle(i, j, v);
            return true;
        case MateType::Tangent: {
            const double ra = m_mate.geometry[i].radius;
            const double rb = m_mate.geometry[j].radius;
            const double apart = m_mate.flip ? std::abs(ra - rb) : ra + rb; // flip: one inside the other
            if (a == Kind::Plane && b == Kind::Cylinder) {
                perpendicular(j, i);
                onPlane(j, i, side() * rb);
            } else if (a == Kind::Plane && b == Kind::Sphere) {
                onPlane(j, i, side() * rb);
            } else if (a == Kind::Cylinder && b == Kind::Cylinder) {
                parallel(i, j);
                lineDistance(i, j, apart);
            } else if (a == Kind::Cylinder && b == Kind::Sphere) {
                lineDistance(j, i, apart);
            } else if (a == Kind::Sphere && b == Kind::Sphere) {
                pointDistance(i, j, apart);
            } else {
                if (why) {
                    *why = "Tangent joins a plane, cylinder or sphere with a cylinder or sphere";
                }
                return false;
            }
            return true;
        }
        case MateType::Lock:
            for (int k = 0; k < 3; ++k) {
                Term t;
                t.kind = TermKind::SamePoint;
                t.parts = m_mate.parts;
                t.point = {m_mate.lockFirst[k], m_mate.lockSecond[k]};
                m_out.push_back(t);
            }
            return true;
        case MateType::Gear: {
            if (!turnsRound(a) || !turnsRound(b)) {
                return refuse(why, "Gear joins two axes: round faces, circular or straight edges");
            }
            Term t = coupling(TermKind::Gear, i, j);
            t.size = {(i == 0 ? m_mate.value : m_mate.value2) / 2.0, (i == 0 ? m_mate.value2 : m_mate.value) / 2.0};
            m_out.push_back(t);
            return true;
        }
        case MateType::RackPinion: {
            if (!roundAxis(a) || b != Kind::Line) {
                return false; // the other way round, or neither
            }
            Term t = coupling(TermKind::RackPinion, i, j);
            t.size = {m_mate.value / 2.0, 1.0};
            m_out.push_back(t);
            return true;
        }
        case MateType::Screw: {
            if (!turnsRound(a) || !turnsRound(b)) {
                return refuse(why, "Screw joins two axes: round faces, circular or straight edges");
            }
            parallel(i, j);
            onLine(i, j);
            Term t = coupling(TermKind::Screw, i, j);
            t.size = {m_mate.value, 1.0};
            m_out.push_back(t);
            return true;
        }
        case MateType::Slot: {
            if (b != Kind::Slot || !(turnsRound(a) || isPointLike(a))) {
                return false; // the slot is side j: the other order, or neither
            }
            if (turnsRound(a)) {
                parallel(i, j); // the pin's axis along the slot's depth
            }
            // Its centre on the slot's middle plane, between the centres of its ends.
            const Primitive& slot = m_mate.geometry[j];
            const Vec3 along = (slot.end - slot.point).norm() > 1e-9 ? Vec3(slot.end - slot.point) : slot.direction.unitOrthogonal();
            Term middle = role(TermKind::OnPlane, i, j);
            middle.direction[1] = slot.direction.cross(along).normalized();
            m_out.push_back(middle);
            Term ends = role(TermKind::OnPlane, i, j);
            ends.direction[1] = along.normalized();
            ends.limit = true;
            ends.low = 0.0;
            ends.high = along.norm();
            m_out.push_back(ends);
            return true;
        }
        case MateType::Cam: {
            if (a != Kind::Cam || !(isPointLike(b) || b == Kind::Circle || b == Kind::Cylinder)) {
                return false; // the cam is side i: the other order, or neither
            }
            if (b != Kind::Point && b != Kind::Sphere) {
                parallel(j, i); // a roller's axis along the cam
            }
            Term t = role(TermKind::Follow, j, i);
            t.profile = m_mate.geometry[i].profile;
            t.radius = b == Kind::Point ? 0.0 : m_mate.geometry[j].radius;
            m_out.push_back(t);
            return true;
        }
        case MateType::Hinge:
            if (!roundAxis(a) || !roundAxis(b)) {
                return refuse(why, "Hinge joins two round faces or circular edges");
            }
            parallel(i, j);
            if (a == Kind::Circle && b == Kind::Circle) {
                samePoint(i, j);
            } else {
                onLine(i, j);
            }
            if (m_mate.limited || m_mate.drivenTurn) {
                turn(i, j);
            }
            return true;
        }
        return false;
    }

private:
    void turn(int i, int j) {
        Term t = role(TermKind::Turn, i, j);
        t.across = {m_mate.across[i], m_mate.across[j]};
        t.value = m_mate.drivenTurn.value_or(0) * std::numbers::pi / 180;
        m_out.push_back(t);
    }

    const Mate& m_mate;
    std::vector<Term>& m_out;
};

// Makes the last term, the one that holds the mate's value, keep it between the mate's limits.
void limitLast(const Mate& mate, std::vector<Term>& out) {
    Term& t = out.back();
    double low = std::min(mate.minimum, mate.maximum), high = std::max(mate.minimum, mate.maximum);
    const double side = mate.flip ? -1.0 : 1.0;
    constexpr double kUnlimited = 1e30;
    switch (t.kind) {
    case TermKind::OnPlane: // value = side * distance
        low *= side;
        high *= side;
        break;
    case TermKind::Angle:
        // Directions are 0 to 180 degrees apart. Neither end is a stop: past it the angle comes back.
        t.zero[0] = high > 180.0 + 1e-9 ? 0.5 * (low + high) * std::numbers::pi / 180.0 : 0.5 * std::numbers::pi;
        if (low <= 1e-9 && high >= 180.0 - 1e-9) {
            low = -kUnlimited;
            high = kUnlimited;
        } else if (low <= 1e-9) {
            low = -high;
        } else if (std::abs(high - 180.0) < 1e-9) {
            high = 360.0 - low;
        }
        low *= std::numbers::pi / 180.0;
        high *= std::numbers::pi / 180.0;
        break;
    case TermKind::Turn:
        if (high - low >= 360.0 - 1e-9) { // where it stands does not tell which turn it is on
            low = -kUnlimited;
            high = kUnlimited;
        }
        low *= std::numbers::pi / 180.0;
        high *= std::numbers::pi / 180.0;
        break;
    default: break;
    }
    t.limit = true;
    t.low = std::min(low, high);
    t.high = std::max(low, high);
}

// The terms of a mate; false (with `why`) if the type does not join this geometry.
bool termsOf(const Mate& mate, std::vector<Term>& out, std::string* why) {
    std::string because;
    Reader reader(mate, out);
    if (reader.read(0, 1, &because) || reader.read(1, 0, &because)) {
        if (mate.limited && hasLimits(mate.type) && !out.empty()) {
            limitLast(mate, out);
        }
        return true;
    }
    if (why) {
        *why = because.empty() ? std::string(mateTypeName(mate.type)) + " does not join a " +
                                     kindName(mate.geometry[0].kind) + " and a " + kindName(mate.geometry[1].kind)
                               : because;
    }
    out.clear();
    return false;
}

// World geometry of a role: the assembly itself (-1) never moves.
const Pose& poseOf(const std::vector<Pose>& poses, int part) {
    static const Pose origin;
    return part < 0 ? origin : poses[static_cast<size_t>(part)];
}

// --- Turns and moves -------------------------------------------------------------------------------

// The angle of `u` round `axis` (unit) from `from`, which need not be square to the axis; in (-pi, pi].
double angleRound(const Vec3& axis, const Vec3& from, const Vec3& u) {
    const Vec3 x = from - axis * axis.dot(from);
    return std::atan2(u.dot(axis.cross(x)), u.dot(x));
}

double wrapped(double radians) { return std::remainder(radians, 2.0 * std::numbers::pi); }

// A coupling's sides in world coordinates: point and direction of each axis, and the direction across it.
struct Sides {
    std::array<Vec3, 2> point, direction, across;
};

Sides sidesOf(const Term& t, const Pose& p0, const Pose& p1) {
    Sides s;
    const std::array<const Pose*, 2> pose{&p0, &p1};
    for (size_t k = 0; k < 2; ++k) {
        s.point[k] = pose[k]->point(t.point[k]);
        s.direction[k] = pose[k]->direction(t.direction[k]).normalized();
        s.across[k] = pose[k]->direction(t.across[k]);
    }
    return s;
}

// Each side's angle round its own axis, from the direction the term counts from.
std::array<double, 2> gearAngles(const Term& t, const Sides& s) {
    std::array<Vec3, 2> from;
    switch (t.frame) {
    case Frame::Between: from = {s.point[1] - s.point[0], s.point[1] - s.point[0]}; break;
    case Frame::Other: from = {s.direction[1], s.direction[0]}; break;
    case Frame::Fixed: from = {t.fixed, t.fixed}; break;
    }
    return {angleRound(s.direction[0], from[0], s.across[0]), angleRound(s.direction[1], from[1], s.across[1])};
}

double pinionAngle(const Term& t, const Sides& s) {
    return angleRound(s.direction[0], t.frame == Frame::Fixed ? t.fixed : s.direction[1], s.across[0]);
}

double relativeAngle(const Sides& s) { return angleRound(s.direction[0], s.across[0], s.across[1]); }

// `turn` plus whole turns, nearest to `about`.
double nearestTurn(double turn, double about) { return about + wrapped(turn - about); }

// The angle between two directions read as a turn near `about`: it may be that much round either way.
// `axis` (world) keeps what it is counted round, or gets it from the directions when they tell it.
double angleBetween(const Vec3& d0, const Vec3& d1, double about, Vec3& axis) {
    const Vec3 normal = d0.cross(d1);
    const double sine = normal.norm();
    const double apart = std::atan2(sine, d0.dot(d1));
    const double one = nearestTurn(apart, about), other = nearestTurn(-apart, about);
    const bool forward = std::abs(one - about) <= std::abs(other - about) + 1e-12;
    if (sine > 1e-9) {
        axis = normal * ((forward ? 1.0 : -1.0) / sine);
    } else {
        axis -= d0 * d0.dot(axis);
        const Vec3 u = d0.unitOrthogonal();
        // Any way round will do, but not one the other mates may happen to forbid.
        axis = axis.norm() > 1e-6 ? axis.normalized() : (u + 0.5 * d0.cross(u)).normalized();
    }
    return forward ? one : other;
}

// The turns a pose shows, each to a whole turn.
std::array<double, 2> turnsShown(const Term& t, const Sides& s) {
    switch (t.kind) {
    case TermKind::Gear: return gearAngles(t, s);
    case TermKind::RackPinion: return {pinionAngle(t, s), 0.0};
    case TermKind::Screw:
    case TermKind::Turn: return {relativeAngle(s), 0.0};
    default: return {0.0, 0.0};
    }
}

// The turns after a step from poses `p` to poses `q` that turned the sides by `w` (world).
Count carriedOn(const Term& t, const Count& before, const std::array<const Pose*, 2>& p, const std::array<const Pose*, 2>& q,
                const std::array<Vec3, 2>& w) {
    Count after = before;
    if (t.kind == TermKind::Angle) {
        Vec3 axis = p[0]->direction(before.axis);
        const double expected = before.turn[0] + (w[1] - w[0]).dot(axis);
        axis = q[0]->direction(before.axis);
        after.turn[0] = angleBetween(q[0]->direction(t.direction[0]), q[1]->direction(t.direction[1]) * t.sign, expected, axis);
        after.axis = q[0]->rotation.conjugate() * axis;
        return after;
    }
    const Sides from = sidesOf(t, *p[0], *p[1]), to = sidesOf(t, *q[0], *q[1]);
    const auto spin = [&](size_t side, const Vec3& a, const Vec3& b) { return angleRound(from.direction[side], a, b); };
    std::array<double, 2> expected = before.turn;
    switch (t.kind) {
    case TermKind::Gear:
        for (size_t k = 0; k < 2; ++k) {
            expected[k] += w[k].dot(from.direction[k]);
            if (t.frame == Frame::Between) {
                expected[k] -= spin(k, from.point[1] - from.point[0], to.point[1] - to.point[0]);
            } else if (t.frame == Frame::Other) {
                expected[k] -= spin(k, from.direction[1 - k], to.direction[1 - k]);
            }
        }
        break;
    case TermKind::RackPinion:
        expected[0] += w[0].dot(from.direction[0]);
        if (t.frame != Frame::Fixed) {
            expected[0] -= spin(0, from.direction[1], to.direction[1]);
        }
        break;
    case TermKind::Screw:
    case TermKind::Turn: expected[0] += (w[1] - w[0]).dot(from.direction[0]); break;
    default: break;
    }
    const std::array<double, 2> shown = turnsShown(t, to);
    for (size_t k = 0; k < 2; ++k) {
        after.turn[k] = nearestTurn(shown[k], expected[k]);
    }
    return after;
}

// The residual of a turn-and-move term at poses whose turns are within half a turn of `count`.
double coupled(const Term& t, const Pose& p0, const Pose& p1, const Count& count) {
    const Sides s = sidesOf(t, p0, p1);
    std::array<double, 2> turn = turnsShown(t, s);
    for (size_t k = 0; k < 2; ++k) {
        turn[k] = nearestTurn(turn[k], count.turn[k]);
    }
    switch (t.kind) {
    case TermKind::Gear: return t.size[0] * (turn[0] - t.zero[0]) + t.sign * t.size[1] * (turn[1] - t.zero[1]);
    case TermKind::RackPinion: {
        const double move = (s.point[1] - s.point[0]).dot(s.direction[1]);
        return move - t.zero[1] - t.sign * t.size[0] * (turn[0] - t.zero[0]);
    }
    case TermKind::Screw: {
        const double move = (s.point[1] - s.point[0]).dot(s.direction[0]);
        return move - t.zero[1] - t.sign * t.size[0] * (turn[0] - t.zero[0]) / (2.0 * std::numbers::pi);
    }
    case TermKind::Turn: return turn[0] - t.value;
    case TermKind::Follow: {
        if (!t.profile) {
            return 0.0;
        }
        // The follower's centre in the cam's coordinates.
        const Vec3 centre = p1.rotation.conjugate() * (p0.point(t.point[0]) - p1.position);
        return t.profile->distance(centre) - t.radius;
    }
    default: return 0.0;
    }
}

// Counts a term's turns and moves from `poses`, where a solve starts: couplings hold there.
void anchor(Term& t, const std::vector<Pose>& poses);

// Values of a term, and their derivatives by P0, D0, P1, D1 (each rows x 3).
struct Evaluated {
    Eigen::Matrix<double, 3, 1> value;
    std::array<Eigen::Matrix3d, 4> by; // dP0, dD0, dP1, dD1 (top `rows` rows used)
    std::array<Vec3, 2> point, direction;
};

Evaluated evaluate(const Term& t, const std::vector<Pose>& poses, const Count& count) {
    Evaluated e;
    for (int k = 0; k < 2; ++k) {
        const Pose& p = poseOf(poses, t.parts[k]);
        e.point[k] = p.point(t.point[k]);
        e.direction[k] = p.direction(t.direction[k]);
    }
    for (Eigen::Matrix3d& m : e.by) {
        m.setZero();
    }
    e.value.setZero();
    const Vec3& P0 = e.point[0];
    const Vec3& P1 = e.point[1];
    const Vec3& D0 = e.direction[0];
    const Vec3& D1 = e.direction[1];
    const Vec3 a = P0 - P1;
    switch (t.kind) {
    case TermKind::Parallel: {
        e.value = D0 - t.sign * D1;
        e.by[1] = Mat3::Identity();
        e.by[3] = -t.sign * Mat3::Identity();
        if (const double cosine = t.sign * D0.dot(D1); cosine < 0.0) {
            // More than a quarter turn off. The slope says little about how far to go there, and
            // nothing at all half a turn off: point the step the rest of the way round instead.
            Vec3 axis = t.sign * D1.cross(D0);
            const double left = std::atan2(axis.norm(), cosine);
            if (axis.norm() > 1e-9) {
                axis.normalize();
            } else {
                const Vec3 u = D0.unitOrthogonal();
                axis = (u + 0.5 * D0.cross(u)).normalized();
            }
            const Mat3 aside = axis * axis.transpose();
            e.by[1] = e.value * axis.cross(D0).transpose() / left + aside;
            e.by[3] = -e.value * axis.cross(D1).transpose() / left - t.sign * aside;
        }
        break;
    }
    case TermKind::Perpendicular: {
        // The same: how far to turn, not the slope, which is nothing where they are parallel.
        const double cosine = D0.dot(D1);
        Vec3 axis = D0.cross(D1);
        const double left = std::atan2(cosine, axis.norm()); // a quarter turn less the angle
        if (axis.norm() > 1e-9) {
            axis.normalize();
        } else {
            const Vec3 u = D0.unitOrthogonal();
            axis = (u + 0.5 * D0.cross(u)).normalized();
        }
        const double per = std::abs(left) > 1e-9 ? cosine / left : 1.0;
        e.value(0) = cosine;
        e.by[1].row(0) = per * axis.cross(D0).transpose();
        e.by[3].row(0) = -per * axis.cross(D1).transpose();
        break;
    }
    case TermKind::OnPlane:
        e.value(0) = a.dot(D1) - t.value;
        e.by[0].row(0) = D1.transpose();
        e.by[2].row(0) = -D1.transpose();
        e.by[3].row(0) = a.transpose();
        break;
    case TermKind::OnLine:
        e.value = a.cross(D1);
        e.by[0] = -crossMatrix(D1);
        e.by[2] = crossMatrix(D1);
        e.by[3] = crossMatrix(a);
        break;
    case TermKind::SamePoint:
        e.value = a;
        e.by[0] = Mat3::Identity();
        e.by[2] = -Mat3::Identity();
        break;
    case TermKind::PointDistance: {
        const double n = a.norm();
        const Vec3 u = n > 1e-9 ? Vec3(a / n) : Vec3(0.6, 0.64, 0.48); // in the same place: any way out will do
        e.value(0) = n - t.value;
        e.by[0].row(0) = u.transpose();
        e.by[2].row(0) = -u.transpose();
        break;
    }
    case TermKind::LineDistance: {
        const Vec3 w = a.cross(D1);
        const double n = w.norm();
        e.value(0) = n - t.value;
        if (n < 1e-9) { // in line: any way out will do
            const Vec3 out = D1.unitOrthogonal();
            e.by[0].row(0) = (out + 0.5 * D1.cross(out)).normalized().transpose();
            e.by[2].row(0) = -e.by[0].row(0);
            break;
        }
        const Vec3 u = w / n;
        e.by[0].row(0) = u.transpose() * -crossMatrix(D1);
        e.by[2].row(0) = u.transpose() * crossMatrix(D1);
        e.by[3].row(0) = u.transpose() * crossMatrix(a);
        break;
    }
    case TermKind::Angle: {
        Vec3 axis = poseOf(poses, t.parts[0]).direction(count.axis);
        const Vec3 d1 = t.sign * D1;
        e.value(0) = angleBetween(D0, d1, count.turn[0], axis) - t.value;
        e.by[1].row(0) = D0.cross(axis).transpose();
        e.by[3].row(0) = axis.cross(D1).transpose();
        break;
    }
    case TermKind::Gear:
    case TermKind::RackPinion:
    case TermKind::Screw:
    case TermKind::Turn:
    case TermKind::Follow: e.value(0) = coupled(t, poseOf(poses, t.parts[0]), poseOf(poses, t.parts[1]), count); break;
    }
    return e;
}

// What a term measures: its residual with `value` at 0.
double measure(const Term& t, const std::vector<Pose>& poses, const Count& count) { return evaluate(t, poses, count).value(0) + t.value; }

// A limit holds at the bound it is past, if it is past one.
bool settle(Term& t, const std::vector<Pose>& poses, const Count& count) {
    constexpr double kTolerance = 1e-9;
    const double q = measure(t, poses, count);
    if (q < t.low - kTolerance || q > t.high + kTolerance) {
        t.active = true;
        t.value = q < t.low ? t.low : t.high;
        return true;
    }
    return false;
}

double termError(const Term& t, const std::vector<Pose>& poses) {
    if (t.limit && !t.active) {
        const double q = measure(t, poses, t.start);
        const double past = q < t.low ? t.low - q : q > t.high ? q - t.high : 0.0;
        return past * past;
    }
    return evaluate(t, poses, t.start).value.head(t.rows()).squaredNorm();
}

void anchor(Term& t, const std::vector<Pose>& poses) {
    if (!counts(t.kind)) {
        return;
    }
    const Pose& p0 = poseOf(poses, t.parts[0]);
    const Pose& p1 = poseOf(poses, t.parts[1]);
    if (t.kind == TermKind::Angle) {
        Vec3 axis = p0.direction(t.start.axis);
        t.start.turn[0] = angleBetween(p0.direction(t.direction[0]), p1.direction(t.direction[1]) * t.sign, t.zero[0], axis);
        t.start.axis = p0.rotation.conjugate() * axis;
        t.value = t.limit ? t.value : nearestTurn(t.value, t.start.turn[0]);
        return;
    }
    const Sides s = sidesOf(t, p0, p1);
    if (t.kind == TermKind::Turn) {
        const double shown = relativeAngle(s);
        t.start.turn[0] = shown;
        if (!t.limit) {
            t.value = nearestTurn(t.value, shown); // a motor goes the short way to where it should be
        } else if (t.high < 1e20) {
            // The turn that is between its limits, or nearest to them.
            t.start.turn[0] = nearestTurn(shown, 0.5 * (t.low + t.high));
        }
        return;
    }
    const double along = s.direction[0].dot(s.direction[1]);
    const bool parallel = std::abs(along) > 1.0 - 1e-6;
    t.fixed = s.across[0];
    switch (t.kind) {
    case TermKind::Gear: {
        if (parallel) {
            const Vec3 between = s.point[1] - s.point[0];
            t.frame = (between - s.direction[0] * s.direction[0].dot(between)).norm() > 1e-6 ? Frame::Between : Frame::Fixed;
            if (along < 0.0) {
                t.sign = -t.sign; // counted round opposite axes: the same turn in the world
            }
        } else {
            t.frame = Frame::Other;
        }
        break;
    }
    case TermKind::RackPinion: t.frame = parallel ? Frame::Fixed : Frame::Other; break;
    default: break;
    }
    t.start.turn = turnsShown(t, s);
    t.zero = t.start.turn;
    if (t.kind == TermKind::RackPinion) {
        t.zero[1] = (s.point[1] - s.point[0]).dot(s.direction[1]);
    } else if (t.kind == TermKind::Screw) {
        t.zero[1] = (s.point[1] - s.point[0]).dot(s.direction[0]);
    }
}

// --- One cluster of parts joined by mates ----------------------------------------------------------

// Where a solve is: the poses, and what they alone do not tell.
struct State {
    std::vector<Pose> poses;
    std::vector<Count> counts, watched; // per term of the list being solved, and of the limits it may go past
    std::vector<Vec3> turned; // per part: how far it has been turned, added up over the steps (radians, world axes)
};

using Terms = std::vector<std::pair<int, const Term*>>; // with the mate each belongs to
struct Problem {
    Terms terms;
    Terms watched; // limits that hold nothing yet
};

struct Equations {
    Eigen::VectorXd r;
    std::vector<Eigen::Triplet<double>> j;
    std::vector<int> rowMate; // the mate each row belongs to
};

class Cluster {
public:
    Cluster(const std::vector<Part>& parts, std::vector<int> members) : m_parts(parts), m_members(std::move(members)) {
        m_column.assign(parts.size(), -1);
        for (size_t k = 0; k < m_members.size(); ++k) {
            m_column[static_cast<size_t>(m_members[k])] = static_cast<int>(6 * k);
        }
    }

    int columns() const { return static_cast<int>(6 * m_members.size()); }

    // Residuals and Jacobian (by each member's move: 3 translations, then 3 turns about its pivot).
    Equations equations(const std::vector<Pose>& poses, const std::vector<Count>& counts, const Terms& terms,
                        const std::optional<Target>& drag) const {
        int rows = 0;
        for (const auto& [mate, term] : terms) {
            rows += term->rows();
        }
        if (drag) {
            rows += drag->rows();
        }
        Equations eq;
        eq.r.resize(rows);
        eq.rowMate.reserve(static_cast<size_t>(rows));
        int row = 0;
        for (size_t index = 0; index < terms.size(); ++index) {
            const auto& [mate, term] = terms[index];
            if (numeric(term->kind)) {
                coupledRow(poses, counts[index], *term, row, eq);
                eq.rowMate.push_back(mate);
                ++row;
                continue;
            }
            Evaluated e = evaluate(*term, poses, counts[index]);
            const int n = term->rows();
            e.value *= term->weight;
            for (Mat3& m : e.by) {
                m *= term->weight;
            }
            eq.r.segment(row, n) = e.value.head(n);
            for (int side = 0; side < 2; ++side) {
                const int part = term->parts[side];
                if (part < 0 || m_column[static_cast<size_t>(part)] < 0) {
                    continue;
                }
                const int col = m_column[static_cast<size_t>(part)];
                const Vec3 c = poses[static_cast<size_t>(part)].point(m_parts[static_cast<size_t>(part)].pivot);
                const Mat3& byP = e.by[2 * side];
                const Mat3& byD = e.by[2 * side + 1];
                const Mat3 turn = -byP * crossMatrix(e.point[side] - c) - byD * crossMatrix(e.direction[side]);
                for (int i = 0; i < n; ++i) {
                    for (int k = 0; k < 3; ++k) {
                        if (byP(i, k) != 0.0) {
                            eq.j.emplace_back(row + i, col + k, byP(i, k));
                        }
                        if (turn(i, k) != 0.0) {
                            eq.j.emplace_back(row + i, col + 3 + k, turn(i, k));
                        }
                    }
                }
            }
            for (int i = 0; i < n; ++i) {
                eq.rowMate.push_back(mate);
            }
            row += n;
        }
        if (drag) {
            const Pose& p = poses[static_cast<size_t>(drag->part)];
            const int col = m_column[static_cast<size_t>(drag->part)];
            const Vec3 c = p.point(m_parts[static_cast<size_t>(drag->part)].pivot);
            for (size_t point = 0; point <= drag->also.size(); ++point) {
                const Vec3 at = p.point(point == 0 ? drag->local : drag->also[point - 1].first);
                const Vec3 to = point == 0 ? drag->world : drag->also[point - 1].second;
                const Mat3 across = point == 0 ? Mat3(Mat3::Identity() - drag->along * drag->along.transpose()) : Mat3::Identity();
                eq.r.segment(row, 3) = across * (at - to);
                const Mat3 turn = -across * crossMatrix(at - c);
                for (int i = 0; i < 3; ++i) {
                    for (int k = 0; k < 3; ++k) {
                        if (across(i, k) != 0.0) {
                            eq.j.emplace_back(row + i, col + k, across(i, k));
                        }
                        if (turn(i, k) != 0.0) {
                            eq.j.emplace_back(row + i, col + 3 + k, turn(i, k));
                        }
                    }
                    eq.rowMate.push_back(-1);
                }
                row += 3;
            }
        }
        return eq;
    }

    // A turn-and-move term's row: its derivatives by small moves of each side, either way.
    void coupledRow(const std::vector<Pose>& poses, const Count& count, const Term& t, int row, Equations& eq) const {
        constexpr double kStep = 1e-6; // mm, radians
        const Pose& p0 = poseOf(poses, t.parts[0]);
        const Pose& p1 = poseOf(poses, t.parts[1]);
        eq.r(row) = t.weight * coupled(t, p0, p1, count);
        for (int side = 0; side < 2; ++side) {
            const int part = t.parts[static_cast<size_t>(side)];
            if (part < 0 || m_column[static_cast<size_t>(part)] < 0) {
                continue;
            }
            const int col = m_column[static_cast<size_t>(part)];
            const Pose& base = side == 0 ? p0 : p1;
            const Vec3 c = base.point(m_parts[static_cast<size_t>(part)].pivot);
            for (int k = 0; k < 6; ++k) {
                std::array<double, 2> v{};
                for (int way = 0; way < 2; ++way) {
                    const double step = way == 0 ? kStep : -kStep;
                    Pose nudged = base;
                    if (k < 3) {
                        nudged.position(k) += step;
                    } else {
                        const Eigen::Quaterniond turn(Eigen::AngleAxisd(step, Vec3::Unit(k - 3)));
                        nudged.rotation = (turn * base.rotation).normalized();
                        nudged.position = turn * (base.position - c) + c;
                    }
                    v[static_cast<size_t>(way)] = side == 0 ? coupled(t, nudged, p1, count) : coupled(t, p0, nudged, count);
                }
                if (const double d = t.weight * (v[0] - v[1]) / (2.0 * kStep); d != 0.0) {
                    eq.j.emplace_back(row, col + k, d);
                }
            }
        }
    }

    // Moves the members by `step` (per member: translation, then a turn about its pivot).
    std::vector<Pose> moved(const std::vector<Pose>& poses, const Eigen::VectorXd& step) const {
        std::vector<Pose> out = poses;
        for (size_t k = 0; k < m_members.size(); ++k) {
            const auto part = static_cast<size_t>(m_members[k]);
            const Vec3 dt = step.segment<3>(static_cast<Eigen::Index>(6 * k));
            const Vec3 w = step.segment<3>(static_cast<Eigen::Index>(6 * k + 3));
            Pose& p = out[part];
            const Vec3 c = p.point(m_parts[part].pivot);
            const double angle = w.norm();
            const Eigen::Quaterniond turn =
                angle > 1e-300 ? Eigen::Quaterniond(Eigen::AngleAxisd(angle, w / angle)) : Eigen::Quaterniond::Identity();
            p.rotation = (turn * p.rotation).normalized();
            p.position = turn * (p.position - c) + c + dt;
        }
        return out;
    }

    // How far `step` turns a part (world).
    Vec3 turnOf(const Eigen::VectorXd& step, int part) const {
        const int col = part < 0 ? -1 : m_column[static_cast<size_t>(part)];
        return col < 0 ? Vec3(Vec3::Zero()) : Vec3(step.segment<3>(col + 3));
    }

    // The members moved by `step`, with the turns of the problem's terms carried on.
    State stepped(const State& at, const Problem& problem, const Eigen::VectorXd& step) const {
        State next{moved(at.poses, step), at.counts, at.watched, at.turned};
        const auto carry = [&](const Terms& terms, const std::vector<Count>& before, std::vector<Count>& after) {
            for (size_t i = 0; i < terms.size(); ++i) {
                const Term& t = *terms[i].second;
                if (counts(t.kind)) {
                    after[i] = carriedOn(t, before[i], {&poseOf(at.poses, t.parts[0]), &poseOf(at.poses, t.parts[1])},
                                         {&poseOf(next.poses, t.parts[0]), &poseOf(next.poses, t.parts[1])},
                                         {turnOf(step, t.parts[0]), turnOf(step, t.parts[1])});
                }
            }
        };
        carry(problem.terms, at.counts, next.counts);
        carry(problem.watched, at.watched, next.watched);
        for (const int part : m_members) {
            next.turned[static_cast<size_t>(part)] += turnOf(step, part);
        }
        return next;
    }

    // Damping in balanced units: a move of 1 mm weighs as much as a turn that carries the part's far
    // side 1 mm. (Scaling by the Jacobian's own diagonal instead lets a column that is momentarily
    // flat take huge steps.)
    Eigen::VectorXd damping() const {
        Eigen::VectorXd scale(columns());
        for (size_t k = 0; k < m_members.size(); ++k) {
            const double size = std::max(m_parts[static_cast<size_t>(m_members[k])].size, 1e-3);
            scale.segment<3>(static_cast<Eigen::Index>(6 * k)).setConstant(1.0);
            scale.segment<3>(static_cast<Eigen::Index>(6 * k + 3)).setConstant(size * size);
        }
        return scale;
    }

    // Meets every equation from `at`, moving the parts as little as it can; false if it cannot. Each
    // step first tries the smallest move that would meet the equations if they were straight: it
    // does not turn a part to help it slide. Where they are too curved for that, Levenberg-Marquardt.
    bool solve(State& at, const Problem& problem, int* iterations) const {
        constexpr double kTolerance = 1e-10;
        const int n = columns();
        Equations eq = equations(at.poses, at.counts, problem.terms, std::nullopt);
        double cost = eq.r.squaredNorm();
        const Eigen::VectorXd scale = damping();
        double lambda = -1.0; // set from the first Jacobian
        int it = 0;
        for (; it < 200; ++it) {
            if (eq.r.size() == 0 || eq.r.lpNorm<Eigen::Infinity>() < kTolerance) {
                break;
            }
            Eigen::SparseMatrix<double> J(eq.r.size(), n);
            J.setFromTriplets(eq.j.begin(), eq.j.end());
            const Eigen::SparseMatrix<double> A = J.transpose() * J;
            const Eigen::VectorXd g = J.transpose() * eq.r;
            double largest = 1e-12;
            for (Eigen::Index k = 0; k < n; ++k) {
                largest = std::max(largest, A.coeff(k, k) / scale(k));
            }
            if (lambda < 0.0) {
                lambda = 1e-3 * largest;
            }
            Eigen::VectorXd step;
            // Takes the step with this much damping if it brings the cost under `enough`.
            const auto take = [&](double damp, double enough) {
                Eigen::SparseMatrix<double> damped = A;
                for (Eigen::Index k = 0; k < n; ++k) {
                    damped.coeffRef(k, k) += damp * scale(k);
                }
                const Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> ldlt(damped);
                if (ldlt.info() != Eigen::Success) {
                    return false;
                }
                step = ldlt.solve(-g);
                if (!step.allFinite()) {
                    return false;
                }
                State trial = stepped(at, problem, step);
                Equations next = equations(trial.poses, trial.counts, problem.terms, std::nullopt);
                const double nextCost = next.r.squaredNorm();
                if (!(nextCost < enough)) {
                    return false;
                }
                at = std::move(trial);
                eq = std::move(next);
                cost = nextCost;
                return true;
            };
            bool improved = take(1e-10 * largest, 0.25 * cost);
            for (int attempt = 0; attempt < 40 && !improved; ++attempt) {
                improved = take(lambda, cost);
                lambda = improved ? std::max(lambda / 3.0, 1e-18) : 4.0 * lambda;
                if (lambda > 1e15) {
                    break;
                }
            }
            if (!improved || step.lpNorm<Eigen::Infinity>() < 1e-15) {
                break;
            }
        }
        if (iterations) {
            *iterations += it;
        }
        double worst = 0.0;
        for (Eigen::Index i = 0; i < eq.r.size(); ++i) {
            if (eq.rowMate[static_cast<size_t>(i)] >= 0) {
                worst = std::max(worst, std::abs(eq.r(i)));
            }
        }
        return worst < 1e-7;
    }

    // Brings the dragged point as close to its target as the mates allow. `at` must satisfy the
    // mates, and still does afterwards: each step goes along the motions the mates leave free, then
    // back onto the mates. (Pulling with a weak equation next to the mates instead bends them a
    // little, which ends beside the closest point, and creeps along curved paths.)
    void follow(State& at, const Problem& problem, const Target& drag, int* iterations) const {
        constexpr double kPull = 1e-6;   // the pull's weight against the mates' equations
        constexpr double kMaxTurn = 0.5; // radians a step may turn a part
        constexpr int kMostSteps = 2000; // a fine thread turns many times for a short pull
        const int n = columns();
        const Eigen::VectorXd scale = damping();
        const auto away = [&drag](const std::vector<Pose>& at) {
            const Pose& p = at[static_cast<size_t>(drag.part)];
            const Vec3 apart = p.point(drag.local) - drag.world;
            double sum = (apart - drag.along * drag.along.dot(apart)).squaredNorm();
            for (const auto& [local, world] : drag.also) {
                sum += (p.point(local) - world).squaredNorm();
            }
            return sum;
        };
        const int pullRows = drag.rows();
        double cost = away(at.poses);
        double lambda = 1e-3;
        for (int it = 0, whole = 0; it < kMostSteps && whole < 60 && cost > 1e-20; ++it) {
            const Equations eq = equations(at.poses, at.counts, problem.terms, drag);
            const Eigen::Index mateRows = eq.r.size() - pullRows; // the pull's rows come last
            std::vector<Eigen::Triplet<double>> mateEntries;
            std::vector<Eigen::Triplet<double>> pullEntries;
            for (const Eigen::Triplet<double>& t : eq.j) {
                if (t.row() < mateRows) {
                    mateEntries.push_back(t);
                } else {
                    pullEntries.emplace_back(static_cast<int>(t.row() - mateRows), t.col(), t.value());
                }
            }
            Eigen::SparseMatrix<double> M(mateRows, n);
            M.setFromTriplets(mateEntries.begin(), mateEntries.end());
            Eigen::SparseMatrix<double> P(pullRows, n);
            P.setFromTriplets(pullEntries.begin(), pullEntries.end());
            const Eigen::SparseMatrix<double> Mt = M.transpose();
            const Eigen::SparseMatrix<double> Pt = P.transpose();
            const Eigen::SparseMatrix<double> A = Mt * M + Eigen::SparseMatrix<double>(kPull * (Pt * P));
            const Eigen::VectorXd g = kPull * (Pt * eq.r.tail(pullRows));
            bool improved = false, cutShort = false;
            double moves = 0.0;
            for (int attempt = 0; attempt < 12; ++attempt, lambda *= 8.0) {
                Eigen::SparseMatrix<double> damped = A;
                for (Eigen::Index k = 0; k < n; ++k) {
                    damped.coeffRef(k, k) += kPull * lambda * scale(k);
                }
                const Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> ldlt(damped);
                if (ldlt.info() != Eigen::Success) {
                    continue;
                }
                // The step with M * step = 0 exactly: multipliers for the mates, a few rounds.
                Eigen::VectorXd multipliers = Eigen::VectorXd::Zero(mateRows);
                Eigen::VectorXd step;
                for (int round = 0; round < 4; ++round) {
                    step = ldlt.solve(-g - Mt * multipliers);
                    multipliers += M * step;
                }
                double turn = 0.0;
                for (size_t k = 0; k < m_members.size(); ++k) {
                    turn = std::max(turn, step.segment<3>(static_cast<Eigen::Index>(6 * k + 3)).norm());
                }
                cutShort = turn > kMaxTurn;
                if (cutShort) {
                    step *= kMaxTurn / turn;
                }
                State trial = stepped(at, problem, step);
                if (!solve(trial, problem, iterations)) {
                    continue;
                }
                const double next = away(trial.poses);
                if (next < cost) {
                    // Along a curve whose far side the target lies beyond, undamped steps overshoot
                    // from side to side: the damping settles where the gain matches the straight
                    // prediction (Nielsen's rule).
                    const double predicted = cost - (eq.r.tail(pullRows) + P * step).squaredNorm();
                    const double gain = predicted > 0.0 ? std::min((cost - next) / predicted, 1.5) : 0.0;
                    lambda = std::max(lambda * std::max(1.0 / 8.0, 1.0 - std::pow(2.0 * gain - 1.0, 3)), 1e-9);
                    moves = std::sqrt(step.cwiseAbs2().dot(scale));
                    at = std::move(trial);
                    cost = next;
                    improved = true;
                    break;
                }
            }
            if (iterations) {
                ++*iterations;
            }
            whole += cutShort ? 0 : 1;
            if (!improved || moves < 1e-9) {
                break;
            }
        }
    }

    // After a solve: which mates add no equation the earlier ones lack (in mate order, so the newest
    // gets the blame), and each member's remaining freedom. A limit holds nothing until it is
    // reached, so `limits` count only for whether their mates would add something then.
    void analyse(const std::vector<Pose>& poses, const Terms& terms, const std::vector<Count>& turns, const Terms& limits,
                 const std::vector<Count>& limitTurns, std::vector<bool>& addsNothing, std::vector<int>& freedom) const {
        const int n = columns();
        // Moves and turns in the same measure: how far a part's far side goes.
        const Eigen::VectorXd size = damping().cwiseSqrt();
        std::vector<Eigen::VectorXd> basis; // orthonormal rows found so far
        // What is left of an equation's row (as long as 1 or its own length) without the ones before it.
        const auto rest = [&](Eigen::VectorXd row) {
            const double length = row.norm();
            if (length > 1.0) {
                row /= length;
            }
            for (int pass = 0; pass < 2; ++pass) { // twice, for accuracy
                for (const Eigen::VectorXd& b : basis) {
                    row -= b.dot(row) * b;
                }
            }
            return row;
        };
        constexpr double kNothing = 1e-6; // rounding and the solver's own tolerance leave less than this
        const auto rows = [&](const Equations& eq, const auto& each) {
            Eigen::SparseMatrix<double, Eigen::RowMajor> J(eq.r.size(), n);
            J.setFromTriplets(eq.j.begin(), eq.j.end());
            for (Eigen::Index i = 0; i < J.rows(); ++i) {
                Eigen::VectorXd row = Eigen::VectorXd::Zero(n);
                for (Eigen::SparseMatrix<double, Eigen::RowMajor>::InnerIterator it(J, i); it; ++it) {
                    row(it.col()) = it.value() / size(it.col());
                }
                each(eq.rowMate[static_cast<size_t>(i)], rest(std::move(row)));
            }
        };
        std::map<int, bool> adds;
        rows(equations(poses, turns, terms, std::nullopt), [&](int mate, const Eigen::VectorXd& left) {
            const double length = left.norm();
            adds[mate] = adds[mate] || length > kNothing;
            if (length > kNothing) {
                basis.push_back(left / length);
            }
        });
        rows(equations(poses, limitTurns, limits, std::nullopt),
             [&](int mate, const Eigen::VectorXd& left) { adds[mate] = adds[mate] || left.norm() > kNothing; });
        for (const auto& [mate, any] : adds) {
            if (mate >= 0 && !any) {
                addsNothing[static_cast<size_t>(mate)] = true;
            }
        }
        // A member's motions the mates leave: the null space of J seen through its six columns.
        // With B the orthonormal rows, that is rank(I - Bk^T Bk) for its columns k. A part far from
        // what it is joined to turns only a little for how far it moves, so little counts.
        for (size_t k = 0; k < m_members.size(); ++k) {
            Eigen::Matrix<double, 6, 6> freePart = Eigen::Matrix<double, 6, 6>::Identity();
            for (const Eigen::VectorXd& b : basis) {
                const Eigen::Matrix<double, 6, 1> bk = b.segment<6>(static_cast<Eigen::Index>(6 * k));
                freePart -= bk * bk.transpose();
            }
            const Eigen::SelfAdjointEigenSolver<Eigen::Matrix<double, 6, 6>> eig(freePart);
            int free = 0;
            for (int i = 0; i < 6; ++i) {
                if (eig.eigenvalues()(i) > 1e-9) {
                    ++free;
                }
            }
            freedom[static_cast<size_t>(m_members[k])] = free;
        }
    }

private:
    const std::vector<Part>& m_parts;
    std::vector<int> m_members;
    std::vector<int> m_column; // per part: its first column, -1 if not a member
};

int findRoot(std::vector<int>& parent, int i) {
    while (parent[static_cast<size_t>(i)] != i) {
        parent[static_cast<size_t>(i)] = parent[static_cast<size_t>(parent[static_cast<size_t>(i)])];
        i = parent[static_cast<size_t>(i)];
    }
    return i;
}

bool floating(const std::vector<Part>& parts, int i) { return i >= 0 && !parts[static_cast<size_t>(i)].fixed; }

} // namespace

bool supports(MateType type, Primitive::Kind first, Primitive::Kind second, std::string* why) {
    Mate m;
    m.type = type;
    m.geometry[0].kind = first;
    m.geometry[1].kind = second;
    m.geometry[0].radius = m.geometry[1].radius = 1.0;
    std::vector<Term> terms;
    return termsOf(m, terms, why);
}

Matters whatMatters(const Mate& mate) {
    std::vector<Term> as;
    if (!termsOf(mate, as, nullptr)) {
        return {true, true}; // it says why it cannot work
    }
    const auto differs = [&as](const Mate& other) {
        std::vector<Term> terms;
        termsOf(other, terms, nullptr);
        return !std::ranges::equal(as, terms, [](const Term& a, const Term& b) {
            return a.kind == b.kind && a.parts == b.parts && a.point == b.point && a.direction == b.direction && a.value == b.value &&
                   a.sign == b.sign && a.across == b.across && a.size == b.size && a.zero == b.zero && a.low == b.low && a.high == b.high;
        });
    };
    Mate flipped = mate, turned = mate;
    flipped.flip = !mate.flip;
    turned.alignment = mate.alignment == Alignment::Aligned ? Alignment::AntiAligned : Alignment::Aligned;
    return {differs(flipped), differs(turned)};
}

Orientation closestOrientation(const Mate& mate, const std::vector<Part>& parts, std::optional<bool> side) {
    std::vector<Pose> poses;
    for (const Part& p : parts) {
        poses.push_back(p.pose);
    }
    Orientation best{Alignment::Aligned, side.value_or(false)};
    double bestError = std::numeric_limits<double>::infinity();
    for (const Alignment alignment : {Alignment::Aligned, Alignment::AntiAligned}) {
        for (const bool flip : {false, true}) {
            if (side && *side != flip) {
                continue;
            }
            Mate m = mate;
            m.alignment = alignment;
            m.flip = flip;
            std::vector<Term> terms;
            if (!termsOf(m, terms, nullptr)) {
                return best;
            }
            double error = 0.0;
            for (Term& t : terms) {
                anchor(t, poses);
                error += termError(t, poses);
            }
            if (error < bestError - 1e-12) {
                bestError = error;
                best = {alignment, flip};
            }
        }
    }
    return best;
}

Result solve(const std::vector<Part>& parts, const std::vector<Mate>& mates, const std::optional<Target>& drag) {
    Result result;
    result.mates.assign(mates.size(), MateStatus::Ok);
    result.with.resize(mates.size());
    result.freedom.assign(parts.size(), 0);
    for (const Part& p : parts) {
        result.poses.push_back(p.pose);
    }
    for (size_t i = 0; i < parts.size(); ++i) {
        result.freedom[i] = parts[i].fixed ? 0 : 6;
    }

    result.turned.assign(parts.size(), Vec3::Zero());
    result.turns.resize(mates.size());

    std::vector<std::vector<Term>> terms(mates.size());
    for (size_t m = 0; m < mates.size(); ++m) {
        if (!termsOf(mates[m], terms[m], nullptr)) {
            result.mates[m] = MateStatus::Unsupported;
        }
        double size = 0.0;
        for (const int part : mates[m].parts) {
            size = floating(parts, part) ? std::max(size, parts[static_cast<size_t>(part)].size) : size;
        }
        for (Term& t : terms[m]) {
            t.weight = angular(t.kind) && size > 0.0 ? size : 1.0;
            anchor(t, result.poses);
            if (t.limit) {
                settle(t, result.poses, t.start); // past a limit already: brought back to it
            }
        }
    }

    // Gears on axes that nothing else holds turn where they are, not round each other.
    for (size_t m = 0; m < mates.size(); ++m) {
        for (Term& t : terms[m]) {
            if (t.kind != TermKind::Gear || t.frame != Frame::Between) {
                continue;
            }
            const auto held = [&](int part) {
                return !floating(parts, part) || std::ranges::any_of(mates, [&](const Mate& other) {
                    return other.type != MateType::Gear && (other.parts[0] == part || other.parts[1] == part);
                });
            };
            if (!held(t.parts[0]) || !held(t.parts[1])) {
                t.frame = Frame::Fixed;
                t.start.turn = turnsShown(t, sidesOf(t, poseOf(result.poses, t.parts[0]), poseOf(result.poses, t.parts[1])));
                t.zero = t.start.turn;
            }
        }
    }

    // Clusters: floating parts joined by mates. Fixed parts and the assembly anchor them.
    std::vector<int> parent(parts.size());
    std::iota(parent.begin(), parent.end(), 0);
    for (size_t m = 0; m < mates.size(); ++m) {
        const auto [a, b] = mates[m].parts;
        if (result.mates[m] == MateStatus::Ok && floating(parts, a) && floating(parts, b)) {
            parent[static_cast<size_t>(findRoot(parent, a))] = findRoot(parent, b);
        }
    }
    std::map<int, std::vector<int>> members, clusterMates;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (!parts[i].fixed) {
            members[findRoot(parent, static_cast<int>(i))].push_back(static_cast<int>(i));
        }
    }
    for (size_t m = 0; m < mates.size(); ++m) {
        if (result.mates[m] != MateStatus::Ok) {
            continue;
        }
        const auto [a, b] = mates[m].parts;
        if (floating(parts, a)) {
            clusterMates[findRoot(parent, a)].push_back(static_cast<int>(m));
        } else if (floating(parts, b)) {
            clusterMates[findRoot(parent, b)].push_back(static_cast<int>(m));
        } else {
            // Between parts that cannot move: it holds or it does not.
            double error = 0.0;
            for (const Term& t : terms[m]) {
                error += termError(t, result.poses);
            }
            result.mates[m] = std::sqrt(error) < 1e-7 ? MateStatus::Redundant : MateStatus::Conflicting;
            if (result.mates[m] == MateStatus::Conflicting) {
                result.solved = false;
            }
        }
    }

    for (auto& [root, cluster] : members) {
        std::vector<int>& active = clusterMates[root];
        if (active.empty()) {
            continue; // nothing holds these parts: they stay where they are, free
        }
        const Cluster solverCluster(parts, cluster);
        // Limits count while they hold a value at a bound.
        const auto problemOf = [&terms](const std::vector<int>& use) {
            Problem p;
            for (const int m : use) {
                for (const Term& t : terms[static_cast<size_t>(m)]) {
                    (!t.limit || t.active ? p.terms : p.watched).emplace_back(m, &t);
                }
            }
            return p;
        };
        const auto startsOf = [](const Terms& list) {
            std::vector<Count> starts;
            for (const auto& [mate, term] : list) {
                starts.push_back(term->start);
            }
            return starts;
        };
        const std::optional<Target> pull =
            drag && std::find(cluster.begin(), cluster.end(), drag->part) != cluster.end() ? drag : std::nullopt;
        const std::vector<Pose> start = result.poses;
        // Meets the mates and goes as near the pull as they let it. `gently`: values far from where
        // they are now are gone to little by little, for mates that lose their way in one leap.
        const auto reach = [&](const std::vector<int>& use, State& at, bool gently) {
            const Problem problem = problemOf(use);
            at = {start, startsOf(problem.terms), startsOf(problem.watched), std::vector<Vec3>(parts.size(), Vec3::Zero())};
            struct Value {
                Term* term;
                double from, to;
            };
            std::vector<Value> values;
            for (const auto& [mate, term] : problem.terms) {
                const TermKind k = term->kind;
                if (gently && (k == TermKind::OnPlane || k == TermKind::LineDistance || k == TermKind::PointDistance ||
                               k == TermKind::Angle || k == TermKind::Turn)) {
                    const double from = measure(*term, start, term->start);
                    if (std::abs(from - term->value) * term->weight > 1e-6) {
                        values.push_back({const_cast<Term*>(term), from, term->value});
                    }
                }
            }
            if (gently && values.empty()) {
                return false; // as before
            }
            const int steps = gently ? 24 : 1;
            bool there = true;
            for (int k = 1; k <= steps && there; ++k) {
                for (const Value& v : values) {
                    v.term->value = k == steps ? v.to : std::lerp(v.from, v.to, static_cast<double>(k) / steps);
                }
                there = solverCluster.solve(at, problem, &result.iterations);
            }
            for (const Value& v : values) {
                v.term->value = v.to;
            }
            if (there && pull) {
                solverCluster.follow(at, problem, *pull, &result.iterations);
            }
            return there;
        };
        // The limits `at` is past, which hold at their bounds from now on.
        const auto settleAll = [&](const std::vector<int>& use, const State& at) {
            std::vector<Term*> past;
            const Problem problem = problemOf(use);
            for (size_t i = 0; i < problem.watched.size(); ++i) {
                Term* t = const_cast<Term*>(problem.watched[i].second);
                if (settle(*t, at.poses, at.watched[i])) {
                    past.push_back(t);
                }
            }
            return past;
        };
        const auto attempt = [&](const std::vector<int>& use, State& at, bool gently = false) {
            std::vector<Term*> held; // since the start of this attempt
            while (reach(use, at, gently)) {
                // A limit the motion went past holds at its bound, and the motion is worked out again.
                const std::vector<Term*> past = settleAll(use, at);
                if (past.empty()) {
                    return true;
                }
                held.insert(held.end(), past.begin(), past.end());
            }
            // Too many limits held at once: one that was passed on the way need not be in the end.
            for (auto it = held.rbegin(); it != held.rend(); ++it) {
                (*it)->active = false;
                if (reach(use, at, gently)) {
                    const std::vector<Term*> past = settleAll(use, at);
                    if (past.empty()) {
                        return true;
                    }
                    for (Term* t : past) {
                        t->active = false;
                    }
                }
                (*it)->active = true;
            }
            for (Term* t : held) {
                t->active = false;
            }
            return false;
        };

        State now;
        bool ok = attempt(active, now) || attempt(active, now, true);
        // Conflicts: leave out the newest mate whose absence lets the others hold, and repeat.
        while (!ok && !active.empty()) {
            int culprit = active.back();
            for (auto it = active.rbegin(); it != active.rend(); ++it) {
                std::vector<int> rest;
                std::copy_if(active.begin(), active.end(), std::back_inserter(rest), [&](int m) { return m != *it; });
                if (attempt(rest, now)) {
                    culprit = *it;
                    ok = true;
                    break;
                }
            }
            result.mates[static_cast<size_t>(culprit)] = MateStatus::Conflicting;
            result.solved = false;
            for (const int m : active) {
                const auto& pc = mates[static_cast<size_t>(culprit)].parts;
                const auto& pm = mates[static_cast<size_t>(m)].parts;
                const bool shares = (floating(parts, pc[0]) && (pc[0] == pm[0] || pc[0] == pm[1])) ||
                                    (floating(parts, pc[1]) && (pc[1] == pm[0] || pc[1] == pm[1]));
                if (m != culprit && shares) {
                    result.with[static_cast<size_t>(culprit)].push_back(m);
                }
            }
            std::erase(active, culprit);
            if (!ok && !active.empty()) {
                ok = attempt(active, now);
            } else if (!ok) {
                now = {start, {}, {}, std::vector<Vec3>(parts.size(), Vec3::Zero())};
            }
        }
        for (const int part : cluster) {
            result.poses[static_cast<size_t>(part)] = now.poses[static_cast<size_t>(part)];
            result.turned[static_cast<size_t>(part)] = now.turned[static_cast<size_t>(part)];
        }
        // Limits reached or not are not taken for held: they let the parts go the other way.
        const Problem problem = problemOf(active);
        Problem held, limits;
        std::vector<Count> heldTurns, limitTurns;
        const auto sort = [&](const Terms& list, const std::vector<Count>& turns) {
            for (size_t i = 0; i < list.size(); ++i) {
                const auto& [mate, term] = list[i];
                (term->limit ? limits : held).terms.push_back(list[i]);
                (term->limit ? limitTurns : heldTurns).push_back(turns[i]);
                if (term->kind == TermKind::Angle) {
                    result.turns[static_cast<size_t>(mate)] = {turns[i].turn[0], turns[i].axis};
                }
            }
        };
        sort(problem.terms, now.counts);
        sort(problem.watched, now.watched);
        std::vector<bool> addsNothing(mates.size(), false);
        solverCluster.analyse(result.poses, held.terms, heldTurns, limits.terms, limitTurns, addsNothing, result.freedom);
        for (const int m : active) {
            if (addsNothing[static_cast<size_t>(m)]) {
                result.mates[static_cast<size_t>(m)] = MateStatus::Redundant;
            }
        }
    }
    return result;
}

} // namespace solver
} // namespace bl::assembly
