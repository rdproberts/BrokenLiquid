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
    double best = std::numeric_limits<double>::infinity(), side = 1.0;
    for (const Piece& piece : pieces) {
        Eigen::Vector2d nearest, normal; // the nearest point of the piece, and its outward normal there
        if (piece.round) {
            const Eigen::Vector2d r = q - piece.centre;
            const double past = std::remainder(std::atan2(r.y(), r.x()) - piece.start - 0.5 * piece.sweep, 2.0 * std::numbers::pi);
            const double at = piece.start + 0.5 * piece.sweep + std::clamp(past, -0.5 * piece.sweep, 0.5 * piece.sweep);
            normal = Eigen::Vector2d(std::cos(at), std::sin(at));
            nearest = piece.centre + piece.radius * normal;
            normal *= piece.away;
        } else {
            const Eigen::Vector2d along = piece.to - piece.from;
            const double t = std::clamp((q - piece.from).dot(along) / along.squaredNorm(), 0.0, 1.0);
            nearest = piece.from + t * along;
            normal = piece.outward;
        }
        const Eigen::Vector2d off = q - nearest;
        if (const double d = off.squaredNorm(); d < best) {
            best = d;
            side = off.dot(normal) < 0.0 ? -1.0 : 1.0;
        }
    }
    return side * std::sqrt(best);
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
    Angle,         // D0 . D1 - value                (1) value = cos(angle)
    // Turns and moves compared (1 row each); worked out from the poses, their derivatives by small
    // moves. Angles are counted from where the solve started, so a solve can turn a side by less
    // than half a turn.
    Gear,       // r0 * turn0 + sign * r1 * turn1     (each round its own axis)
    RackPinion, // move1 - sign * r0 * turn0          (the rack along its edge, the pinion round its axis)
    Screw,      // move1 - sign * pitch * turn1 / 2pi (both along and round axis 0)
    Turn,       // angle of U1 from U0 round D0 - value (radians; a hinge's limits)
    Follow,     // how far point 0 is from cam 1's outline, less radius 0
};

bool numeric(TermKind k) {
    return k == TermKind::Gear || k == TermKind::RackPinion || k == TermKind::Screw || k == TermKind::Turn ||
           k == TermKind::Follow;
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
        Term t = role(TermKind::PointDistance, i, j);
        t.value = d;
        m_out.push_back(t);
    }
    void lineDistance(int point, int line, double d) {
        Term t = role(TermKind::LineDistance, point, line);
        t.value = d;
        m_out.push_back(t);
    }
    void angle(int i, int j, double degrees) {
        Term t = role(TermKind::Angle, i, j);
        t.value = std::cos(degrees * std::numbers::pi / 180.0) * (m_mate.flip ? -1.0 : 1.0);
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
    double low = mate.minimum, high = mate.maximum;
    const double side = mate.flip ? -1.0 : 1.0;
    switch (t.kind) {
    case TermKind::OnPlane: // value = side * distance
        low *= side;
        high *= side;
        break;
    case TermKind::Angle: // value = side * cos(angle)
        low = side * std::cos(mate.maximum * std::numbers::pi / 180.0);
        high = side * std::cos(mate.minimum * std::numbers::pi / 180.0);
        break;
    case TermKind::Turn:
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

// The residual of a turn-and-move term.
double coupled(const Term& t, const Pose& p0, const Pose& p1) {
    const Sides s = sidesOf(t, p0, p1);
    switch (t.kind) {
    case TermKind::Gear: {
        const std::array<double, 2> a = gearAngles(t, s);
        return t.size[0] * wrapped(a[0] - t.zero[0]) + t.sign * t.size[1] * wrapped(a[1] - t.zero[1]);
    }
    case TermKind::RackPinion: {
        const double move = (s.point[1] - s.point[0]).dot(s.direction[1]);
        return move - t.zero[1] - t.sign * t.size[0] * wrapped(pinionAngle(t, s) - t.zero[0]);
    }
    case TermKind::Screw: {
        const double move = (s.point[1] - s.point[0]).dot(s.direction[0]);
        return move - t.zero[1] - t.sign * t.size[0] * wrapped(relativeAngle(s) - t.zero[0]) / (2.0 * std::numbers::pi);
    }
    case TermKind::Turn:
        // Motor targets can cross the seam on every revolution. Limits use signed angles.
        return t.limit ? relativeAngle(s) - t.value : wrapped(relativeAngle(s) - t.value);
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

// Counts a coupling's turns and moves from `poses`, where a solve starts: it holds there.
void anchor(Term& t, const std::vector<Pose>& poses);

// Values of a term, and their derivatives by P0, D0, P1, D1 (each rows x 3).
struct Evaluated {
    Eigen::Matrix<double, 3, 1> value;
    std::array<Eigen::Matrix3d, 4> by; // dP0, dD0, dP1, dD1 (top `rows` rows used)
    std::array<Vec3, 2> point, direction;
};

Evaluated evaluate(const Term& t, const std::vector<Pose>& poses) {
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
    case TermKind::Parallel:
        e.value = D0 - t.sign * D1;
        e.by[1] = Mat3::Identity();
        e.by[3] = -t.sign * Mat3::Identity();
        break;
    case TermKind::Perpendicular:
        e.value(0) = D0.dot(D1);
        e.by[1].row(0) = D1.transpose();
        e.by[3].row(0) = D0.transpose();
        break;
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
        const Vec3 u = n > 1e-12 ? Vec3(a / n) : Vec3::UnitX();
        e.value(0) = n - t.value;
        e.by[0].row(0) = u.transpose();
        e.by[2].row(0) = -u.transpose();
        break;
    }
    case TermKind::LineDistance: {
        const Vec3 w = a.cross(D1);
        const double n = w.norm();
        const Vec3 u = n > 1e-12 ? Vec3(w / n) : Vec3::Zero();
        e.value(0) = n - t.value;
        e.by[0].row(0) = u.transpose() * -crossMatrix(D1);
        e.by[2].row(0) = u.transpose() * crossMatrix(D1);
        e.by[3].row(0) = u.transpose() * crossMatrix(a);
        break;
    }
    case TermKind::Angle: {
        const double cosine = D0.dot(D1);
        // Limits measure the cosine. For a prescribed angle use radians:
        // the cosine loses both slope and precision near parallel.
        if (t.limit) {
            e.value(0) = cosine - t.value;
            e.by[1].row(0) = D1.transpose();
            e.by[3].row(0) = D0.transpose();
            break;
        }
        const Vec3 normal = D0.cross(D1);
        const double sine = normal.norm();
        e.value(0) = std::atan2(sine, cosine) - std::acos(std::clamp(t.value, -1., 1.));
        if (sine > 1e-10) {
            const Vec3 axis = normal / sine;
            e.by[1].row(0) = D0.cross(axis).transpose();
            e.by[3].row(0) = axis.cross(D1).transpose();
        } else if (std::abs(e.value(0)) > 1e-10) {
            // At parallel choose a tangent for the first step away from zero.
            const Vec3 u = D0.unitOrthogonal();
            const Vec3 tangent = (u + 0.5 * D0.cross(u)).normalized();
            e.by[1].row(0) = tangent.transpose();
            e.by[3].row(0) = -cosine * tangent.transpose();
        }
        break;
    }
    case TermKind::Gear:
    case TermKind::RackPinion:
    case TermKind::Screw:
    case TermKind::Turn:
    case TermKind::Follow: e.value(0) = coupled(t, poseOf(poses, t.parts[0]), poseOf(poses, t.parts[1])); break;
    }
    return e;
}

// What a limit term measures: its residual with `value` at 0.
double measure(const Term& t, const std::vector<Pose>& poses) { return evaluate(t, poses).value(0) + t.value; }

// A limit holds at the bound it is past, if it is past one.
bool settle(Term& t, const std::vector<Pose>& poses) {
    constexpr double kTolerance = 1e-9;
    const double q = measure(t, poses);
    if (q < t.low - kTolerance || q > t.high + kTolerance) {
        t.active = true;
        t.value = q < t.low ? t.low : t.high;
        return true;
    }
    return false;
}

double termError(const Term& t, const std::vector<Pose>& poses) {
    if (t.limit && !t.active) {
        const double q = measure(t, poses);
        const double past = q < t.low ? t.low - q : q > t.high ? q - t.high : 0.0;
        return past * past;
    }
    return evaluate(t, poses).value.head(t.rows()).squaredNorm();
}

void anchor(Term& t, const std::vector<Pose>& poses) {
    if (!numeric(t.kind) || t.kind == TermKind::Turn || t.kind == TermKind::Follow) {
        return;
    }
    const Sides s = sidesOf(t, poseOf(poses, t.parts[0]), poseOf(poses, t.parts[1]));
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
        const std::array<double, 2> a = gearAngles(t, s);
        t.zero = {a[0], a[1]};
        break;
    }
    case TermKind::RackPinion:
        t.frame = parallel ? Frame::Fixed : Frame::Other;
        t.zero = {pinionAngle(t, s), (s.point[1] - s.point[0]).dot(s.direction[1])};
        break;
    case TermKind::Screw: t.zero = {relativeAngle(s), (s.point[1] - s.point[0]).dot(s.direction[0])}; break;
    default: break;
    }
}

// --- One cluster of parts joined by mates ----------------------------------------------------------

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
    Equations equations(const std::vector<Pose>& poses, const std::vector<std::pair<int, const Term*>>& terms,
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
        for (const auto& [mate, term] : terms) {
            if (numeric(term->kind)) {
                coupledRow(poses, *term, row, eq);
                eq.rowMate.push_back(mate);
                ++row;
                continue;
            }
            const Evaluated e = evaluate(*term, poses);
            const int n = term->rows();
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
    void coupledRow(const std::vector<Pose>& poses, const Term& t, int row, Equations& eq) const {
        constexpr double kStep = 1e-6; // mm, radians
        const Pose& p0 = poseOf(poses, t.parts[0]);
        const Pose& p1 = poseOf(poses, t.parts[1]);
        eq.r(row) = coupled(t, p0, p1);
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
                    v[static_cast<size_t>(way)] = side == 0 ? coupled(t, nudged, p1) : coupled(t, p0, nudged);
                }
                if (const double d = (v[0] - v[1]) / (2.0 * kStep); d != 0.0) {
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

    // Levenberg-Marquardt from `poses`. Returns whether every equation holds.
    bool solve(std::vector<Pose>& poses, const std::vector<std::pair<int, const Term*>>& terms,
               int* iterations) const {
        constexpr double kTolerance = 1e-10;
        const int n = columns();
        Equations eq = equations(poses, terms, std::nullopt);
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
            if (lambda < 0.0) {
                double largest = 0.0;
                for (Eigen::Index k = 0; k < n; ++k) {
                    largest = std::max(largest, A.coeff(k, k) / scale(k));
                }
                lambda = 1e-3 * std::max(largest, 1e-12);
            }
            bool improved = false;
            Eigen::VectorXd step;
            for (int attempt = 0; attempt < 40; ++attempt) {
                Eigen::SparseMatrix<double> damped = A;
                for (Eigen::Index k = 0; k < n; ++k) {
                    damped.coeffRef(k, k) += lambda * scale(k);
                }
                Eigen::SimplicialLDLT<Eigen::SparseMatrix<double>> ldlt(damped);
                if (ldlt.info() != Eigen::Success) {
                    lambda *= 4.0;
                    continue;
                }
                step = ldlt.solve(-g);
                const std::vector<Pose> trial = moved(poses, step);
                Equations next = equations(trial, terms, std::nullopt);
                const double nextCost = next.r.squaredNorm();
                if (nextCost < cost) {
                    poses = trial;
                    eq = std::move(next);
                    cost = nextCost;
                    lambda = std::max(lambda / 3.0, 1e-18);
                    improved = true;
                    break;
                }
                lambda *= 4.0;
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

    // Brings the dragged point as close to its target as the mates allow. `poses` must satisfy the
    // mates, and still does afterwards: each step goes along the motions the mates leave free, then
    // back onto the mates. (Pulling with a weak equation next to the mates instead bends them a
    // little, which ends beside the closest point, and creeps along curved paths.)
    void follow(std::vector<Pose>& poses, const std::vector<std::pair<int, const Term*>>& terms, const Target& drag,
                int* iterations) const {
        constexpr double kPull = 1e-6;   // the pull's weight against the mates' equations
        constexpr double kMaxTurn = 0.5; // radians a step may turn a part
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
        double cost = away(poses);
        double lambda = 1e-3;
        for (int it = 0; it < 60 && cost > 1e-20; ++it) {
            const Equations eq = equations(poses, terms, drag);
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
            bool improved = false;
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
                if (turn > kMaxTurn) {
                    step *= kMaxTurn / turn;
                }
                std::vector<Pose> trial = moved(poses, step);
                if (!solve(trial, terms, iterations)) {
                    continue;
                }
                const double next = away(trial);
                if (next < cost) {
                    // Along a curve whose far side the target lies beyond, undamped steps overshoot
                    // from side to side: the damping settles where the gain matches the straight
                    // prediction (Nielsen's rule).
                    const double predicted = cost - (eq.r.tail(pullRows) + P * step).squaredNorm();
                    const double gain = predicted > 0.0 ? std::min((cost - next) / predicted, 1.5) : 0.0;
                    lambda = std::max(lambda * std::max(1.0 / 8.0, 1.0 - std::pow(2.0 * gain - 1.0, 3)), 1e-9);
                    moves = std::sqrt(step.cwiseAbs2().dot(scale));
                    poses = std::move(trial);
                    cost = next;
                    improved = true;
                    break;
                }
            }
            if (iterations) {
                ++*iterations;
            }
            if (!improved || moves < 1e-9) {
                break;
            }
        }
    }

    // After a solve: which mates add no equation the earlier ones lack (in mate order, so the newest
    // gets the blame), and each member's remaining freedom.
    void analyse(const std::vector<Pose>& poses, const std::vector<std::pair<int, const Term*>>& terms,
                 std::vector<bool>& addsNothing, std::vector<int>& freedom) const {
        const int n = columns();
        const Equations eq = equations(poses, terms, std::nullopt);
        Eigen::SparseMatrix<double, Eigen::RowMajor> J(eq.r.size(), n);
        J.setFromTriplets(eq.j.begin(), eq.j.end());
        std::vector<Eigen::VectorXd> basis; // orthonormal rows found so far
        std::vector<bool> independent(eq.rowMate.size(), false);
        for (Eigen::Index i = 0; i < J.rows(); ++i) {
            Eigen::VectorXd row = Eigen::VectorXd::Zero(n);
            for (Eigen::SparseMatrix<double, Eigen::RowMajor>::InnerIterator it(J, i); it; ++it) {
                row(it.col()) = it.value();
            }
            const double length = row.norm();
            if (length < 1e-12) {
                continue;
            }
            row /= length;
            for (int pass = 0; pass < 2; ++pass) { // twice, for accuracy
                for (const Eigen::VectorXd& b : basis) {
                    row -= b.dot(row) * b;
                }
            }
            const double rest = row.norm();
            if (rest > 1e-6) {
                basis.push_back(row / rest);
                independent[static_cast<size_t>(i)] = true;
            }
        }
        std::map<int, bool> adds;
        for (size_t i = 0; i < eq.rowMate.size(); ++i) {
            adds[eq.rowMate[i]] = adds[eq.rowMate[i]] || independent[i];
        }
        for (const auto& [mate, any] : adds) {
            if (mate >= 0 && !any) {
                addsNothing[static_cast<size_t>(mate)] = true;
            }
        }
        // A member's motions the mates leave: the null space of J seen through its six columns.
        // With B the orthonormal rows, that is rank(I - Bk^T Bk) for its columns k.
        for (size_t k = 0; k < m_members.size(); ++k) {
            Eigen::Matrix<double, 6, 6> fixedPart = Eigen::Matrix<double, 6, 6>::Zero();
            for (const Eigen::VectorXd& b : basis) {
                const Eigen::Matrix<double, 6, 1> bk = b.segment<6>(static_cast<Eigen::Index>(6 * k));
                fixedPart += bk * bk.transpose();
            }
            const Eigen::SelfAdjointEigenSolver<Eigen::Matrix<double, 6, 6>> eig(fixedPart);
            int free = 0;
            for (int i = 0; i < 6; ++i) {
                if (eig.eigenvalues()(i) < 1.0 - 1e-6) {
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

Orientation closestOrientation(const Mate& mate, const std::vector<Part>& parts) {
    std::vector<Pose> poses;
    for (const Part& p : parts) {
        poses.push_back(p.pose);
    }
    Orientation best;
    double bestError = std::numeric_limits<double>::infinity();
    for (const Alignment alignment : {Alignment::Aligned, Alignment::AntiAligned}) {
        for (const bool flip : {false, true}) {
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

    std::vector<std::vector<Term>> terms(mates.size());
    for (size_t m = 0; m < mates.size(); ++m) {
        if (!termsOf(mates[m], terms[m], nullptr)) {
            result.mates[m] = MateStatus::Unsupported;
        }
        for (Term& t : terms[m]) {
            anchor(t, result.poses);
            if (t.limit) {
                settle(t, result.poses); // past a limit already: brought back to it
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
        // Limits count while they hold a value at a bound; `limits` false leaves them all out.
        const auto termList = [&terms](const std::vector<int>& use, bool limits = true) {
            std::vector<std::pair<int, const Term*>> list;
            for (const int m : use) {
                for (const Term& t : terms[static_cast<size_t>(m)]) {
                    if (!t.limit || (limits && t.active)) {
                        list.emplace_back(m, &t);
                    }
                }
            }
            return list;
        };
        const std::optional<Target> pull =
            drag && std::find(cluster.begin(), cluster.end(), drag->part) != cluster.end() ? drag : std::nullopt;
        const std::vector<Pose> start = result.poses;
        auto attempt = [&](const std::vector<int>& use, std::vector<Pose>& poses) {
            for (int round = 0;; ++round) {
                poses = start;
                const auto list = termList(use);
                if (!solverCluster.solve(poses, list, &result.iterations)) {
                    return false;
                }
                if (pull) {
                    solverCluster.follow(poses, list, *pull, &result.iterations);
                }
                // A limit the motion went past holds at its bound, and the motion is worked out again.
                bool past = false;
                for (const int m : use) {
                    for (Term& t : terms[static_cast<size_t>(m)]) {
                        past = (t.limit && !t.active && settle(t, poses)) || past;
                    }
                }
                if (!past || round == 8) {
                    return true;
                }
            }
        };

        std::vector<Pose> poses;
        bool ok = attempt(active, poses);
        // Conflicts: leave out the newest mate whose absence lets the others hold, and repeat.
        while (!ok && !active.empty()) {
            int culprit = active.back();
            std::vector<Pose> without;
            for (auto it = active.rbegin(); it != active.rend(); ++it) {
                std::vector<int> rest;
                std::copy_if(active.begin(), active.end(), std::back_inserter(rest), [&](int m) { return m != *it; });
                if (attempt(rest, without)) {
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
            if (ok) {
                poses = without;
            } else if (!active.empty()) {
                ok = attempt(active, poses);
            } else {
                poses = start;
            }
        }
        for (const int part : cluster) {
            result.poses[static_cast<size_t>(part)] = poses[static_cast<size_t>(part)];
        }
        std::vector<bool> addsNothing(mates.size(), false);
        solverCluster.analyse(result.poses, termList(active, false), addsNothing, result.freedom);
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
