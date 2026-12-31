#include "drawing/AutoDimension.h"
#include "drawing/HoleTable.h"

#include "doc/Rebuild.h"
#include "drawing/Arrange.h"
#include "drawing/PartStudy.h"

#include <BRepAdaptor_Surface.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Cylinder.hxx>

#include <QObject>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>
#include <string>
#include <tuple>

namespace bl::drawing {
namespace {

constexpr double kPi = std::numbers::pi;

using Point3 = std::array<double, 3>;

// A drawn thing a dimension can start from to reach a place along the sheet's X (0) or Y (1).
struct Handle2 {
    int place = -1;
    double lo = 0.0, hi = 0.0; // how far it reaches across, in the view
    double cost = 0.0;         // hidden lines and the like are a last resort
    int line = -1;             // a line of the projection ...
    Anchor::At at = Anchor::At::Whole;
    int across = -1;           // ... or a round face seen from the side (index into Seen::across) ...
    int sketched = -1;         // ... or a point of a sketch (index into PartStudy::sketched)
};

// A round face seen from the side.
struct Across {
    int round = -1;
    int body = -1;
    TopoDS_Face face;
    bool visible = false;
    Curve2 axis; // in the view
};

// What can be held on to in one view.
struct Seen {
    SquareView square;
    std::vector<Handle2> handles[2];
    std::vector<Across> across;
};

double part3(const Point3& p, int k) { return p[static_cast<size_t>(k)]; }

// The model coordinates a point of the view stands for (along the line of sight: 0).
Point3 modelPoint(const SquareView& s, P2 p) {
    Point3 out{};
    out[s.axis[0]] = s.sign[0] * p.x;
    out[s.axis[1]] = s.sign[1] * p.y;
    return out;
}

P2 viewPoint(const SquareView& s, const Point3& p) { return {s.sign[0] * part3(p, s.axis[0]), s.sign[1] * part3(p, s.axis[1])}; }

// A dimension a sketch was drawn with, as an annotation held by the sketch.
std::optional<Annotation> fromConstraint(const View& view, const doc::SketchFeature& s, const sketch::Constraint& c) {
    if (!sketch::isDimension(c.type) || c.refs.empty() || std::abs(s.plane.Direction().Dot(view.axes.normal)) < 1.0 - 1e-9) {
        return std::nullopt;
    }
    if (c.type == sketch::ConstraintType::Distance && c.refs.size() == 2 && !s.sketch.point(c.refs[0]) &&
        s.sketch.curve(c.refs[1]) && sketch::isRound(*s.sketch.curve(c.refs[1]))) {
        return std::nullopt; // the gap between two circles: their diameters say it
    }
    Annotation n;
    n.type = AnnotationType::Dimension;
    n.view = view.id;
    const auto anchor = [&s](sketch::Id id) {
        Anchor a;
        a.kind = s.sketch.point(id) ? Anchor::Kind::SketchPoint : Anchor::Kind::SketchCurve;
        a.sketch = s.id;
        a.entity = id;
        return a;
    };
    n.anchors[0] = anchor(c.refs[0]);
    if (c.refs.size() > 1) {
        n.anchors[1] = anchor(c.refs[1]);
    }
    // The sketch's X may run along the view's Y.
    const bool turned = std::abs(view.axes.project(s.plane.XDirection()).x) < 1e-9;
    const bool level = turned || std::abs(view.axes.project(s.plane.XDirection()).y) < 1e-9;
    switch (c.type) {
    case sketch::ConstraintType::HorizontalDistance:
    case sketch::ConstraintType::VerticalDistance:
        if (!level) {
            return std::nullopt;
        }
        n.dimension = (c.type == sketch::ConstraintType::HorizontalDistance) != turned ? DimensionType::Horizontal
                                                                                      : DimensionType::Vertical;
        break;
    case sketch::ConstraintType::Distance: n.dimension = DimensionType::Aligned; break;
    case sketch::ConstraintType::Angle: n.dimension = DimensionType::Angle; break;
    case sketch::ConstraintType::Radius: n.dimension = DimensionType::Radius; break;
    case sketch::ConstraintType::Diameter: n.dimension = DimensionType::Diameter; break;
    default: return std::nullopt;
    }
    return n;
}

bool sameDimension(const Annotation& a, const Annotation& b) {
    return a.type == b.type && a.dimension == b.dimension && a.anchors == b.anchors;
}

class Dimensioner {
public:
    Dimensioner(DrawingModel& model, Sheet& sheet) : m_model(model), m_sheet(sheet) {
        for (const View& v : sheet.views) {
            if (v.part && v.projection && !v.assembly) {
                m_part = v.part;
                break;
            }
        }
        if (!m_part) {
            return;
        }
        for (const doc::Body& b : m_part->bodies) { // as views have them
            if (b.visible && !b.shape.IsNull()) {
                m_fitted.push_back(m_part->isFitted(b));
            }
        }
        m_study = PartStudy::of(*m_part);
        m_groups = groupsOf(m_study);
        m_circles = boltCirclesOf(m_study, m_groups);
        for (const View& v : sheet.views) {
            if (v.part == m_part && v.projection && v.kind != ViewKind::Detail) {
                if (const std::optional<SquareView> s = squareView(v)) {
                    m_seen.push_back({*s, {}, {}});
                }
            }
        }
        for (size_t i = 0; i < m_part->features.size(); ++i) {
            const doc::Feature& f = m_part->features[i];
            const auto cut = std::ranges::count_if(m_part->threads, [&f](const doc::BuiltThread& t) {
                return t.feature == f.id && !t.cosmetic;
            });
            if (!f.suppressed && f.type == doc::FeatureType::Thread && cut > 0) {
                m_threads.push_back({static_cast<int>(i), static_cast<int>(cut), false});
            }
        }
        m_groupDone.assign(m_groups.size(), false);
        m_slopeDone.assign(m_study.slopes.size(), false);
        for (const doc::Feature& f : m_part->features) {
            if (!f.suppressed && (f.type == doc::FeatureType::Sweep || f.type == doc::FeatureType::Loft)) {
                for (const QUuid& id : f.sketchesUsed()) {
                    m_sweptSketches.push_back(id);
                }
            }
        }
        readGiven();
    }

    DimensionCheck check() const {
        DimensionCheck out;
        if (!m_part) {
            return out;
        }
        static const char* axes[3] = {"X", "Y", "Z"};
        for (int k = 0; k < 3; ++k) {
            const Places& places = m_study.places[k];
            const std::vector<int> order = places.sorted();
            std::set<int> roots;
            for (const int i : order) {
                if (roots.insert(places.root(i)).second && roots.size() > 1) {
                    out.missing << QObject::tr("Where along %1: %2")
                                       .arg(QLatin1String(axes[k]), lengthText(places.at(i), m_model));
                }
            }
            out.needed += std::max(0, static_cast<int>(order.size()) - 1);
        }
        for (size_t i = 0; i < m_groups.size(); ++i) {
            ++out.needed;
            if (!m_groupDone[i]) {
                const RoundGroup& g = m_groups[i];
                out.missing << (g.full ? QObject::tr("Diameter %1") : QObject::tr("Radius %1"))
                                   .arg(lengthText(g.full ? 2.0 * g.radius : g.radius, m_model));
            }
        }
        for (size_t i = 0; i < m_study.slopes.size(); ++i) {
            ++out.needed;
            if (!m_slopeDone[i]) {
                out.missing << QObject::tr("Slope of %1").arg(angleText(m_study.slopes[i].angle, m_model));
            }
        }
        for (const ThreadNeed& t : m_threads) {
            ++out.needed;
            if (!t.done) {
                out.missing << QObject::tr("Thread %1").arg(m_part->features[t.feature].name);
            }
        }
        for (const NoteNeed& n : m_study.notes) {
            if (n.kind != NoteNeed::Kind::Fillet) {
                ++out.needed;
                if (!noted(n)) {
                    out.missing << n.field;
                }
            }
        }
        for (const Annotation& n : sketchNeeds()) {
            ++out.needed;
            if (!exists(n)) {
                out.missing << QObject::tr("A dimension of a swept or lofted sketch");
            }
        }
        return out;
    }

    std::vector<QUuid> run(const AutoDimensionOptions& options) {
        if (!m_part || m_seen.empty()) {
            return {};
        }
        for (Seen& s : m_seen) {
            findHandles(s);
        }
        if (options.dimensions) {
            if (options.notes) {
                addNotes();
            }
            sizes();
            const size_t given = m_sheet.annotations.size();
            for (Annotation& n : sketchNeeds()) {
                if (!exists(n)) {
                    add(std::move(n));
                }
            }
            if (m_sheet.annotations.size() > given) {
                resolveAnnotations(m_model, m_sheet);
                for (size_t i = given; i < m_sheet.annotations.size(); ++i) {
                    take(m_sheet.annotations[i]);
                }
            }
            positions();
        }
        if (options.centres) {
            for (const Seen& s : m_seen) {
                centres(s);
            }
        }
        resolveAnnotations(m_model, m_sheet);
        dropWrong();
        return m_added;
    }

    std::vector<QUuid> centresOnly(const QUuid& view) {
        for (Seen& s : m_seen) {
            if (s.square.view->id == view) {
                findHandles(s);
                centres(s);
            }
        }
        resolveAnnotations(m_model, m_sheet);
        return m_added;
    }

private:
    // --- What the sheet already says ------------------------------------------------------------------------

    double tolerance() const { return m_study.tolerance; }

    const Seen* seenOf(const QUuid& view) const {
        for (const Seen& s : m_seen) {
            if (s.square.view->id == view) {
                return &s;
            }
        }
        return nullptr;
    }

    // The round face a resolved anchor is (an edge of); -1: none.
    int roundOf(const SquareView& s, const AnchorGeometry& g) const {
        if (!g.round) {
            return -1;
        }
        const Point3 at = modelPoint(s, g.center);
        if (!g.across) {
            return m_study.roundAt(s.axis[2], at, g.radius);
        }
        const int along = std::abs(g.axis.x) > std::abs(g.axis.y) ? 0 : 1;
        const int k = s.axis[along], j = s.axis[1 - along];
        for (size_t i = 0; i < m_study.rounds.size(); ++i) {
            const Round& r = m_study.rounds[i];
            if (r.k == k && std::abs(r.radius - g.radius) <= tolerance() && std::abs(r.at[j] - at[j]) <= tolerance()) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    int groupOf(int round) const {
        for (size_t i = 0; i < m_groups.size(); ++i) {
            if (std::find(m_groups[i].rounds.begin(), m_groups[i].rounds.end(), round) != m_groups[i].rounds.end()) {
                return static_cast<int>(i);
            }
        }
        return -1;
    }

    void coverSlopes(const Slope& like) {
        for (size_t i = 0; i < m_study.slopes.size(); ++i) {
            const Slope& s = m_study.slopes[i];
            if (s.cone != like.cone || s.m != like.m || std::abs(s.angle - like.angle) > 1e-5 ||
                std::abs(s.along - like.along) > tolerance()) {
                continue;
            }
            m_slopeDone[i] = true;
            for (int k = 0; k < 3; ++k) {
                if (s.cone == (k == s.m)) { // cones: along the axis; flat ones: both ways across it
                    joinAt(k, s.ends[0][k], s.ends[1][k]);
                }
            }
        }
    }

    void joinAt(int k, double a, double b) {
        Places& places = m_study.places[k];
        const int i = places.find(a, tolerance()), j = places.find(b, tolerance());
        if (i >= 0 && j >= 0) {
            places.join(i, j);
        }
    }

    void coverCircle(const BoltCircle& c) {
        const RoundGroup& g = m_groups[c.group];
        for (int k = 0; k < 3; ++k) {
            if (k != g.k) {
                for (const int i : g.rounds) {
                    joinAt(k, m_study.rounds[c.center].at[k], m_study.rounds[i].at[k]);
                }
            }
        }
    }

    // Takes over what one annotation says.
    void take(const Annotation& n) {
        if (n.state == AnnotationState::Dangling) {
            return;
        }
        const Seen* seen = seenOf(n.view);
        if (seen && n.holes && n.holeList) {
            // Each hole's place both ways from the corner, and its size.
            const SquareView& s = seen->square;
            const Point3 zero = modelPoint(s, n.holeList->zero);
            for (const int i : n.holeList->rounds) {
                const Round& r = m_study.rounds[static_cast<size_t>(i)];
                for (const int d : {0, 1}) {
                    joinAt(s.axis[d], zero[static_cast<size_t>(s.axis[d])], r.at[static_cast<size_t>(s.axis[d])]);
                }
                if (const int g = groupOf(i); g >= 0) {
                    m_groupDone[static_cast<size_t>(g)] = true;
                }
            }
            return;
        }
        if (!seen || !n.geometry[0] || !n.geometry[0]->found()) {
            return;
        }
        const SquareView& s = seen->square;
        const AnchorGeometry& a = *n.geometry[0];
        if (n.type == AnnotationType::HoleCallout) {
            const doc::Feature* thread = threadOf(*s.view, n.anchors[0]);
            if (thread && !holeOf(*s.view, n.anchors[0])) {
                for (ThreadNeed& t : m_threads) {
                    t.done = t.done || &m_part->features[t.feature] == thread;
                }
                return;
            }
            const doc::Feature* hole = holeOf(*s.view, n.anchors[0]);
            const int index = hole ? static_cast<int>(hole - m_part->features.data()) : -1;
            const int round = roundOf(s, a);
            for (size_t i = 0; i < m_groups.size(); ++i) {
                if ((index >= 0 && m_groups[i].feature == index) || (round >= 0 && groupOf(round) == static_cast<int>(i))) {
                    m_groupDone[i] = true;
                }
            }
            return;
        }
        if (n.type != AnnotationType::Dimension) {
            return;
        }
        switch (n.dimension) {
        case DimensionType::Radius:
        case DimensionType::Diameter: {
            const int round = roundOf(s, a);
            if (n.geometry[1]) { // a bolt circle
                const int hole = roundOf(s, *n.geometry[1]);
                for (const BoltCircle& c : m_circles) {
                    if (hole >= 0 && groupOf(hole) == c.group) {
                        coverCircle(c);
                    }
                }
            } else if (const int g = groupOf(round); g >= 0) {
                m_groupDone[g] = true;
            } else {
                for (size_t i = 0; i < m_groups.size(); ++i) { // a fillet's edge and the like
                    if (m_groups[i].blend && std::abs(m_groups[i].radius - a.radius) <= tolerance()) {
                        m_groupDone[i] = true;
                    }
                }
            }
            return;
        }
        case DimensionType::Chamfer: {
            if (!a.curve) {
                return;
            }
            for (const Slope& slope : m_study.slopes) {
                const P2 p = viewPoint(s, slope.ends[0]), q = viewPoint(s, slope.ends[1]);
                const bool here = slope.cone ? slope.m != s.axis[2] && onCone(slope, s, *a.curve)
                                             : slope.m == s.axis[2] && sameEnds(*a.curve, p, q);
                if (here) {
                    coverSlopes(Slope(slope));
                    return;
                }
            }
            return;
        }
        case DimensionType::Angle:
            for (size_t i = 0; i < m_study.slopes.size(); ++i) {
                const Slope& slope = m_study.slopes[i];
                const P2 p = viewPoint(s, slope.ends[0]), q = viewPoint(s, slope.ends[1]);
                if (slope.cone || slope.m != s.axis[2] ||
                    !((a.curve && sameEnds(*a.curve, p, q)) ||
                      (n.geometry[1] && n.geometry[1]->curve && sameEnds(*n.geometry[1]->curve, p, q)))) {
                    continue;
                }
                for (size_t j = 0; j < m_study.slopes.size(); ++j) { // its likes lean as much
                    const Slope& o = m_study.slopes[j];
                    if (!o.cone && o.m == slope.m && std::abs(o.angle - slope.angle) < 1e-5) {
                        m_slopeDone[j] = true;
                        const int u = (o.m + 1) % 3, v = (o.m + 2) % 3;
                        const int k = std::abs(o.ends[1][u] - o.ends[0][u]) < std::abs(o.ends[1][v] - o.ends[0][v]) ? u : v;
                        joinAt(k, o.ends[0][k], o.ends[1][k]);
                    }
                }
            }
            return;
        default: break;
        }
        const P2 text = originOf(m_sheet, n) + n.place;
        const std::optional<DimensionLine> line = lineOf(m_model, m_sheet, n, text);
        if (!line) {
            return;
        }
        const int d = std::abs(line->along.x) > 1.0 - 1e-9 ? 0 : std::abs(line->along.y) > 1.0 - 1e-9 ? 1 : -1;
        if (d < 0) {
            return;
        }
        const Point3 p = modelPoint(s, s.view->fromSheet(line->a)), q = modelPoint(s, s.view->fromSheet(line->b));
        const int k = s.axis[d];
        for (int i = 0; i < std::max(1, n.count); ++i) { // "4× 20": the same step again
            const double step = q[k] - p[k];
            joinAt(k, p[k] + i * step, q[k] + i * step);
        }
    }

    static bool sameEnds(const Curve2& c, P2 p, P2 q) {
        const double tol = 1e-4 * std::max(1.0, sketch::length(q - p));
        // Cut short by a neighbouring edge it is still the same line.
        return c.type == Curve2::Type::Line && segmentDistance(c.a, p, q) < tol && segmentDistance(c.b, p, q) < tol;
    }

    static bool onCone(const Slope& slope, const SquareView& s, const Curve2& c) {
        const int d = slope.m == s.axis[0] ? 0 : 1;
        const auto along = [&](P2 p) { return s.sign[d] * (d == 0 ? p.x : p.y); };
        const double lo = std::min(slope.ends[0][slope.m], slope.ends[1][slope.m]);
        const double hi = std::max(slope.ends[0][slope.m], slope.ends[1][slope.m]);
        return std::abs(std::min(along(c.a), along(c.b)) - lo) < 1e-4 && std::abs(std::max(along(c.a), along(c.b)) - hi) < 1e-4;
    }

    void readGiven() {
        for (const Annotation& n : m_sheet.annotations) {
            take(n);
        }
        for (const NoteNeed& n : m_study.notes) {
            if (n.kind == NoteNeed::Kind::Fillet && noted(n)) {
                coverFillets(n.value);
            }
        }
        spreadPatterns();
    }

    bool noted(const NoteNeed& n) const { return fieldsOn(m_sheet).contains(n.field); }

    void coverFillets(double radius) {
        for (size_t i = 0; i < m_groups.size(); ++i) {
            if (!m_groups[i].full && std::abs(m_groups[i].radius - radius) <= tolerance()) {
                m_groupDone[i] = true;
            }
        }
    }

    // --- What can be held on to -------------------------------------------------------------------------------

    void findHandles(Seen& seen) {
        const SquareView& s = seen.square;
        const View& view = *s.view;
        const Projection& p = *view.projection;
        const double tol = std::max(tolerance(), 1e-6 * m_study.size);
        const auto handle = [&](int d, double at, double lo, double hi, double cost, int line, Anchor::At where) {
            const int place = m_study.places[s.axis[d]].find(s.sign[d] * at, 10.0 * tol);
            if (place >= 0) {
                seen.handles[d].push_back({place, lo, hi, cost, line, where, -1});
            }
        };
        for (int i = 0; i < static_cast<int>(p.lines.size()); ++i) {
            const ViewLine& l = p.lines[i];
            if (l.edge.IsNull() || l.kind == LineKind::Tangent || (l.hidden() && !view.hiddenLines)) {
                continue;
            }
            if (l.body >= 0 && l.body < std::ssize(m_fitted) && m_fitted[static_cast<std::size_t>(l.body)]) {
                continue; // it only happens to be there
            }
            const double cost = l.hidden() ? 4.0 : 0.0;
            if (l.curve.type == Curve2::Type::Line) {
                const P2 a = l.curve.a, b = l.curve.b;
                if (std::abs(a.x - b.x) < tol) {
                    handle(0, a.x, std::min(a.y, b.y), std::max(a.y, b.y), cost, i, Anchor::At::Whole);
                } else if (std::abs(a.y - b.y) < tol) {
                    handle(1, a.y, std::min(a.x, b.x), std::max(a.x, b.x), cost, i, Anchor::At::Whole);
                } else {
                    for (const auto& [end, where] : {std::pair{a, Anchor::At::Start}, std::pair{b, Anchor::At::End}}) {
                        handle(0, end.x, end.y, end.y, cost + 0.5, i, where);
                        handle(1, end.y, end.x, end.x, cost + 0.5, i, where);
                    }
                }
            } else if (l.curve.type == Curve2::Type::Arc) {
                const int round = m_study.roundAt(s.axis[2], modelPoint(s, l.curve.center), l.curve.radius);
                if (round >= 0 && !m_study.rounds[round].blend && !m_study.rounds[round].lead) {
                    const P2 c = l.curve.center;
                    handle(0, c.x, c.y, c.y, cost, i, Anchor::At::Whole);
                    handle(1, c.y, c.x, c.x, cost, i, Anchor::At::Whole);
                }
            }
        }
        for (int i = 0; i < static_cast<int>(m_study.sketched.size()); ++i) {
            const P2 q = viewPoint(s, m_study.sketched[i].at);
            for (const int d : {0, 1}) {
                const int place = m_study.places[s.axis[d]].find(m_study.sketched[i].at[s.axis[d]], tolerance());
                if (place >= 0) {
                    seen.handles[d].push_back({place, d == 0 ? q.y : q.x, d == 0 ? q.y : q.x, 2.5, -1, Anchor::At::Whole, -1, i});
                }
            }
        }
        // Round faces from the side: seen when one of their outlines is.
        for (int b = 0; b < static_cast<int>(p.bodies.size()); ++b) {
            for (TopExp_Explorer ex(p.bodies[b].shape, TopAbs_FACE); ex.More(); ex.Next()) {
                const TopoDS_Face face = TopoDS::Face(ex.Current());
                const BRepAdaptor_Surface surface(face);
                if (surface.GetType() != GeomAbs_Cylinder) {
                    continue;
                }
                const gp_Cylinder c = surface.Cylinder();
                int round = -1;
                for (size_t i = 0; i < m_study.rounds.size() && round < 0; ++i) {
                    const Round& r = m_study.rounds[i];
                    if ((r.k == s.axis[0] || r.k == s.axis[1]) && !r.blend && !r.lead && std::abs(r.radius - c.Radius()) <= tolerance() &&
                        sameLine(r.axis, c.Axis(), 1e-9, tolerance())) {
                        const double at = part3({c.Location().X(), c.Location().Y(), c.Location().Z()}, r.k) +
                                          part3({c.Axis().Direction().X(), c.Axis().Direction().Y(), c.Axis().Direction().Z()}, r.k) *
                                              0.5 * (surface.FirstVParameter() + surface.LastVParameter());
                        round = at > r.from - tol && at < r.to + tol ? static_cast<int>(i) : -1;
                    }
                }
                if (round < 0 || std::any_of(seen.across.begin(), seen.across.end(), [round](const Across& a) { return a.round == round; })) {
                    continue;
                }
                const Round& r = m_study.rounds[round];
                Across a{round, b, face, false, {}};
                const int d = r.k == s.axis[0] ? 0 : 1; // which way its axis runs on the sheet
                const double middle = s.sign[1 - d] * r.at[s.axis[1 - d]];
                const double from = std::min(s.sign[d] * r.from, s.sign[d] * r.to), to = std::max(s.sign[d] * r.from, s.sign[d] * r.to);
                a.axis = d == 0 ? Curve2::line({from, middle}, {to, middle}) : Curve2::line({middle, from}, {middle, to});
                bool drawn = false;
                for (const ViewLine& l : p.lines) {
                    if (l.curve.type != Curve2::Type::Line || l.kind == LineKind::Tangent) {
                        continue;
                    }
                    const P2 u = l.curve.a, v = l.curve.b;
                    const double off = d == 0 ? u.y : u.x, off2 = d == 0 ? v.y : v.x;
                    const double lo = d == 0 ? std::min(u.x, v.x) : std::min(u.y, v.y);
                    const double hi = d == 0 ? std::max(u.x, v.x) : std::max(u.y, v.y);
                    if (std::abs(off - off2) < tol && std::abs(std::abs(off - middle) - r.radius) < 10.0 * tol && lo < to - tol && hi > from + tol) {
                        drawn = drawn || !l.hidden() || view.hiddenLines;
                        a.visible = a.visible || !l.hidden();
                    }
                }
                if (!drawn) {
                    continue;
                }
                const int place = m_study.places[s.axis[1 - d]].find(r.at[s.axis[1 - d]], 10.0 * tol);
                if (place >= 0 && !r.swept) {
                    seen.handles[1 - d].push_back({place, from, to, a.visible ? 1.0 : 5.0, -1, Anchor::At::Whole,
                                                   static_cast<int>(seen.across.size())});
                }
                seen.across.push_back(std::move(a));
            }
        }
    }

    Anchor anchorOf(const Seen& seen, const Handle2& h) const {
        const View& view = *seen.square.view;
        if (h.across >= 0) {
            const Across& a = seen.across[h.across];
            Anchor out;
            out.kind = Anchor::Kind::Face;
            out.face = kernel::referenceTo(view.projection->bodies[a.body], a.face);
            return out;
        }
        if (h.sketched >= 0) {
            Anchor out;
            out.kind = Anchor::Kind::SketchPoint;
            out.sketch = m_study.sketched[h.sketched].sketch;
            out.entity = m_study.sketched[h.sketched].point;
            return out;
        }
        const ViewLine& l = view.projection->lines[h.line];
        if (h.at == Anchor::At::Whole) {
            return edgeAnchor(view, l.body, l.edge);
        }
        const P2 end = h.at == Anchor::At::Start ? l.curve.a : l.curve.b;
        return anchorFor(view, h.line, end, 1e-3 * std::max(1.0, l.curve.length())).value_or(edgeAnchor(view, l.body, l.edge));
    }

    // --- Adding -------------------------------------------------------------------------------------------------

    Annotation& add(Annotation n) {
        m_added.push_back(n.id);
        m_sheet.annotations.push_back(std::move(n));
        return m_sheet.annotations.back();
    }

    bool exists(const Annotation& n) const {
        return std::any_of(m_sheet.annotations.begin(), m_sheet.annotations.end(),
                           [&n](const Annotation& o) { return sameDimension(n, o); });
    }

    void addNotes() {
        QStringList lines, radii;
        for (const NoteNeed& n : m_study.notes) {
            if (noted(n)) {
                continue;
            }
            const QString field = QLatin1Char('{') + n.field + QLatin1Char('}');
            if (n.kind == NoteNeed::Kind::Wall) {
                lines << QObject::tr("WALL THICKNESS %1").arg(field);
            } else if (n.kind == NoteNeed::Kind::Draft) {
                lines << QObject::tr("DRAFT %1").arg(field);
            } else if (n.faces > 4 || !arcSeen(n.value)) { // few enough are dimensioned where they are
                radii << QStringLiteral("R") + field;
                coverFillets(n.value);
            }
        }
        if (!radii.isEmpty()) {
            lines.prepend(QObject::tr("UNMARKED FILLETS %1").arg(radii.join(QStringLiteral(", "))));
        }
        if (!lines.isEmpty()) {
            Annotation note;
            note.type = AnnotationType::Note;
            note.text = lines.join(QLatin1Char('\n'));
            add(std::move(note));
        }
    }

    // Whether a rounded corner of that radius shows as an arc somewhere.
    bool arcSeen(double radius) const {
        for (const Seen& seen : m_seen) {
            for (const ViewLine& l : seen.square.view->projection->lines) {
                if (l.curve.type == Curve2::Type::Arc && !l.hidden() && !l.edge.IsNull() && std::abs(l.curve.radius - radius) <= tolerance() &&
                    m_study.roundAt(seen.square.axis[2], modelPoint(seen.square, l.curve.center), radius) >= 0) {
                    return true;
                }
            }
        }
        return false;
    }

    // --- Sizes ---------------------------------------------------------------------------------------------------

    // The drawn arc to point at for a group: a visible one, towards the upper right of its view.
    struct Arc {
        const Seen* seen = nullptr;
        int line = -1;
        double cost = 1e300;
    };
    Arc arcFor(const RoundGroup& g) const {
        Arc best;
        for (const Seen& seen : m_seen) {
            const SquareView& s = seen.square;
            if (s.axis[2] != g.k) {
                continue;
            }
            const Projection& p = *s.view->projection;
            for (int i = 0; i < static_cast<int>(p.lines.size()); ++i) {
                const ViewLine& l = p.lines[i];
                if (l.curve.type != Curve2::Type::Arc || l.edge.IsNull() || l.kind == LineKind::Tangent ||
                    (l.hidden() && !s.view->hiddenLines)) {
                    continue;
                }
                const Point3 at = modelPoint(s, l.curve.center);
                const bool ours = std::any_of(g.rounds.begin(), g.rounds.end(), [&](int r) {
                    const Round& o = m_study.rounds[r];
                    for (int k = 0; k < 3; ++k) {
                        if (k != g.k && std::abs(o.at[k] - at[k]) > tolerance()) {
                            return false;
                        }
                    }
                    return g.feature >= 0 || std::abs(o.radius - l.curve.radius) <= tolerance();
                });
                if (!ours) {
                    continue;
                }
                const Box2 box = p.box;
                const P2 q = l.curve.center - box.middle();
                double cost = l.hidden() ? 5.0 : 0.0;
                cost -= 0.5 * (q.x / std::max(box.width(), 1e-9) + q.y / std::max(box.height(), 1e-9));
                cost -= g.feature >= 0 ? 0.1 * l.curve.radius / std::max(g.radius, 1e-9) : 0.0; // the counterbore's rim
                if (cost >= best.cost) {
                    continue;
                }
                if (g.feature >= 0) {
                    const doc::Feature* hole = holeOf(*s.view, edgeAnchor(*s.view, l.body, l.edge));
                    if (!hole || hole != &m_part->features[g.feature]) {
                        continue;
                    }
                }
                best = {&seen, i, cost};
            }
        }
        return best;
    }

    void sizes() {
        for (const BoltCircle& c : m_circles) {
            boltCircle(c);
        }
        for (size_t i = 0; i < m_groups.size(); ++i) {
            if (m_groupDone[i]) {
                continue;
            }
            const RoundGroup& g = m_groups[i];
            const Arc arc = arcFor(g);
            const std::pair<const Seen*, int> side = g.full && g.feature < 0 ? acrossFor(g, arc) : std::pair<const Seen*, int>{nullptr, -1};
            Annotation n;
            if (side.first) {
                const Across& a = side.first->across[side.second];
                n.type = AnnotationType::Dimension;
                n.dimension = DimensionType::Diameter;
                n.view = side.first->square.view->id;
                n.anchors[0].kind = Anchor::Kind::Face;
                n.anchors[0].face = kernel::referenceTo(side.first->square.view->projection->bodies[a.body], a.face);
            } else if (arc.seen) {
                const View& view = *arc.seen->square.view;
                const ViewLine& l = view.projection->lines[arc.line];
                n.type = g.feature >= 0 ? AnnotationType::HoleCallout : AnnotationType::Dimension;
                n.dimension = g.full ? DimensionType::Diameter : DimensionType::Radius;
                n.view = view.id;
                n.anchors[0] = edgeAnchor(view, l.body, l.edge);
            } else {
                continue;
            }
            n.count = g.count;
            m_groupDone[i] = true;
            add(std::move(n));
        }
        threads();
        slopes();
    }

    // "M16x2 × 30 LONG" at the thread, as high up in its view as there is a line of it.
    void threads() {
        for (ThreadNeed& t : m_threads) {
            if (t.done) {
                continue;
            }
            const doc::Feature& f = m_part->features[t.feature];
            const std::string key = doc::namingKey(f.id) + "/";
            const auto built = std::ranges::find(m_part->threads, f.id, &doc::BuiltThread::feature);
            const Seen* best = nullptr;
            int line = -1;
            double least = 1e300;
            for (const Seen& seen : m_seen) {
                const View& view = *seen.square.view;
                const Projection& p = *view.projection;
                // The edges between two faces of the thread: no hole's or shaft's callout is at those.
                NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> once, edges;
                for (const kernel::NamedShape& body : p.bodies) {
                    for (const auto& [face, name] : body.faces) {
                        if (name.find(key) == std::string::npos) {
                            continue;
                        }
                        for (TopExp_Explorer ex(face, TopAbs_EDGE); ex.More(); ex.Next()) {
                            (once.Contains(ex.Current()) ? edges : once).Add(ex.Current());
                        }
                    }
                }
                const bool along = std::abs(view.axes.normal.Dot(built->axis.Direction())) > 1.0 - 1e-6;
                for (int i = 0; i < static_cast<int>(p.lines.size()); ++i) {
                    const ViewLine& l = p.lines[i];
                    if (l.edge.IsNull() || l.hidden() || !edges.Contains(l.edge)) {
                        continue;
                    }
                    const P2 at = l.curve.at(0.5);
                    const double cost = (along == built->external ? 10.0 : 0.0) - (at.y - p.box.y0) / std::max(p.box.height(), 1e-9) +
                                        std::abs(at.x - p.box.middle().x) / std::max(p.box.width(), 1e-9);
                    if (cost < least) {
                        least = cost;
                        best = &seen;
                        line = i;
                    }
                }
            }
            if (!best) {
                continue;
            }
            const View& view = *best->square.view;
            const ViewLine& l = view.projection->lines[line];
            Annotation n;
            n.type = AnnotationType::HoleCallout;
            n.view = view.id;
            n.anchors[0] = edgeAnchor(view, l.body, l.edge);
            n.count = t.count;
            t.done = true;
            add(std::move(n));
        }
    }

    // Steps of a shaft (and bores seen in a section) read best from the side.
    std::pair<const Seen*, int> acrossFor(const RoundGroup& g, const Arc& arc) const {
        const Round& first = m_study.rounds[g.rounds.front()];
        int steps = 0;
        for (const Round& r : m_study.rounds) {
            steps += r.k == g.k && r.full() && !r.hole && sameLine(r.axis, first.axis, 1e-9, tolerance()) ? 1 : 0;
        }
        const bool shaft = !g.hole && (steps >= 2 || first.to - first.from > 4.0 * first.radius);
        if (!shaft && arc.seen && arc.cost < 2.0) {
            return {nullptr, -1};
        }
        std::pair<const Seen*, int> best{nullptr, -1};
        double cost = 1e300;
        for (const Seen& seen : m_seen) {
            for (size_t i = 0; i < seen.across.size(); ++i) {
                const Across& a = seen.across[i];
                if (std::find(g.rounds.begin(), g.rounds.end(), a.round) == g.rounds.end()) {
                    continue;
                }
                const double c = (a.visible ? 0.0 : 4.0) + (seen.square.view->kind == ViewKind::Section ? -0.1 : 0.0);
                if (c < cost) {
                    cost = c;
                    best = {&seen, static_cast<int>(i)};
                }
            }
        }
        return arc.seen && !shaft && cost >= arc.cost ? std::pair<const Seen*, int>{nullptr, -1} : best;
    }

    void boltCircle(const BoltCircle& c) {
        const RoundGroup& g = m_groups[c.group];
        bool all = true;
        for (const int i : g.rounds) {
            for (int k = 0; k < 3; ++k) {
                if (k != g.k) {
                    const Places& places = m_study.places[k];
                    const int a = places.find(m_study.rounds[c.center].at[k], tolerance());
                    const int b = places.find(m_study.rounds[i].at[k], tolerance());
                    all = all && a >= 0 && b >= 0 && places.joined(a, b);
                }
            }
        }
        if (all) {
            return;
        }
        for (const Seen& seen : m_seen) {
            const SquareView& s = seen.square;
            if (s.axis[2] != g.k) {
                continue;
            }
            const Projection& p = *s.view->projection;
            int middle = -1, hole = -1;
            for (int i = 0; i < static_cast<int>(p.lines.size()); ++i) {
                const ViewLine& l = p.lines[i];
                if (l.curve.type != Curve2::Type::Arc || l.edge.IsNull() || l.hidden()) {
                    continue;
                }
                const int round = m_study.roundAt(g.k, modelPoint(s, l.curve.center), l.curve.radius);
                if (round < 0) {
                    continue;
                }
                const Round& r = m_study.rounds[round];
                if (groupOf(round) == c.group) {
                    hole = hole < 0 || l.curve.center.x - l.curve.center.y < p.lines[hole].curve.center.x - p.lines[hole].curve.center.y ? i : hole;
                } else if (sameLine(r.axis, m_study.rounds[c.center].axis, 1e-9, 10.0 * tolerance())) {
                    middle = i;
                }
            }
            if (middle < 0 || hole < 0) {
                continue;
            }
            Annotation line;
            line.type = AnnotationType::Centreline;
            line.view = s.view->id;
            line.anchors = {edgeAnchor(*s.view, p.lines[middle].body, p.lines[middle].edge),
                            edgeAnchor(*s.view, p.lines[hole].body, p.lines[hole].edge)};
            Annotation size = line;
            size.id = QUuid::createUuid();
            size.type = AnnotationType::Dimension;
            size.dimension = DimensionType::Diameter;
            add(std::move(line));
            add(std::move(size));
            coverCircle(c);
            return;
        }
    }

    void slopes() {
        for (size_t i = 0; i < m_study.slopes.size(); ++i) {
            if (m_slopeDone[i]) {
                continue;
            }
            const Slope slope = m_study.slopes[i];
            const int alike = static_cast<int>(std::count_if(m_study.slopes.begin(), m_study.slopes.end(), [&](const Slope& o) {
                return o.cone == slope.cone && o.m == slope.m && std::abs(o.angle - slope.angle) < 1e-5 && std::abs(o.along - slope.along) <= tolerance();
            }));
            for (const Seen& seen : m_seen) {
                const SquareView& s = seen.square;
                if (slope.cone ? slope.m == s.axis[2] : slope.m != s.axis[2]) {
                    continue;
                }
                const Projection& p = *s.view->projection;
                int found = -1;
                for (int j = 0; j < static_cast<int>(p.lines.size()) && found < 0; ++j) {
                    const ViewLine& l = p.lines[j];
                    if (l.curve.type != Curve2::Type::Line || l.hidden() || l.kind == LineKind::Tangent) {
                        continue;
                    }
                    const bool here = slope.cone ? !l.face.IsNull() && onCone(slope, s, l.curve) &&
                                                       BRepAdaptor_Surface(l.face).GetType() == GeomAbs_Cone
                                                 : !l.edge.IsNull() && sameEnds(l.curve, viewPoint(s, slope.ends[0]), viewPoint(s, slope.ends[1]));
                    found = here ? j : -1;
                }
                Annotation n;
                n.type = AnnotationType::Dimension;
                n.dimension = DimensionType::Chamfer;
                n.view = s.view->id;
                n.count = alike;
                if (found >= 0) {
                    n.anchors[0] = *anchorFor(*s.view, found);
                } else if (slope.cone) { // in a section the cone is cut: its face is still there
                    for (size_t b = 0; b < p.bodies.size() && n.anchors[0].kind == Anchor::Kind::None; ++b) {
                        for (TopExp_Explorer ex(p.bodies[b].shape, TopAbs_FACE); ex.More(); ex.Next()) {
                            const TopoDS_Face face = TopoDS::Face(ex.Current());
                            if (BRepAdaptor_Surface(face).GetType() != GeomAbs_Cone || s.view->kind != ViewKind::Section) {
                                continue;
                            }
                            Anchor a;
                            a.kind = Anchor::Kind::Face;
                            a.face = kernel::referenceTo(p.bodies[b], face);
                            const AnchorGeometry g = geometryOf(*s.view, a);
                            if (g.curve && onCone(slope, s, *g.curve)) {
                                n.anchors[0] = a;
                                break;
                            }
                        }
                    }
                }
                if (n.anchors[0].kind == Anchor::Kind::None) {
                    continue;
                }
                const bool long_ = !slope.cone && std::hypot(slope.ends[1][s.axis[0]] - slope.ends[0][s.axis[0]],
                                                             slope.ends[1][s.axis[1]] - slope.ends[0][s.axis[1]]) > 0.25 * m_study.size;
                if (long_ && angleTo(seen, found, n)) {
                    n.count = 1;
                }
                const bool angle = n.dimension == DimensionType::Angle;
                add(std::move(n));
                if (angle) {
                    for (size_t j = 0; j < m_study.slopes.size(); ++j) {
                        const Slope& o = m_study.slopes[j];
                        if (!o.cone && o.m == slope.m && std::abs(o.angle - slope.angle) < 1e-5) {
                            m_slopeDone[j] = true;
                            const int u = (o.m + 1) % 3, v = (o.m + 2) % 3;
                            const int k = std::abs(o.ends[1][u] - o.ends[0][u]) < std::abs(o.ends[1][v] - o.ends[0][v]) ? u : v;
                            joinAt(k, o.ends[0][k], o.ends[1][k]);
                        }
                    }
                } else {
                    coverSlopes(slope);
                }
                break;
            }
        }
    }

    // An angle between a sloped line and a level or upright one it meets; false if there is none.
    bool angleTo(const Seen& seen, int line, Annotation& n) const {
        if (line < 0) {
            return false;
        }
        const Projection& p = *seen.square.view->projection;
        const Curve2& c = p.lines[line].curve;
        const double tol = 1e-4 * m_study.size;
        for (int i = 0; i < static_cast<int>(p.lines.size()); ++i) {
            const ViewLine& l = p.lines[i];
            if (i == line || l.hidden() || l.edge.IsNull() || l.curve.type != Curve2::Type::Line || l.kind == LineKind::Tangent) {
                continue;
            }
            const P2 d = l.curve.b - l.curve.a;
            const bool straight = std::abs(d.x) < tol || std::abs(d.y) < tol;
            const bool meets = sketch::length(l.curve.a - c.a) < tol || sketch::length(l.curve.a - c.b) < tol ||
                               sketch::length(l.curve.b - c.a) < tol || sketch::length(l.curve.b - c.b) < tol;
            if (straight && meets) {
                n.dimension = DimensionType::Angle;
                n.anchors[1] = edgeAnchor(*seen.square.view, l.body, l.edge);
                return true;
            }
        }
        return false;
    }

    // --- Places ------------------------------------------------------------------------------------------------

    struct Pair {
        const Seen* seen = nullptr;
        int d = 0;
        const Handle2* a = nullptr;
        const Handle2* b = nullptr;
        double cost = 1e300;
    };

    // The best view and lines for a dimension between two places along model axis k.
    Pair pairFor(int k, int from, int to) const {
        Pair best;
        for (size_t v = 0; v < m_seen.size(); ++v) {
            const Seen& seen = m_seen[v];
            for (int d = 0; d < 2; ++d) {
                if (seen.square.axis[d] != k) {
                    continue;
                }
                const Box2& box = seen.square.view->projection->box;
                const double lo = d == 0 ? box.y0 : box.x0, hi = d == 0 ? box.y1 : box.x1, size = std::max(hi - lo, 1e-9);
                for (const bool high : {false, true}) {
                    const auto reach = [&](const Handle2& h) { return (high ? hi - h.hi : h.lo - lo) / size; };
                    const Handle2* ends[2] = {nullptr, nullptr};
                    double cost = 0.05 * static_cast<double>(v);
                    for (int e = 0; e < 2; ++e) {
                        double nearest = 1e300;
                        for (const Handle2& h : seen.handles[d]) {
                            if (h.place == (e == 0 ? from : to) && h.cost + reach(h) < nearest) {
                                nearest = h.cost + reach(h);
                                ends[e] = &h;
                            }
                        }
                        cost += nearest;
                    }
                    if (!ends[0] || !ends[1]) {
                        continue;
                    }
                    // For equally close, separate vertical edges prefer the upper one,
                    // leaving the lower side for the overall width.
                    const bool upper = high && d == 0 && best.seen == &seen && best.d == d &&
                                       ends[1]->lo > best.b->hi + tolerance() && best.b->hi > best.b->lo &&
                                       ends[1]->hi > ends[1]->lo;
                    if (cost < best.cost || (upper && std::abs(cost - best.cost) <= 1e-12)) {
                        best = {&seen, d, ends[0], ends[1], cost};
                    }
                }
            }
        }
        return best;
    }

    bool dimension(int k, int from, int to, int count = 1) {
        const Pair p = pairFor(k, from, to);
        if (!p.seen) {
            return false;
        }
        Annotation n;
        n.type = AnnotationType::Dimension;
        n.dimension = p.d == 0 ? DimensionType::Horizontal : DimensionType::Vertical;
        n.view = p.seen->square.view->id;
        n.anchors = {anchorOf(*p.seen, *p.a), anchorOf(*p.seen, *p.b)};
        n.count = count;
        m_expected[n.id] = std::abs(m_study.places[k].at(to) - m_study.places[k].at(from));
        m_study.places[k].join(from, to);
        add(std::move(n));
        return true;
    }

    // Distances the part was made with, along the model axes.
    struct Wanted {
        int k;
        double a, b;
    };
    std::vector<Wanted> designed() const {
        std::vector<Wanted> out;
        const auto point = [](const gp_Pnt& p) { return Point3{p.X(), p.Y(), p.Z()}; };
        for (const doc::Feature& f : m_part->features) {
            if (f.suppressed) {
                continue;
            }
            if (f.type == doc::FeatureType::Sketch) {
                const doc::SketchFeature* s = m_part->sketch(f.id);
                if (!s) {
                    continue;
                }
                const auto lift = [s](P2 p) {
                    return gp_Pnt(s->plane.Location().XYZ() + s->plane.XDirection().XYZ() * p.x + s->plane.YDirection().XYZ() * p.y);
                };
                const auto placeOf = [&](sketch::Id id) -> std::optional<P2> {
                    if (s->sketch.point(id)) {
                        return sketch::pointOf(s->sketch, id);
                    }
                    const sketch::Curve* c = s->sketch.curve(id);
                    return c && c->type == sketch::CurveType::Line ? std::optional(sketch::pointOf(s->sketch, c->p1)) : std::nullopt;
                };
                for (const sketch::Constraint& c : s->sketch.constraints()) {
                    const bool linear = c.type == sketch::ConstraintType::Distance || c.type == sketch::ConstraintType::HorizontalDistance ||
                                        c.type == sketch::ConstraintType::VerticalDistance;
                    if (!linear || !c.driving || c.refs.empty()) {
                        continue;
                    }
                    std::optional<P2> a = placeOf(c.refs[0]), b = c.refs.size() > 1 ? placeOf(c.refs[1]) : std::nullopt;
                    if (c.refs.size() == 1) {
                        if (const sketch::Curve* line = s->sketch.curve(c.refs[0]); line && line->type == sketch::CurveType::Line) {
                            b = sketch::pointOf(s->sketch, line->p2);
                        }
                    }
                    if (!a || !b) {
                        continue;
                    }
                    const Point3 p = point(lift(*a)), q = point(lift(*b));
                    for (int k = 0; k < 3; ++k) {
                        if (std::abs(std::abs(q[k] - p[k]) - std::abs(c.value)) <= tolerance()) {
                            out.push_back({k, p[k], q[k]});
                        }
                    }
                }
            } else if (f.type == doc::FeatureType::Extrude) {
                const std::string key = doc::namingKey(f.id);
                std::vector<std::pair<int, double>> caps[2];
                for (const doc::Body& b : m_part->bodies) {
                    for (const auto& [face, name] : b.named.faces) {
                        const int end = name == key + "/StartCap" ? 0 : name == key + "/EndCap" ? 1 : -1;
                        const std::optional<gp_Pln> plane = end >= 0 ? kernel::planeOfFace(face) : std::nullopt;
                        if (plane) {
                            const Point3 n = point(gp_Pnt(plane->Axis().Direction().XYZ())), at = point(plane->Location());
                            for (int k = 0; k < 3; ++k) {
                                if (std::abs(n[k]) > 1.0 - 1e-9) {
                                    caps[end].emplace_back(k, at[k]);
                                }
                            }
                        }
                    }
                }
                if (!caps[0].empty() && !caps[1].empty() && caps[0][0].first == caps[1][0].first) {
                    out.push_back({caps[0][0].first, caps[0][0].second, caps[1][0].second});
                }
            }
        }
        return out;
    }

    // The lengths of slots, between the middles of their ends.
    void slotLengths(std::vector<Wanted>& out) const {
        for (int k = 0; k < 3; ++k) {
            std::map<std::tuple<std::string, int, long long, long long>, std::vector<double>> rows; // ends in line
            for (const Round& r : m_study.rounds) {
                if (r.k < 0 || r.k == k || r.blend || r.full() || r.tangents < 2 || r.sweep < kPi - 1e-4) {
                    continue;
                }
                const double across = r.at[3 - k - r.k], unit = 10.0 * tolerance();
                rows[{r.copy, r.k, std::llround(across / unit), std::llround(r.radius / unit)}].push_back(r.at[k]);
            }
            for (auto& [row, at] : rows) {
                std::sort(at.begin(), at.end());
                for (size_t i = 0; at.size() % 2 == 0 && i < at.size(); i += 2) {
                    out.push_back({k, at[i], at[i + 1]});
                }
            }
        }
    }

    void positions() {
        std::vector<Wanted> wanted = designed();
        slotLengths(wanted);
        for (int k = 0; k < 3; ++k) {
            Places& places = m_study.places[k];
            const std::vector<int> order = places.sorted();
            if (order.size() < 2) {
                continue;
            }
            // Overall, unless a round end stands out further.
            const int low = order.front(), high = order.back();
            const auto outermost = [&](int i, double end) {
                return std::abs(places.at(i) - end) <= 10.0 * tolerance() && (places.flat[i] || places.sketched[i]);
            };
            if (outermost(low, m_study.low[k]) && outermost(high, m_study.high[k]) && !places.joined(low, high)) {
                dimension(k, low, high);
            }
            runs(k);
            for (const Wanted& w : wanted) {
                if (w.k != k) {
                    continue;
                }
                const int a = places.find(w.a, tolerance()), b = places.find(w.b, tolerance());
                if (a >= 0 && b >= 0 && !places.joined(a, b)) {
                    dimension(k, a, b);
                }
            }
            // The rest from the edge, or from a near neighbour when that is much nearer (a thin wall).
            std::set<std::pair<int, int>> failed;
            while (true) {
                const int datum = low;
                struct Best {
                    int a = -1, b = -1;
                    double cost = 1e300;
                } best;
                for (const int i : order) {
                    if (places.joined(datum, i)) {
                        continue;
                    }
                    for (const int j : order) {
                        if (!places.joined(datum, j) || failed.contains({j, i})) {
                            continue;
                        }
                        const Pair p = pairFor(k, j, i);
                        if (!p.seen) {
                            continue;
                        }
                        const double far = std::abs(places.at(i) - places.at(j)) / std::max(m_study.high[k] - m_study.low[k], 1e-9);
                        // Real faces and axes before the ends of chamfers, middles before flanks of slots.
                        const auto poor = [&places](int at) {
                            return !places.flat[at] && !places.round[at] && !places.sketched[at] ? 1.0 : places.beside[at] ? 0.7 : 0.0;
                        };
                        const double cost = p.cost + 1.5 * far + (j == low ? 0.0 : j == high ? 0.3 : 0.8) + poor(i) +
                                            (j == low || j == high ? 0.0 : poor(j));
                        if (cost < best.cost) {
                            best = {j, i, cost};
                        }
                    }
                }
                if (best.a < 0) {
                    break;
                }
                if (!dimension(k, best.a, best.b)) {
                    failed.insert({best.a, best.b});
                }
            }
        }
    }

    // The round faces and their copies by a pattern: one dimension says the steps of all of them.
    using Families = std::map<std::string, std::vector<const Round*>>;
    Families families(int k) const {
        Families out;
        for (const Round& r : m_study.rounds) {
            if (r.k >= 0 && r.k != k && !r.blend && !r.swept && !r.lead && !r.original.empty()) {
                out[r.original].push_back(&r);
            }
        }
        std::erase_if(out, [](const auto& f) {
            return std::all_of(f.second.begin(), f.second.end(), [](const Round* r) { return r->copy.empty(); });
        });
        return out;
    }
    std::vector<double> placesOf(const std::vector<const Round*>& rounds, int k) const {
        std::vector<double> at;
        for (const Round* r : rounds) {
            at.push_back(r->at[k]);
        }
        std::sort(at.begin(), at.end());
        at.erase(std::unique(at.begin(), at.end(), [this](double a, double b) { return b - a <= tolerance(); }), at.end());
        return at;
    }

    // "3× 20" between a pattern's copies.
    void patternRuns(int k) {
        Places& places = m_study.places[k];
        const Families all = families(k);
        for (const auto& [name, rounds] : all) {
            const std::vector<double> at = placesOf(rounds, k);
            if (at.size() < 2) {
                continue;
            }
            const double step = at[1] - at[0];
            bool even = true;
            std::vector<int> found;
            for (size_t i = 0; i < at.size(); ++i) {
                even = even && std::abs(at[i] - at[0] - static_cast<double>(i) * step) <= 10.0 * tolerance();
                found.push_back(places.find(at[i], tolerance()));
                even = even && found.back() >= 0 && (i == 0 || !places.joined(found[0], found[i]));
            }
            if (!even || !dimension(k, found[0], found[1], static_cast<int>(at.size()) - 1)) {
                continue;
            }
            for (size_t i = 1; i < found.size(); ++i) {
                places.join(found[0], found[i]);
            }
            spreadPattern(k, all, at);
        }
    }

    // All the faces of a pattern's copies are as far apart as those at `at`.
    void spreadPattern(int k, const Families& all, const std::vector<double>& at) {
        for (const auto& [other, likes] : all) {
            const std::vector<double> there = placesOf(likes, k);
            bool same = there.size() == at.size();
            for (size_t i = 1; same && i < there.size(); ++i) {
                same = std::abs(there[i] - there[0] - (at[i] - at[0])) <= 10.0 * tolerance();
            }
            for (size_t i = 1; same && i < there.size(); ++i) {
                joinAt(k, there[0], there[i]);
            }
        }
    }
    void spreadPatterns() {
        for (int k = 0; k < 3; ++k) {
            const Families all = families(k);
            const Places& places = m_study.places[k];
            for (const auto& [name, rounds] : all) {
                const std::vector<double> at = placesOf(rounds, k);
                bool told = at.size() > 1;
                for (size_t i = 1; told && i < at.size(); ++i) {
                    const int a = places.find(at[0], tolerance()), b = places.find(at[i], tolerance());
                    told = a >= 0 && b >= 0 && places.joined(a, b);
                }
                if (told) {
                    spreadPattern(k, all, at);
                }
            }
        }
    }

    // Equal steps between equal holes: "4× 20".
    void runs(int k) {
        patternRuns(k);
        Places& places = m_study.places[k];
        for (const RoundGroup& g : m_groups) {
            if (g.k == k || g.count < 3 || !g.full) {
                continue;
            }
            std::vector<double> at;
            for (const int i : g.rounds) {
                at.push_back(m_study.rounds[i].at[k]);
            }
            std::sort(at.begin(), at.end());
            at.erase(std::unique(at.begin(), at.end(), [this](double a, double b) { return b - a <= tolerance(); }), at.end());
            if (at.size() < 3) {
                continue;
            }
            const double step = at[1] - at[0];
            std::vector<int> found;
            bool even = true;
            for (size_t i = 0; i < at.size(); ++i) {
                even = even && std::abs(at[i] - at[0] - static_cast<double>(i) * step) <= 10.0 * tolerance();
                found.push_back(places.find(at[i], tolerance()));
                even = even && found.back() >= 0;
            }
            for (size_t i = 1; even && i < found.size(); ++i) {
                even = !places.joined(found[0], found[i]);
            }
            if (even && dimension(k, found[0], found[1], static_cast<int>(at.size()) - 1)) {
                for (const int i : found) {
                    places.join(found[0], i);
                }
            }
        }
    }

    // The dimensions of the sketches that sweeps and lofts are made from; circles without one, too.
    std::vector<Annotation> sketchNeeds() const {
        std::vector<Annotation> out;
        for (const QUuid& id : m_sweptSketches) {
            const doc::SketchFeature* s = m_part->sketch(id);
            const View* view = nullptr;
            for (const Seen& seen : m_seen) {
                if (s && seen.square.view->kind != ViewKind::Section &&
                    std::abs(s->plane.Direction().Dot(seen.square.view->axes.normal)) > 1.0 - 1e-9) {
                    view = seen.square.view;
                    break;
                }
            }
            if (!view) {
                continue;
            }
            std::set<sketch::Id> sized;
            for (const sketch::Constraint& c : s->sketch.constraints()) {
                if (!sketch::isDimension(c.type) || !c.driving || c.with) {
                    continue;
                }
                if (std::optional<Annotation> n = fromConstraint(*view, *s, c)) {
                    out.push_back(std::move(*n));
                    sized.insert(c.refs.begin(), c.refs.end());
                }
            }
            for (const sketch::Curve& c : s->sketch.curves()) {
                if (!sketch::isRound(c) || c.construction || sized.contains(c.id)) {
                    continue;
                }
                Annotation n;
                n.type = AnnotationType::Dimension;
                n.dimension = c.type == sketch::CurveType::Circle ? DimensionType::Diameter : DimensionType::Radius;
                n.view = view->id;
                n.anchors[0].kind = Anchor::Kind::SketchCurve;
                n.anchors[0].sketch = id;
                n.anchors[0].entity = c.id;
                out.push_back(std::move(n));
            }
        }
        return out;
    }

    // --- Centre marks ----------------------------------------------------------------------------------------------

    void centres(const Seen& seen) {
        const SquareView& s = seen.square;
        const View& view = *s.view;
        // Those there are.
        std::vector<P2> marked;
        std::vector<std::pair<int, double>> lines; // along the sheet's X (0) or Y (1), and where across
        for (const Annotation& n : m_sheet.annotations) {
            if (n.view != view.id || !n.geometry[0]) {
                continue;
            }
            if (n.type == AnnotationType::CentreMark) {
                marked.push_back(n.geometry[0]->center);
            } else if (n.type == AnnotationType::Centreline && n.geometry[0]->across) {
                const int d = std::abs(n.geometry[0]->axis.x) > 0.5 ? 0 : 1;
                lines.emplace_back(d, d == 0 ? n.geometry[0]->center.y : n.geometry[0]->center.x);
            }
        }
        const double tol = 10.0 * tolerance();
        // Round edges seen square on: the widest at each place.
        std::vector<int> best;
        const Projection& p = *view.projection;
        for (int i = 0; i < static_cast<int>(p.lines.size()); ++i) {
            const ViewLine& l = p.lines[i];
            if (l.curve.type != Curve2::Type::Arc || l.edge.IsNull() || l.kind == LineKind::Tangent || (l.hidden() && !view.hiddenLines)) {
                continue;
            }
            const int round = m_study.roundAt(s.axis[2], modelPoint(s, l.curve.center), l.curve.radius);
            if (round < 0 || m_study.rounds[round].blend || m_study.rounds[round].lead || m_study.rounds[round].sweep < kPi - 1e-3) {
                continue;
            }
            const auto same = [&](P2 q) { return sketch::length(q - l.curve.center) <= tol; };
            if (std::any_of(marked.begin(), marked.end(), same)) {
                continue;
            }
            const auto at = std::find_if(best.begin(), best.end(), [&](int j) { return same(p.lines[j].curve.center); });
            if (at == best.end()) {
                best.push_back(i);
            } else if (p.lines[*at].curve.radius < l.curve.radius) {
                *at = i;
            }
        }
        for (const int i : best) {
            Annotation n;
            n.type = AnnotationType::CentreMark;
            n.view = view.id;
            n.anchors[0] = edgeAnchor(view, p.lines[i].body, p.lines[i].edge);
            add(std::move(n));
        }
        // Seen from the side: one line along each axis, over all that is round about it.
        struct Line {
            int d;
            double off;
            const Across *first, *last;
        };
        std::vector<Line> axes;
        for (const Across& a : seen.across) {
            const Round& r = m_study.rounds[a.round];
            if (r.sweep < kPi - 1e-3) {
                continue;
            }
            const int d = r.k == s.axis[0] ? 0 : 1;
            const double off = d == 0 ? a.axis.a.y : a.axis.a.x;
            const auto from = [d](const Across* o) { return d == 0 ? o->axis.a.x : o->axis.a.y; };
            const auto to = [d](const Across* o) { return d == 0 ? o->axis.b.x : o->axis.b.y; };
            if (std::any_of(lines.begin(), lines.end(), [&](const auto& l) { return l.first == d && std::abs(l.second - off) <= tol; })) {
                continue;
            }
            const auto at = std::find_if(axes.begin(), axes.end(), [&](const Line& l) { return l.d == d && std::abs(l.off - off) <= tol; });
            if (at == axes.end()) {
                axes.push_back({d, off, &a, &a});
                continue;
            }
            at->first = from(&a) < from(at->first) ? &a : at->first;
            at->last = to(&a) > to(at->last) ? &a : at->last;
        }
        for (const Line& l : axes) {
            Annotation n;
            n.type = AnnotationType::Centreline;
            n.view = view.id;
            const auto anchor = [&](const Across& a) {
                Anchor out;
                out.kind = Anchor::Kind::Face;
                out.face = kernel::referenceTo(p.bodies[a.body], a.face);
                return out;
            };
            n.anchors[0] = anchor(*l.first);
            if (l.last != l.first) {
                n.anchors[1] = anchor(*l.last);
            }
            add(std::move(n));
        }
    }

    // A name that finds something else gives a wrong dimension: better none.
    void dropWrong() {
        std::set<QUuid> wrong;
        for (const Annotation& n : m_sheet.annotations) {
            if (std::find(m_added.begin(), m_added.end(), n.id) == m_added.end()) {
                continue;
            }
            const auto expected = m_expected.find(n.id);
            if (n.state == AnnotationState::Dangling ||
                (expected != m_expected.end() && std::abs(n.value - expected->second) > 1e-3 * std::max(1.0, expected->second))) {
                wrong.insert(n.id);
            }
        }
        std::erase_if(m_sheet.annotations, [&wrong](const Annotation& n) { return wrong.contains(n.id); });
        std::erase_if(m_added, [&wrong](const QUuid& id) { return wrong.contains(id); });
    }

    DrawingModel& m_model;
    Sheet& m_sheet;
    std::shared_ptr<const doc::PartModel> m_part;
    PartStudy m_study;
    std::vector<RoundGroup> m_groups;
    std::vector<BoltCircle> m_circles;
    std::vector<Seen> m_seen;
    struct ThreadNeed {
        int feature;
        int count;
        bool done;
    };
    std::vector<bool> m_fitted; // per visible body: a part on a circuit board
    std::vector<ThreadNeed> m_threads; // the ones cut into the shape, which nothing else says
    std::vector<bool> m_groupDone, m_slopeDone;
    std::vector<QUuid> m_sweptSketches;
    std::vector<QUuid> m_added;
    std::map<QUuid, double> m_expected;
};

} // namespace

DimensionCheck checkDimensions(const DrawingModel& model, const Sheet& sheet) {
    // Only reads: the same code that adds looks at what is there first.
    return Dimensioner(const_cast<DrawingModel&>(model), const_cast<Sheet&>(sheet)).check();
}

std::vector<QUuid> autoDimension(DrawingModel& model, Sheet& sheet, const AutoDimensionOptions& options) {
    const std::vector<QUuid> added = Dimensioner(model, sheet).run(options);
    if (options.arrange) {
        arrange(model, sheet, added);
    }
    return added;
}

std::vector<QUuid> addCentres(DrawingModel& model, Sheet& sheet, const QUuid& view) {
    return Dimensioner(model, sheet).centresOnly(view);
}

std::vector<QUuid> addModelDimensions(DrawingModel& model, Sheet& sheet, const QUuid& id) {
    std::vector<QUuid> added;
    const View* view = sheet.view(id);
    if (!view || !view->part || view->assembly) {
        return added;
    }
    for (const doc::Feature& f : view->part->features) {
        const doc::SketchFeature* s = f.type == doc::FeatureType::Sketch && !f.suppressed ? view->part->sketch(f.id) : nullptr;
        if (!s) {
            continue;
        }
        for (const sketch::Constraint& c : s->sketch.constraints()) {
            std::optional<Annotation> n = fromConstraint(*view, *s, c);
            if (!n || !c.driving ||
                std::any_of(sheet.annotations.begin(), sheet.annotations.end(), [&n](const Annotation& o) { return sameDimension(*n, o); })) {
                continue;
            }
            added.push_back(n->id);
            sheet.annotations.push_back(std::move(*n));
        }
    }
    resolveAnnotations(model, sheet);
    arrange(model, sheet, added);
    return added;
}

} // namespace bl::drawing
