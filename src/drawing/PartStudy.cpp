#include "drawing/PartStudy.h"

#include "doc/BoardShape.h"
#include "doc/Rebuild.h"
#include "drawing/LineWork.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_IndexedMap.hxx>
#include <NCollection_List.hxx>
#include <Standard_Failure.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Cone.hxx>
#include <gp_Cylinder.hxx>

#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <unordered_map>

namespace bl::drawing {
namespace {

constexpr double kPi = std::numbers::pi;

std::array<double, 3> coordinates(const gp_Pnt& p) { return {p.X(), p.Y(), p.Z()}; }
std::array<double, 3> coordinates(const gp_Dir& d) { return {d.X(), d.Y(), d.Z()}; }

// The model axis a direction runs along; -1: none.
int axisAlong(const gp_Dir& d) {
    const std::array<double, 3> c = coordinates(d);
    for (int k = 0; k < 3; ++k) {
        if (std::abs(c[k]) > 1.0 - 1e-9) {
            return k;
        }
    }
    return -1;
}

using FaceOwners = NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher>;

struct Names {
    std::unordered_map<TopoDS_Shape, std::vector<std::string>, TopTools_ShapeMapHasher, TopTools_ShapeMapHasher> of;

    const std::vector<std::string>& at(const TopoDS_Shape& face) const {
        static const std::vector<std::string> none;
        const auto it = of.find(face);
        return it == of.end() ? none : it->second;
    }
};

bool carries(const std::vector<std::string>& names, const std::string& key) {
    return std::any_of(names.begin(), names.end(), [&key](const std::string& n) { return n.find(key) != std::string::npos; });
}

} // namespace

bool Round::full() const { return sweep > 2.0 * kPi - 1e-4; }

std::optional<SquareView> squareView(const View& view) {
    SquareView s;
    s.view = &view;
    const gp_Dir directions[3] = {view.axes.right, view.axes.up(), view.axes.normal};
    for (int i = 0; i < 3; ++i) {
        s.axis[i] = axisAlong(directions[i]);
        if (s.axis[i] < 0) {
            return std::nullopt;
        }
        s.sign[i] = coordinates(directions[i])[s.axis[i]] > 0.0 ? 1.0 : -1.0;
    }
    return s;
}

// --- Places ------------------------------------------------------------------------------------------------

int Places::find(double at, double tolerance) const {
    int best = -1;
    for (int i = 0; i < size(); ++i) {
        if (std::abs(m_at[i] - at) <= tolerance && (best < 0 || std::abs(m_at[i] - at) < std::abs(m_at[best] - at))) {
            best = i;
        }
    }
    return best;
}

int Places::add(double at, double tolerance) {
    if (const int i = find(at, tolerance); i >= 0) {
        return i;
    }
    m_at.push_back(at);
    m_parent.push_back(size() - 1);
    flat.push_back(false);
    round.push_back(false);
    sketched.push_back(false);
    beside.push_back(false);
    return size() - 1;
}

int Places::root(int i) const {
    while (m_parent[i] != i) {
        i = m_parent[i];
    }
    return i;
}

bool Places::joined(int a, int b) const { return root(a) == root(b); }

bool Places::join(int a, int b) {
    const int x = root(a), y = root(b);
    if (x == y) {
        return false;
    }
    m_parent[std::max(x, y)] = std::min(x, y);
    return true;
}

std::vector<int> Places::sorted() const {
    std::vector<int> order(m_at.size());
    for (size_t i = 0; i < order.size(); ++i) {
        order[i] = static_cast<int>(i);
    }
    std::sort(order.begin(), order.end(), [this](int a, int b) { return m_at[a] < m_at[b]; });
    return order;
}

// --- The part ------------------------------------------------------------------------------------------------

namespace {

class Surveyor {
public:
    Surveyor(const doc::PartModel& part, PartStudy& out) : m_part(part), m_out(out) {
        for (size_t i = 0; i < part.features.size(); ++i) {
            const doc::Feature& f = part.features[i];
            if (f.suppressed) {
                continue;
            }
            const std::string key = doc::namingKey(f.id) + "/";
            if (f.board) {
                m_slots.push_back(key + "Board/slot.");
                for (const doc::BoardShape::Hole& hole : f.board->holes) {
                    if (!hole.owner.empty()) {
                        m_leads.insert(key + "Board/" + hole.name);
                    }
                }
            }
            switch (f.type) {
            case doc::FeatureType::Hole: m_holes.emplace_back(static_cast<int>(i), key); break;
            case doc::FeatureType::Fillet: m_fillets.emplace_back(static_cast<int>(i), key); break;
            case doc::FeatureType::Shell: m_shells.emplace_back(static_cast<int>(i), key); break;
            case doc::FeatureType::Draft: m_drafts.push_back(static_cast<int>(i)); break;
            case doc::FeatureType::Extrude:
                if (f.extrude.draft != 0.0) {
                    m_drafts.push_back(static_cast<int>(i));
                }
                break;
            case doc::FeatureType::Sweep:
            case doc::FeatureType::Loft: m_swept.push_back(key); break;
            case doc::FeatureType::Pattern: m_patterns.push_back(key); break;
            default: break;
            }
        }
    }

    void run() {
        for (const doc::BuiltThread& t : m_part.threads) {
            if (!t.cosmetic) {
                m_threads.push_back(&t);
            }
        }
        Bnd_Box box;
        for (const doc::Body& b : m_part.bodies) {
            if (b.visible && !b.shape.IsNull() && !m_part.isFitted(b)) {
                BRepBndLib::AddOptimal(b.shape, box, false, false);
            }
        }
        if (box.IsVoid()) {
            return;
        }
        box.Get(m_out.low[0], m_out.low[1], m_out.low[2], m_out.high[0], m_out.high[1], m_out.high[2]);
        for (int k = 0; k < 3; ++k) {
            m_out.size = std::max(m_out.size, m_out.high[k] - m_out.low[k]);
        }
        m_out.tolerance = 1e-5 * std::max(1.0, 0.01 * m_out.size);
        for (const doc::Body& b : m_part.bodies) {
            if (b.visible && !b.shape.IsNull() && !m_part.isFitted(b)) {
                body(b);
            }
        }
        mergeRounds();
        sweptSketches();
        placeRounds();
        notes();
    }

private:
    int holeOf(const std::vector<std::string>& names) const {
        for (const auto& [index, key] : m_holes) {
            if (carries(names, key)) {
                return index;
            }
        }
        return -1;
    }
    bool isSwept(const std::vector<std::string>& names) const {
        return std::any_of(m_swept.begin(), m_swept.end(), [&names](const std::string& key) {
            return carries(names, key + "Side") || carries(names, key + "Face") || carries(names, key + "Wall");
        });
    }

    void body(const doc::Body& b) {
        Names names;
        for (const auto& [face, name] : b.named.faces) {
            names.of[face].push_back(name);
        }
        FaceOwners owners;
        TopExp::MapShapesAndAncestors(b.shape, TopAbs_EDGE, TopAbs_FACE, owners);
        NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
        TopExp::MapShapes(b.shape, TopAbs_FACE, faces);
        for (int i = 1; i <= faces.Extent(); ++i) {
            const TopoDS_Face face = TopoDS::Face(faces(i));
            const std::vector<std::string>& called = names.at(face);
            if (std::ranges::any_of(called, [&](const std::string& name) {
                    return std::ranges::any_of(m_slots, [&](const std::string& slot) { return name.starts_with(slot); });
                })) {
                continue; // for the leads of a part
            }
            const BRepAdaptor_Surface s(face);
            switch (s.GetType()) {
            case GeomAbs_Plane: flat(face, called, owners); break;
            case GeomAbs_Cylinder: cylinder(face, s, called, owners); break;
            case GeomAbs_Cone: cone(face, s, called); break;
            case GeomAbs_Torus:
            case GeomAbs_Sphere: break; // the radius' fillet note or the profile's dimensions say it
            default:
                if (!isSwept(called)) {
                    m_out.freeForm = true;
                }
            }
            for (const auto& [index, key] : m_fillets) {
                if (carries(called, key)) {
                    ++m_filletFaces[index];
                }
            }
        }
    }

    // Whether a sloped face is a chamfer: its neighbours turn away from it to the same side, and are
    // themselves about square to each other. The flank of a tooth or the side of a polygon is not.
    static bool takesCornerOff(const TopoDS_Face& face, const gp_Dir& normal, int m, const FaceOwners& owners) {
        const int u = (m + 1) % 3, v = (m + 2) % 3;
        const auto angle = [u, v](const gp_Dir& d) { return std::atan2(coordinates(d)[v], coordinates(d)[u]); };
        std::vector<double> turns;
        for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
            const TopoDS_Edge edge = TopoDS::Edge(ex.Current());
            const BRepAdaptor_Curve curve(edge);
            const int at = owners.FindIndex(edge);
            if (at <= 0 || curve.GetType() != GeomAbs_Line || axisAlong(curve.Line().Direction()) != m) {
                continue;
            }
            for (const TopoDS_Shape& owner : owners(at)) {
                if (owner.IsSame(face)) {
                    continue;
                }
                const std::optional<gp_Dir> beside = normalBeside(edge, TopoDS::Face(owner), 0.5);
                if (!beside || std::abs(coordinates(*beside)[m]) > 1e-6) {
                    return true; // the corner of something else
                }
                turns.push_back(std::remainder(angle(*beside) - angle(normal), 2.0 * kPi));
            }
        }
        if (turns.size() != 2) {
            return true; // open, or cut up: as before
        }
        constexpr double kLeast = 10.0 * kPi / 180.0, kMost = 100.0 * kPi / 180.0;
        return turns[0] * turns[1] < 0.0 && std::min(std::abs(turns[0]), std::abs(turns[1])) > kLeast &&
               std::abs(turns[0]) + std::abs(turns[1]) < kMost;
    }

    void flat(const TopoDS_Face& face, const std::vector<std::string>& names, const FaceOwners& owners) {
        if (holeOf(names) >= 0) {
            return; // its callout says how deep
        }
        const std::optional<gp_Pln> plane = kernel::planeOfFace(face);
        if (!plane) {
            return;
        }
        const gp_Dir n = plane->Axis().Direction();
        if (const int k = axisAlong(n); k >= 0) {
            const double at = coordinates(plane->Location())[k];
            Places& places = m_out.places[k];
            const int place = places.add(at, m_out.tolerance);
            places.flat[place] = true;
            for (const auto& [index, key] : m_shells) {
                if (carries(names, key + "Wall(")) { // as thick as the note says, from the other side
                    const double out = coordinates(n)[k] > 0.0 ? -1.0 : 1.0;
                    m_walls.push_back({k, place, at + out * m_part.features[index].shell.thickness});
                }
            }
            return;
        }
        const std::array<double, 3> d = coordinates(n);
        Slope slope;
        slope.face = face;
        slope.m = -1;
        for (int k = 0; k < 3; ++k) {
            if (std::abs(d[k]) < 1e-9) {
                slope.m = k;
            }
        }
        if (slope.m < 0) {
            m_out.freeForm = true;
            return;
        }
        // Its two ends across, seen along m.
        const int u = (slope.m + 1) % 3, v = (slope.m + 2) % 3;
        double lo = 1e300, hi = -1e300;
        for (TopExp_Explorer ex(face, TopAbs_VERTEX); ex.More(); ex.Next()) {
            const std::array<double, 3> p = coordinates(BRep_Tool::Pnt(TopoDS::Vertex(ex.Current())));
            const double t = -p[u] * d[v] + p[v] * d[u];
            if (t < lo) {
                lo = t;
                slope.ends[0] = p;
            }
            if (t > hi) {
                hi = t;
                slope.ends[1] = p;
            }
        }
        if (hi <= lo) {
            return;
        }
        finish(slope, u, v);
        // Nearly square faces of a part with draft: the draft note says their angle, and one end says
        // where they are: the outermost, which is the edge at the widest place.
        const double tilt = std::min(slope.angle, 0.5 * kPi - slope.angle);
        if (!m_drafts.empty() && tilt < 15.0 * kPi / 180.0) {
            for (const int index : m_drafts) {
                const doc::Feature& f = m_part.features[index];
                const double angle = (f.type == doc::FeatureType::Draft ? f.draft.angle : std::abs(f.extrude.draft)) * kPi / 180.0;
                slope.drafted = slope.drafted || std::abs(angle - tilt) < 1e-4;
            }
        }
        const bool wall = std::any_of(m_shells.begin(), m_shells.end(),
                                      [&names](const auto& shell) { return carries(names, shell.second + "Wall("); });
        if (slope.drafted) {
            if (!wall) {
                const int k = std::abs(d[u]) > std::abs(d[v]) ? u : v; // the axis it is nearly square to
                const double out = d[k] > 0.0 ? 1.0 : -1.0;
                const double at = out * slope.ends[0][k] > out * slope.ends[1][k] ? slope.ends[0][k] : slope.ends[1][k];
                Places& places = m_out.places[k];
                places.flat[places.add(at, m_out.tolerance)] = true;
            }
            return;
        }
        slope.corner = takesCornerOff(face, n, slope.m, owners);
        if (!slope.corner && hi - lo <= 0.25 * m_out.size) {
            m_out.freeForm = true; // teeth, facets: their sketch says what they are
            return;
        }
        m_out.slopes.push_back(std::move(slope));
    }

    void finish(Slope& slope, int u, int v) {
        const double du = std::abs(slope.ends[1][u] - slope.ends[0][u]), dv = std::abs(slope.ends[1][v] - slope.ends[0][v]);
        slope.along = du;
        slope.angle = std::atan2(dv, du);
    }

    void cone(const TopoDS_Face& face, const BRepAdaptor_Surface& s, const std::vector<std::string>& names) {
        if (holeOf(names) >= 0 || isSwept(names)) {
            return;
        }
        const gp_Cone c = s.Cone();
        Slope slope;
        slope.cone = true;
        slope.face = face;
        slope.m = axisAlong(c.Axis().Direction());
        if (slope.m < 0) {
            m_out.freeForm = true;
            return;
        }
        const double v0 = s.FirstVParameter(), v1 = s.LastVParameter();
        slope.along = std::abs(v1 - v0) * std::cos(c.SemiAngle());
        slope.angle = std::abs(c.SemiAngle());
        const double tilt = slope.angle;
        for (const int index : m_drafts) {
            const doc::Feature& f = m_part.features[index];
            const double angle = (f.type == doc::FeatureType::Draft ? f.draft.angle : std::abs(f.extrude.draft)) * kPi / 180.0;
            slope.drafted = slope.drafted || std::abs(angle - tilt) < 1e-4;
        }
        if (slope.drafted) {
            return;
        }
        const double at = coordinates(c.Location())[slope.m], sign = coordinates(c.Axis().Direction())[slope.m];
        slope.ends[0] = slope.ends[1] = coordinates(c.Location());
        slope.ends[0][slope.m] = at + sign * v0 * std::cos(c.SemiAngle());
        slope.ends[1][slope.m] = at + sign * v1 * std::cos(c.SemiAngle());
        m_out.slopes.push_back(std::move(slope));
    }

    void cylinder(const TopoDS_Face& face, const BRepAdaptor_Surface& s, const std::vector<std::string>& names,
                  const FaceOwners& owners) {
        Round r;
        r.axis = s.Cylinder().Axis();
        r.radius = s.Cylinder().Radius();
        r.k = axisAlong(r.axis.Direction());
        r.at = coordinates(r.axis.Location());
        r.sweep = std::abs(s.LastUParameter() - s.FirstUParameter());
        r.hole = (face.Orientation() == TopAbs_REVERSED) == s.Cylinder().Direct();
        r.feature = holeOf(names);
        if (r.k >= 0 && r.feature < 0) {
            const double along = coordinates(r.axis.Direction())[r.k] > 0.0 ? 1.0 : -1.0;
            const double middle = r.at[r.k] + along * 0.5 * (s.FirstVParameter() + s.LastVParameter());
            for (const doc::BuiltThread* t : m_threads) {
                const double t0 = coordinates(t->axis.Location())[r.k];
                const double t1 = t0 + coordinates(t->axis.Direction())[r.k] * t->length;
                if (t->external == r.hole || !sameLine(t->axis, r.axis, 1e-7, 10.0 * m_out.tolerance) ||
                    middle < std::min(t0, t1) || middle > std::max(t0, t1)) {
                    continue;
                }
                const double between = 0.25 * (t->diameter + t->minor);
                if (t->external ? r.radius < between : r.radius > between) {
                    return; // the bottom of the thread: its callout says it
                }
                r.threaded = true;
            }
        }
        r.swept = isSwept(names);
        r.lead = std::ranges::any_of(names, [&](const std::string& name) { return m_leads.contains(name); });
        r.faces = {face};
        r.original = names.empty() ? std::string() : names.front();
        for (bool again = true; again;) { // a pattern of a pattern has more than one
            again = false;
            for (const std::string& key : m_patterns) {
                const size_t end = r.original.find('/', key.size());
                if (r.original.compare(0, key.size(), key) == 0 && end != std::string::npos) {
                    r.copy += r.original.substr(0, end + 1);
                    r.original.erase(0, end + 1);
                    again = true;
                }
            }
        }
        if (r.k >= 0) {
            const double along = coordinates(r.axis.Direction())[r.k] > 0.0 ? 1.0 : -1.0;
            const double a = r.at[r.k] + along * s.FirstVParameter(), b = r.at[r.k] + along * s.LastVParameter();
            r.from = std::min(a, b);
            r.to = std::max(a, b);
        }
        // Its neighbours along the straight edges.
        bool others = false;
        for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
            const TopoDS_Edge edge = TopoDS::Edge(ex.Current());
            if (BRep_Tool::Degenerated(edge) || BRep_Tool::IsClosed(edge, face) || BRepAdaptor_Curve(edge).GetType() != GeomAbs_Line) {
                continue;
            }
            const int at = owners.FindIndex(edge);
            if (at <= 0) {
                continue;
            }
            for (const TopoDS_Shape& owner : owners(at)) {
                const TopoDS_Face other = TopoDS::Face(owner);
                if (other.IsSame(face) || !smoothAt(edge, face, other)) {
                    continue;
                }
                ++r.tangents;
                const std::optional<gp_Pln> plane = kernel::planeOfFace(other);
                const int k = plane ? axisAlong(plane->Axis().Direction()) : -1;
                if (k >= 0) {
                    r.beside[k] = coordinates(plane->Location())[k];
                } else {
                    const BRepAdaptor_Surface o(other);
                    // The other half of the same cylinder is no neighbour.
                    if (o.GetType() == GeomAbs_Cylinder && std::abs(o.Cylinder().Radius() - r.radius) < m_out.tolerance &&
                        sameLine(o.Cylinder().Axis(), r.axis, 1e-9, m_out.tolerance)) {
                        --r.tangents;
                    } else {
                        others = true;
                    }
                }
            }
        }
        const bool fromFillet =
            std::any_of(m_fillets.begin(), m_fillets.end(), [&names](const auto& f) { return carries(names, f.second); });
        r.blend = fromFillet || (r.tangents >= 2 && r.sweep < kPi - 1e-4) || (r.tangents >= 2 && others);
        m_out.rounds.push_back(std::move(r));
    }

    // The halves and pieces of one cylinder together.
    void mergeRounds() {
        std::vector<Round> merged;
        for (Round& r : m_out.rounds) {
            Round* same = nullptr;
            for (Round& m : merged) {
                if (m.k != r.k || m.hole != r.hole || std::abs(m.radius - r.radius) > m_out.tolerance || m.swept != r.swept ||
                    m.feature != r.feature || !sameLine(m.axis, r.axis, 1e-9, m_out.tolerance)) {
                    continue;
                }
                const bool thread = m.k >= 0 && (m.threaded || r.threaded);
                const bool beside = m.k < 0 || (r.from < m.to - m_out.tolerance && m.from < r.to - m_out.tolerance);
                if (thread || (beside && m.sweep + r.sweep < 2.0 * kPi + 1e-4)) {
                    same = &m;
                    break;
                }
            }
            if (!same) {
                merged.push_back(std::move(r));
                continue;
            }
            same->threaded = same->threaded || r.threaded;
            same->sweep = same->threaded ? 2.0 * kPi : same->sweep + r.sweep;
            same->from = std::min(same->from, r.from);
            same->to = std::max(same->to, r.to);
            same->tangents += r.tangents;
            for (int k = 0; k < 3; ++k) {
                same->beside[k] = same->beside[k] ? same->beside[k] : r.beside[k];
            }
            same->blend = same->blend && r.blend;
            same->faces.insert(same->faces.end(), r.faces.begin(), r.faces.end());
        }
        for (Round& r : merged) {
            if (r.full()) {
                r.blend = false;
            }
        }
        m_out.rounds = std::move(merged);
    }

    // The places of the sketches that sweeps and lofts are made from. A sketch that is fully defined
    // has dimensions that say all of it already.
    void sweptSketches() {
        for (const doc::Feature& f : m_part.features) {
            if (f.suppressed || (f.type != doc::FeatureType::Sweep && f.type != doc::FeatureType::Loft)) {
                continue;
            }
            for (const QUuid& id : f.sketchesUsed()) {
                const doc::SketchFeature* s = m_part.sketch(id);
                if (!s) {
                    continue;
                }
                const auto lift = [s](P2 p) {
                    return coordinates(gp_Pnt(s->plane.Location().XYZ() + s->plane.XDirection().XYZ() * p.x + s->plane.YDirection().XYZ() * p.y));
                };
                const int normal = axisAlong(s->plane.Direction());
                if (normal >= 0) {
                    m_out.places[normal].add(coordinates(s->plane.Location())[normal], m_out.tolerance);
                }
                const auto add = [&](sketch::Id point) {
                    const std::array<double, 3> at = lift(sketch::pointOf(s->sketch, point));
                    m_out.sketched.push_back({id, point, at});
                    return at;
                };
                if (s->status == sketch::SketchStatus::FullyDefined || normal < 0) {
                    continue;
                }
                for (const sketch::Curve& c : s->sketch.curves()) {
                    if (c.construction) {
                        continue;
                    }
                    std::vector<std::array<double, 3>> points;
                    for (const sketch::Id p : {c.center, c.p1, c.p2}) {
                        if (p != 0) {
                            points.push_back(add(p));
                        }
                    }
                    for (const auto& p : points) {
                        for (int k = 0; k < 3; ++k) {
                            Places& places = m_out.places[k];
                            const int place = places.add(p[k], m_out.tolerance);
                            places.sketched[place] = true;
                            // An arc's ends straight beside its centre: its radius says how far.
                            if (c.center != 0 && std::abs(std::abs(p[k] - points[0][k]) - sketch::radiusOf(s->sketch, c)) <= m_out.tolerance) {
                                places.join(place, places.find(points[0][k], m_out.tolerance));
                            }
                        }
                    }
                }
            }
        }
    }

    void placeRounds() {
        for (const Round& r : m_out.rounds) {
            if (r.k < 0) {
                m_out.freeForm = m_out.freeForm || !r.swept;
                continue;
            }
            if (r.swept || r.lead) {
                continue;
            }
            for (int k = 0; k < 3; ++k) {
                if (k == r.k) {
                    continue;
                }
                Places& places = m_out.places[k];
                if (r.blend) {
                    continue;
                }
                const int place = places.add(r.at[k], m_out.tolerance);
                places.round[place] = true;
                if (r.beside[k]) { // its radius says how far that is
                    if (const int flat = places.find(*r.beside[k], m_out.tolerance); flat >= 0) {
                        places.join(place, flat);
                        places.beside[flat] = true;
                    }
                    // A slot's other side is as far the other way.
                    if (const int other = places.find(2.0 * r.at[k] - *r.beside[k], m_out.tolerance);
                        other >= 0 && r.sweep > kPi - 1e-4 && r.tangents >= 2) {
                        places.join(place, other);
                        places.beside[other] = true;
                    }
                }
            }
        }
        for (const Slope& s : m_out.slopes) {
            if (s.cone) {
                for (const auto& end : s.ends) {
                    m_out.places[s.m].add(end[s.m], m_out.tolerance);
                }
                continue;
            }
            for (int k = 0; k < 3; ++k) {
                if (k != s.m) {
                    for (const auto& end : s.ends) {
                        m_out.places[k].add(end[k], m_out.tolerance);
                    }
                }
            }
        }
        for (const Wall& w : m_walls) {
            if (const int other = m_out.places[w.axis].find(w.outside, m_out.tolerance); other >= 0) {
                m_out.places[w.axis].join(w.place, other);
            }
        }
    }

    void notes() {
        const auto name = [this](int index, const char* value) {
            return m_part.features[index].name + QLatin1Char('.') + QLatin1String(value);
        };
        for (const auto& [index, faces] : m_filletFaces) {
            m_out.notes.push_back({name(index, "Radius"), NoteNeed::Kind::Fillet, m_part.features[index].fillet.radius, faces});
        }
        for (const auto& [index, key] : m_shells) {
            m_out.notes.push_back({name(index, "Thickness"), NoteNeed::Kind::Wall, m_part.features[index].shell.thickness, 1});
        }
        for (const int index : m_drafts) {
            const doc::Feature& f = m_part.features[index];
            const bool draft = f.type == doc::FeatureType::Draft;
            m_out.notes.push_back({name(index, draft ? "Angle" : "Draft"), NoteNeed::Kind::Draft,
                                   std::abs(draft ? f.draft.angle : f.extrude.draft) * kPi / 180.0, 1});
        }
    }

    struct Wall {
        int axis, place;
        double outside;
    };

    const doc::PartModel& m_part;
    PartStudy& m_out;
    std::vector<std::pair<int, std::string>> m_holes, m_fillets, m_shells;
    std::vector<std::string> m_swept, m_patterns, m_slots; // the last: of circuit boards, for leads
    std::set<std::string> m_leads;                         // likewise, round holes by the names of their faces
    std::vector<int> m_drafts;
    std::vector<const doc::BuiltThread*> m_threads; // the ones in the shape
    std::map<int, int> m_filletFaces;
    std::vector<Wall> m_walls;
};

} // namespace

PartStudy PartStudy::of(const doc::PartModel& part) {
    PartStudy out;
    out.part = &part;
    try {
        Surveyor(part, out).run();
    } catch (const Standard_Failure&) {
        out.freeForm = true;
    }
    return out;
}

int PartStudy::roundAt(int k, const std::array<double, 3>& at, double radius) const {
    for (size_t i = 0; i < rounds.size(); ++i) {
        const Round& r = rounds[i];
        if (r.k != k || std::abs(r.radius - radius) > tolerance) {
            continue;
        }
        bool same = true;
        for (int j = 0; j < 3; ++j) {
            same = same && (j == k || std::abs(r.at[j] - at[j]) <= tolerance);
        }
        if (same) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

// --- Groups ------------------------------------------------------------------------------------------------

std::vector<RoundGroup> groupsOf(const PartStudy& study) {
    std::vector<RoundGroup> groups;
    // One pin seen on both sides of a plate it goes through, unlike two steps of a shaft with a collar or a
    // neck between them: nothing round about its axis is between the two.
    const auto runsOn = [&study](const Round& a, const Round& b) {
        const double from = std::min(a.to, b.to), to = std::max(a.from, b.from);
        return std::none_of(study.rounds.begin(), study.rounds.end(), [&](const Round& r) {
            return !r.hole && r.full() && r.k == a.k && r.from < to - study.tolerance && r.to > from + study.tolerance &&
                   sameLine(r.axis, a.axis, 1e-9, study.tolerance);
        });
    };
    for (size_t i = 0; i < study.rounds.size(); ++i) {
        const Round& r = study.rounds[i];
        if (r.k < 0 || r.swept || r.lead) {
            continue;
        }
        RoundGroup* group = nullptr;
        for (RoundGroup& g : groups) {
            const bool sameFeature = g.feature == r.feature && g.k == r.k && g.feature >= 0;
            const bool sameSize = g.feature < 0 && r.feature < 0 && g.k == r.k && g.hole == r.hole && g.full == r.full() &&
                                  g.blend == r.blend && std::abs(g.radius - r.radius) <= study.tolerance;
            if (sameFeature || sameSize) {
                group = &g;
                break;
            }
        }
        if (!group) {
            groups.push_back({{}, r.radius, r.k, r.hole, r.full(), r.blend, r.feature, 0});
            group = &groups.back();
        }
        // Counted once: the pieces of one drilled hole or pin, along one axis; shoulders of a shaft each.
        const bool counted = std::any_of(group->rounds.begin(), group->rounds.end(), [&](int j) {
            const Round& o = study.rounds[j];
            return sameLine(o.axis, r.axis, 1e-9, study.tolerance) && (r.hole || group->feature >= 0 || runsOn(o, r));
        });
        group->count += counted ? 0 : 1;
        group->radius = std::max(group->radius, r.radius); // a hole feature: its widest part
        group->rounds.push_back(static_cast<int>(i));
    }
    return groups;
}

std::vector<BoltCircle> boltCirclesOf(const PartStudy& study, const std::vector<RoundGroup>& groups) {
    std::vector<BoltCircle> out;
    for (size_t g = 0; g < groups.size(); ++g) {
        const RoundGroup& group = groups[g];
        if (!group.full || group.count < 3 || !(group.hole || group.feature >= 0)) {
            continue;
        }
        const int u = (group.k + 1) % 3, v = (group.k + 2) % 3;
        std::vector<P2> holes;
        for (const int i : group.rounds) {
            const P2 p{study.rounds[i].at[u], study.rounds[i].at[v]};
            if (std::none_of(holes.begin(), holes.end(), [&](P2 q) { return sketch::length(p - q) <= study.tolerance; })) {
                holes.push_back(p);
            }
        }
        P2 middle;
        for (const P2 p : holes) {
            middle = middle + p * (1.0 / static_cast<double>(holes.size()));
        }
        const double radius = sketch::length(holes.front() - middle);
        std::vector<double> angles;
        bool even = radius > study.tolerance;
        for (const P2 p : holes) {
            even = even && std::abs(sketch::length(p - middle) - radius) < 10.0 * study.tolerance;
            angles.push_back(std::atan2(p.y - middle.y, p.x - middle.x));
        }
        std::sort(angles.begin(), angles.end());
        const double step = 2.0 * kPi / static_cast<double>(angles.size());
        for (size_t i = 1; i < angles.size(); ++i) {
            even = even && std::abs(angles[i] - angles[i - 1] - step) < 1e-5;
        }
        if (!even) {
            continue;
        }
        for (size_t i = 0; i < study.rounds.size(); ++i) {
            const Round& r = study.rounds[i];
            if (r.k == group.k && r.full() && !r.swept && std::abs(r.at[u] - middle.x) < 10.0 * study.tolerance &&
                std::abs(r.at[v] - middle.y) < 10.0 * study.tolerance) {
                out.push_back({static_cast<int>(g), static_cast<int>(i), radius});
                break;
            }
        }
    }
    return out;
}

QStringList fieldsOn(const Sheet& sheet) {
    static const QRegularExpression field(QStringLiteral(R"(\{([^{}]+\.[^{}]+)\})"));
    QStringList out;
    for (const Annotation& n : sheet.annotations) {
        for (QRegularExpressionMatchIterator it = field.globalMatch(n.text); it.hasNext();) {
            out << it.next().captured(1);
        }
    }
    return out;
}

} // namespace bl::drawing
