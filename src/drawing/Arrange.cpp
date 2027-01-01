#include "drawing/Arrange.h"
#include "drawing/HoleTable.h"

#include "drawing/Annotations.h"
#include "drawing/Display.h"

#include <QObject>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>

namespace bl::drawing {
namespace {

constexpr double kPi = std::numbers::pi;

P2 unit(double angle) { return {std::cos(angle), std::sin(angle)}; }

bool crosses(P2 a, P2 b, P2 c, P2 d) {
    const P2 u = b - a, v = d - c;
    const double den = sketch::cross(u, v);
    if (std::abs(den) < 1e-12) {
        return false;
    }
    const double s = sketch::cross(c - a, v) / den, t = sketch::cross(c - a, u) / den;
    return s > 1e-6 && s < 1.0 - 1e-6 && t > -1e-9 && t < 1.0 + 1e-9;
}

bool crosses(const Box2& box, P2 a, P2 b) {
    if (box.contains(a) || box.contains(b)) {
        return true;
    }
    const P2 p[4] = {{box.x0, box.y0}, {box.x1, box.y0}, {box.x1, box.y1}, {box.x0, box.y1}};
    for (int i = 0; i < 4; ++i) {
        if (crosses(p[i], p[(i + 1) % 4], a, b)) {
            return true;
        }
    }
    return false;
}

struct Segment {
    P2 a, b;
    Layer layer;
    QUuid owner;
};

// Everything on the sheet that text should keep off, except what `skip` owns.
struct Obstacles {
    std::vector<Segment> lines;
    std::vector<std::pair<Box2, QUuid>> labels;

    void add(const std::vector<Item>& items) {
        for (const Item& item : items) {
            if (const Curve2* c = std::get_if<Curve2>(&item.shape)) {
                const std::vector<P2> points = c->type == Curve2::Type::Line ? std::vector<P2>{c->a, c->b} : c->tessellate(0.5);
                for (size_t i = 1; i < points.size(); ++i) {
                    lines.push_back({points[i - 1], points[i], item.layer, item.owner});
                }
            } else {
                labels.emplace_back(item.box(), item.owner);
            }
        }
    }

    Obstacles within(const Box2& area) const {
        Obstacles out;
        for (const Segment& s : lines) {
            Box2 box;
            box.add(s.a);
            box.add(s.b);
            if (box.overlaps(area)) {
                out.lines.push_back(s);
            }
        }
        for (const auto& label : labels) {
            if (label.first.overlaps(area)) {
                out.labels.push_back(label);
            }
        }
        return out;
    }
};

// --- Lanes ----------------------------------------------------------------------------------------------------

struct Interval {
    double lo, hi;
};

struct Linear {
    Annotation* n = nullptr;
    bool across = false; // a diameter seen from the side
    int d = 0;           // 0: along the sheet's X
    int side = 0;        // 0: below or left, 1: above or right
    bool inside = false; // across: on the cylinder itself
    double lo = 0.0, hi = 0.0, width = 0.0;
    double at = 0.0;     // of the text along it
    int lane = 0;
};

class Lanes {
public:
    Lanes(const DrawingModel& model, Sheet& sheet, View& view)
        : m_model(model), m_sheet(sheet), m_view(view), m_style(styleFor(model.standard)), m_box(view.box()) {
        const auto own = itemsOf(model, sheet, view);
        for (const Item& item : own) {
            const Curve2* c = std::get_if<Curve2>(&item.shape);
            if (c && item.layer == Layer::Visible && c->type == Curve2::Type::Line) {
                m_lines.push_back({c->a, c->b, item.layer, item.owner});
            }
        }
        m_captioned = !captionOf(sheet, view).isEmpty();
    }

    void run(const std::vector<QUuid>& ids) {
        const std::set<QUuid> wanted(ids.begin(), ids.end());
        std::vector<Linear> dims;
        for (Annotation& n : m_sheet.annotations) {
            if (n.view != m_view.id || n.state == AnnotationState::Dangling) {
                continue;
            }
            if (!wanted.contains(n.id)) {
                occupy(n);
                continue;
            }
            const std::optional<DimensionLine> line = lineOf(m_model, m_sheet, n, m_box.middle());
            if (!line) {
                continue;
            }
            Linear l;
            l.n = &n;
            l.across = n.dimension == DimensionType::Diameter;
            if (std::abs(line->along.y) < 1e-6) {
                l.d = 0;
            } else if (std::abs(line->along.x) < 1e-6) {
                l.d = 1;
            } else {
                aslant(n, *line);
                continue;
            }
            chooseSide(l);
            dims.push_back(l);
        }
        // The shortest first, so that it ends up nearest the view and no dimension line crosses
        // another's extension line.
        std::stable_sort(dims.begin(), dims.end(), [](const Linear& a, const Linear& b) { return a.hi - a.lo < b.hi - b.lo; });
        for (Linear& l : dims) {
            if (l.inside) {
                putInside(l);
            }
        }
        for (Linear& l : dims) {
            if (!l.inside) {
                putInLane(l);
            }
        }
        for (Linear& l : dims) {
            if (!l.inside) {
                dodge(l, dims);
            }
        }
        for (const Linear& l : dims) {
            const double out = m_style.first + m_style.lane * l.lane;
            P2 text;
            if (l.inside) {
                text = m_inside[l.n->id];
            } else if (l.d == 0) {
                text = {l.at, l.side ? m_box.y1 + out : m_box.y0 - out};
            } else {
                text = {l.side ? m_box.x1 + out : m_box.x0 - out, l.at};
            }
            l.n->place = text - originOf(m_sheet, *l.n);
        }
        clearSections();
    }

private:
    double far() const { return m_style.first + 100.0; }
    P2 probe(int d, int side) const {
        const P2 c = m_box.middle();
        return d == 0 ? P2{c.x, side ? m_box.y1 + far() : m_box.y0 - far()} : P2{side ? m_box.x1 + far() : m_box.x0 - far(), c.y};
    }

    // Visible lines of the view that an extension line from p to the side runs into.
    int hits(P2 p, int d, int side) const {
        const P2 out = d == 0 ? P2{0.0, side ? 1.0 : -1.0} : P2{side ? 1.0 : -1.0, 0.0};
        const double reach = d == 0 ? (side ? m_box.y1 - p.y : p.y - m_box.y0) : (side ? m_box.x1 - p.x : p.x - m_box.x0);
        if (reach < 0.5) {
            return 0;
        }
        const P2 from = p + out * 0.2, to = p + out * (reach - 0.2);
        int count = 0;
        for (const Segment& s : m_lines) {
            count += crosses(from, to, s.a, s.b) ? 1 : 0;
        }
        return count;
    }

    void chooseSide(Linear& l) {
        double best = 1e300;
        for (const int side : {0, 1}) {
            const std::optional<DimensionLine> line = lineOf(m_model, m_sheet, *l.n, probe(l.d, side));
            if (!line) {
                continue;
            }
            double cost = 0.0;
            for (const P2 p : {line->a, line->b}) {
                const double size = std::max(l.d == 0 ? m_box.height() : m_box.width(), 1e-6);
                const double reach = l.d == 0 ? (side ? m_box.y1 - p.y : p.y - m_box.y0) : (side ? m_box.x1 - p.x : p.x - m_box.x0);
                cost += 0.5 * reach / size + 0.3 * hits(p, l.d, side);
            }
            cost += 0.06 * m_count[l.d][side];
            cost += l.d == 0 && side == 0 && m_captioned ? 3.0 : 0.0;
            // If the two sides tie, give a vertical dimension the wider page margin
            // once the view is on the sheet. Ignore round-off in projected endpoints.
            const bool right = l.d == 1 && m_box.x0 > 0.0 && m_box.y0 > 0.0 &&
                               m_sheet.width() - m_box.x1 > m_box.x0;
            if (cost < best - 1e-12 || (right && std::abs(cost - best) <= 1e-12)) {
                best = cost;
                l.side = side;
                const double a = l.d == 0 ? line->a.x : line->a.y, b = l.d == 0 ? line->b.x : line->b.y;
                l.lo = std::min(a, b);
                l.hi = std::max(a, b);
                l.width = line->width;
            }
        }
        if (l.across && best > 0.7) {
            l.inside = true;
            return;
        }
        ++m_count[l.d][l.side];
    }

    double takes(const Linear& l) const { // of the text along the dimension line
        return m_style.textOnLine && l.d == 1 ? m_style.text + 1.6 : l.width + (m_style.textOnLine ? 1.6 : 0.0);
    }

    static bool free(const std::vector<Interval>& lane, Interval i) {
        return std::none_of(lane.begin(), lane.end(), [&](const Interval& o) { return i.lo < o.hi - 1e-3 && o.lo < i.hi - 1e-3; });
    }

    void putInLane(Linear& l) {
        std::vector<std::vector<Interval>>& lanes = m_lanes[l.d][l.side];
        const double span = l.hi - l.lo, text = takes(l), arrows = 2.0 * m_style.arrow;
        const bool fits = span >= text + (m_style.textOnLine ? arrows : 1.0);
        const bool arrowsInside = span >= arrows + (m_style.textOnLine && fits ? text : 1.5);
        const double beyond = arrowsInside ? 0.0 : arrows;
        std::vector<std::pair<Interval, double>> options; // what it takes up, and where its text is
        if (fits) {
            options.push_back({{l.lo - beyond, l.hi + beyond}, 0.5 * (l.lo + l.hi)});
        } else {
            const double clear = beyond + 1.0;
            options.push_back({{l.lo - beyond, l.hi + clear + text}, l.hi + clear + 0.5 * text});
            options.push_back({{l.lo - clear - text, l.hi + beyond}, l.lo - clear - 0.5 * text});
        }
        // Outside every shorter one it overlaps.
        int best = 1 << 20;
        for (const auto& [interval, at] : options) {
            int lane = 0;
            for (int i = 0; i < static_cast<int>(lanes.size()); ++i) {
                if (!free(lanes[i], interval)) {
                    lane = i + 1;
                }
            }
            if (lane < best) {
                best = lane;
                l.lane = lane;
                l.at = at;
                m_taken = interval;
            }
        }
        if (static_cast<int>(lanes.size()) <= l.lane) {
            lanes.resize(l.lane + 1);
        }
        lanes[l.lane].push_back(m_taken);
        m_deepest[l.d][l.side] = std::max(m_deepest[l.d][l.side], l.lane + 1);
    }

    // Moves a text aside from extension lines that run past it to outer lanes.
    void dodge(Linear& l, const std::vector<Linear>& dims) const {
        const double half = 0.5 * takes(l) + 1.2;
        if (l.at < l.lo || l.at > l.hi) {
            return;
        }
        std::vector<double> lines;
        for (const Linear& o : dims) {
            if (!o.inside && o.d == l.d && o.side == l.side && o.lane > l.lane) {
                lines.push_back(o.lo);
                lines.push_back(o.hi);
            }
        }
        for (const View& v : m_sheet.views) { // cutting lines reach out past them all
            if (v.kind == ViewKind::Section && v.parent == m_view.id) {
                const P2 a = m_view.toSheet(v.from), b = m_view.toSheet(v.to);
                if (l.d == 0 && std::abs(a.x - b.x) < 1e-6) {
                    lines.push_back(a.x);
                } else if (l.d == 1 && std::abs(a.y - b.y) < 1e-6) {
                    lines.push_back(a.y);
                }
            }
        }
        const auto clear = [&](double at) {
            return std::none_of(lines.begin(), lines.end(), [&](double x) { return std::abs(x - at) < half; });
        };
        const double room = 0.5 * (l.hi - l.lo) - half - (m_style.textOnLine ? m_style.arrow : 0.0);
        for (double shift = 0.0; shift <= std::max(room, 0.0); shift += 0.5) {
            for (const double at : {l.at + shift, l.at - shift}) {
                if (clear(at)) {
                    l.at = at;
                    return;
                }
            }
        }
    }

    // On the cylinder, with the text past the outline.
    void putInside(Linear& l) {
        const Annotation& n = *l.n;
        const std::optional<DimensionLine> line = lineOf(m_model, m_sheet, n, m_box.middle());
        const Curve2* axis = n.geometry[0] && n.geometry[0]->curve ? &*n.geometry[0]->curve : nullptr;
        if (!line || !axis) {
            return;
        }
        const P2 a = m_view.toSheet(axis->a), b = m_view.toSheet(axis->b);
        const double text = takes(l);
        std::vector<std::vector<Interval>>& lanes = m_lanes[1 - l.d][1];
        for (const double t : {0.5, 0.35, 0.65, 0.2, 0.8}) {
            const P2 on = a + (b - a) * t;
            const double across = l.d == 1 ? on.x : on.y;
            const double from = l.d == 1 ? m_box.y1 : m_box.x1;
            const double at = from + 2.0 + 0.5 * text;
            m_inside[n.id] = l.d == 1 ? P2{across, at} : P2{at, across};
            const Interval i{across - 1.0 - m_style.text, across + 1.5};
            const int deep = std::max(1, static_cast<int>(std::ceil((2.0 + text - m_style.first) / m_style.lane)) + 1);
            if (static_cast<int>(lanes.size()) < deep) {
                lanes.resize(deep);
            }
            if (free(lanes[0], i) || t == 0.8) {
                for (int lane = 0; lane < deep; ++lane) {
                    lanes[lane].push_back(i);
                }
                return;
            }
        }
    }

    // Dimensions that stay where they are still take up room.
    void occupy(const Annotation& n) {
        const P2 text = originOf(m_sheet, n) + n.place;
        const std::optional<DimensionLine> line = lineOf(m_model, m_sheet, n, text);
        if (!line || std::min(std::abs(line->along.x), std::abs(line->along.y)) > 1e-6) {
            return;
        }
        const int d = std::abs(line->along.y) < 1e-6 ? 0 : 1;
        const double off = d == 0 ? text.y : text.x;
        const double lo = d == 0 ? m_box.y0 : m_box.x0, hi = d == 0 ? m_box.y1 : m_box.x1;
        if (off > lo && off < hi) {
            return;
        }
        const int side = off >= hi ? 1 : 0;
        const int lane = std::max(0, static_cast<int>(std::lround(((side ? off - hi : lo - off) - m_style.first) / m_style.lane)));
        if (lane > 50) {
            return;
        }
        const double a = d == 0 ? line->a.x : line->a.y, b = d == 0 ? line->b.x : line->b.y, at = d == 0 ? text.x : text.y;
        std::vector<std::vector<Interval>>& lanes = m_lanes[d][side];
        if (static_cast<int>(lanes.size()) <= lane) {
            lanes.resize(lane + 1);
        }
        lanes[lane].push_back({std::min({a, b, at - 0.5 * line->width}), std::max({a, b, at + 0.5 * line->width})});
        m_deepest[d][side] = std::max(m_deepest[d][side], lane + 1);
    }

    // Along neither edge of the sheet: beside the line, away from the middle of the view.
    void aslant(Annotation& n, const DimensionLine& line) const {
        const P2 middle = (line.a + line.b) * 0.5;
        P2 out = sketch::perpendicular(line.along);
        if (sketch::dot(middle - m_box.middle(), out) < 0.0) {
            out = out * -1.0;
        }
        n.place = middle + out * m_style.first - originOf(m_sheet, n);
    }

    // Section lines reach past the dimensions beside them.
    void clearSections() {
        for (View& v : m_sheet.views) {
            if (v.kind != ViewKind::Section || v.parent != m_view.id) {
                continue;
            }
            const P2 u = sketch::normalized(v.to - v.from);
            const int d = std::abs(u.x) < 1e-6 ? 0 : std::abs(u.y) < 1e-6 ? 1 : -1; // it crosses dimensions along d
            if (d < 0) {
                continue;
            }
            for (const int side : {0, 1}) {
                const int deep = m_deepest[d][side];
                if (deep == 0) {
                    continue;
                }
                const double past = m_style.first + m_style.lane * deep - 1.0;
                const double edge = d == 0 ? (side ? m_box.y1 + past : m_box.y0 - past) : (side ? m_box.x1 + past : m_box.x0 - past);
                const P2 on = m_view.fromSheet(d == 0 ? P2{0.0, edge} : P2{edge, 0.0});
                P2& end = (d == 0 ? u.y > 0.0 : u.x > 0.0) == (side == 1) ? v.to : v.from;
                double& value = d == 0 ? end.y : end.x;
                const double wanted = d == 0 ? on.y : on.x;
                value = side ? std::max(value, wanted) : std::min(value, wanted);
            }
        }
    }

    const DrawingModel& m_model;
    Sheet& m_sheet;
    View& m_view;
    Style m_style;
    Box2 m_box;
    std::vector<Segment> m_lines;
    bool m_captioned = false;
    std::vector<std::vector<Interval>> m_lanes[2][2];
    int m_count[2][2] = {};
    int m_deepest[2][2] = {};
    Interval m_taken{0.0, 0.0};
    std::map<QUuid, P2> m_inside;
};

// --- Beside a harness --------------------------------------------------------------------------------------------

// The runs of a harness go everywhere, so its dimensions have no lanes around the view: each lies beside its run, as near as it
// can without crossing what is there. The shortest choose first.
class Beside {
public:
    Beside(const DrawingModel& model, Sheet& sheet, const View& view, const std::vector<QUuid>& ids)
        : m_model(model), m_sheet(sheet), m_view(view), m_style(styleFor(model.standard)), m_area(formatOf(model, sheet).area) {
        const std::set<QUuid> wanted(ids.begin(), ids.end());
        for (const View& v : sheet.views) {
            m_obstacles.add(itemsOf(model, sheet, v));
        }
        for (Annotation& n : sheet.annotations) {
            const auto line = wanted.contains(n.id) && n.view == view.id && n.state != AnnotationState::Dangling
                                  ? lineOf(model, sheet, n, originOf(sheet, n) + n.place)
                                  : std::nullopt;
            if (line && sketch::length(line->b - line->a) > 1e-6) {
                m_todo.emplace_back(&n, *line);
            } else if (!wanted.contains(n.id)) {
                m_obstacles.add(itemsOf(model, sheet, n));
            }
        }
    }

    void run() {
        std::ranges::stable_sort(m_todo, {}, [](const auto& t) { return sketch::length(t.second.b - t.second.a); });
        for (auto& [n, line] : m_todo) {
            put(*n, line);
            m_obstacles.add(itemsOf(m_model, m_sheet, *n));
        }
    }

private:
    void put(Annotation& n, const DimensionLine& line) const {
        const double length = sketch::length(line.b - line.a);
        const P2 along = (line.b - line.a) * (1.0 / length), across = sketch::perpendicular(along);
        const P2 from = (line.a + line.b) * 0.5 - originOf(m_sheet, n);
        const double outside = 0.5 * (length + line.width) + m_style.arrow + 1.0; // of the text when it does not fit
        const bool fits = length > line.width + 2.0 * m_style.arrow;
        const double inwards = sketch::dot(m_view.box().middle() - (line.a + line.b) * 0.5, across);
        constexpr int steps = 16;
        const double reach = m_style.first + 0.5 * m_style.lane * steps + line.width;
        Box2 around;
        around.add(line.a);
        around.add(line.b);
        const Obstacles nearby = m_obstacles.within(around.grown(reach));
        double best = 1e300;
        P2 place = n.place;
        for (int step = 0; step < steps && 0.25 * step < best; ++step) {
            for (const double side : {1.0, -1.0}) {
                for (const double shift : {0.0, 1.0, -1.0}) {
                    n.place = from + across * (side * (m_style.first + 0.5 * m_style.lane * step)) + along * (shift * (fits ? 0.2 * length : outside));
                    double cost = 0.25 * step + (side * inwards > 1e-6 ? 0.1 : 0.0) + (shift != 0.0 ? 0.2 : 0.0);
                    if (cost < best) {
                        cost += meets(itemsOf(m_model, m_sheet, n), nearby, best - cost);
                    }
                    if (cost < best - 1e-9) {
                        best = cost;
                        place = n.place;
                    }
                }
            }
        }
        n.place = place;
    }

    // A text on a line or on another text is worse than two lines that cross. No further than `limit`.
    double meets(const std::vector<Item>& items, const Obstacles& nearby, double limit) const {
        Obstacles own;
        own.add(items);
        double cost = 0.0;
        for (const auto& [box, owner] : own.labels) {
            const Box2 clear = box.grown(0.5);
            cost += m_area.isEmpty() || (m_area.contains(P2{box.x0, box.y0}) && m_area.contains(P2{box.x1, box.y1})) ? 0.0 : 6.0;
            for (size_t i = 0; i < nearby.lines.size() && cost < limit; ++i) {
                cost += crosses(clear, nearby.lines[i].a, nearby.lines[i].b) ? 3.0 : 0.0;
            }
            for (const auto& [other, by] : nearby.labels) {
                cost += clear.overlaps(other) ? 4.0 : 0.0;
            }
        }
        for (size_t i = 0; i < own.lines.size() && cost < limit; ++i) {
            const Segment& s = own.lines[i];
            for (const Segment& o : nearby.lines) {
                cost += crosses(s.a, s.b, o.a, o.b) ? 1.0 : 0.0;
            }
            for (const auto& [other, by] : nearby.labels) {
                cost += crosses(other, s.a, s.b) ? 3.0 : 0.0;
            }
        }
        return cost;
    }

    const DrawingModel& m_model;
    Sheet& m_sheet;
    const View& m_view;
    Style m_style;
    Box2 m_area;
    Obstacles m_obstacles;
    std::vector<std::pair<Annotation*, DimensionLine>> m_todo;
};

// --- Leaders -----------------------------------------------------------------------------------------------------

class Leaders {
public:
    Leaders(const DrawingModel& model, Sheet& sheet, const std::vector<QUuid>& ids)
        : m_model(model), m_sheet(sheet), m_style(styleFor(model.standard)), m_wanted(ids.begin(), ids.end()) {
        const SheetFormat format = formatOf(model, sheet);
        m_area = format.area.isEmpty() ? Box2{} : format.area.grown(-2.0);
        if (m_area.isEmpty()) {
            m_area.add(P2{5, 5});
            m_area.add(P2{sheet.width() - 5.0, sheet.height() - 5.0});
        }
        m_title = format.title.grown(2.0);
        for (const View& v : sheet.views) {
            m_obstacles.add(itemsOf(model, sheet, v));
        }
        for (const Annotation& n : sheet.annotations) {
            if (!movable(n)) {
                m_obstacles.add(itemsOf(model, sheet, n));
                m_obstacles.add(tagsOf(model, sheet, n));
            }
        }
    }

    double run() {
        double worst = 0.0;
        std::vector<Annotation*> todo;
        for (Annotation& n : m_sheet.annotations) {
            if (movable(n)) {
                todo.push_back(&n);
            }
        }
        // Angles have the least choice, long callouts need the most room, notes go anywhere.
        const auto rank = [this](const Annotation* n) {
            if (n->view.isNull() || n->anchors[0].kind == Anchor::Kind::None) {
                return 1e6;
            }
            return n->type == AnnotationType::Dimension && n->dimension == DimensionType::Angle ? -1e6 : -width(*n);
        };
        std::stable_sort(todo.begin(), todo.end(), [&rank](const Annotation* a, const Annotation* b) { return rank(a) < rank(b); });
        for (Annotation* n : todo) {
            if (n->view.isNull() || n->anchors[0].kind == Anchor::Kind::None) {
                worst = std::max(worst, putNote(*n));
            } else if (n->type == AnnotationType::Dimension && n->dimension == DimensionType::Angle) {
                worst = std::max(worst, putAngle(*n));
            } else {
                worst = std::max(worst, putLeader(*n));
            }
            m_obstacles.add(itemsOf(m_model, m_sheet, *n));
        }
        return worst;
    }

private:
    bool movable(const Annotation& n) const {
        if (!m_wanted.contains(n.id) || n.state == AnnotationState::Dangling) {
            return false;
        }
        switch (n.type) {
        case AnnotationType::Dimension: return !lineOf(m_model, m_sheet, n, originOf(m_sheet, n) + n.place).has_value();
        case AnnotationType::Note:
        case AnnotationType::HoleCallout: return true;
        default: return false;
        }
    }

    double height(const Annotation& n) const { return n.textHeight > 0.0 ? n.textHeight : m_style.text; }
    double width(const Annotation& n) const {
        double w = 0.0;
        for (const QString& line : textOf(m_model, m_sheet, n).split(QLatin1Char('\n'))) {
            w = std::max(w, textWidth(line, height(n)));
        }
        return w;
    }

    double textCost(const Box2& box, const Box2& view) const {
        double cost = 0.0;
        if (!m_area.contains(box)) {
            cost += 5000.0;
        }
        if (!m_title.isEmpty() && m_title.overlaps(box)) {
            cost += 5000.0;
        }
        for (const auto& [label, owner] : m_obstacles.labels) {
            cost += label.overlaps(box, 0.5) ? 1000.0 : 0.0;
        }
        const Box2 wide = box.grown(1.2); // not touching either
        for (const Segment& s : m_obstacles.lines) {
            if (std::max(s.a.x, s.b.x) < wide.x0 || std::min(s.a.x, s.b.x) > wide.x1 || std::max(s.a.y, s.b.y) < wide.y0 ||
                std::min(s.a.y, s.b.y) > wide.y1 || !crosses(wide, s.a, s.b)) {
                continue;
            }
            cost += s.layer == Layer::Visible ? 300.0 : s.layer == Layer::Hatch ? 40.0 : 150.0;
        }
        return cost + (view.overlaps(box) ? 25.0 : 0.0);
    }

    double leaderCost(P2 tip, P2 end) const {
        double cost = 0.0;
        for (const auto& [label, owner] : m_obstacles.labels) {
            cost += crosses(label, tip, end) ? 400.0 : 0.0;
        }
        for (const Segment& s : m_obstacles.lines) {
            if (crosses(tip, end, s.a, s.b)) {
                cost += s.layer == Layer::Dimension ? 25.0 : s.layer == Layer::Visible ? 4.0 : 1.0;
            }
        }
        return cost;
    }

    double putLeader(Annotation& n) const {
        const View* view = m_sheet.view(n.view);
        const AnchorGeometry* g = n.geometry[0].get();
        if (!view || !g) {
            return 0.0;
        }
        const double h = height(n), w = width(n);
        const double tall = 1.6 * h * static_cast<double>(textOf(m_model, m_sheet, n).count(QLatin1Char('\n'))) + 1.6 * h;
        const bool circle = g->round && !g->across;
        const AnchorGeometry* other = n.geometry[1].get();
        const P2 c = circle ? view->toSheet(g->center) : view->toSheet(g->curve ? g->curve->at(0.5) : g->nearest({}));
        const double r = !circle                                                    ? 0.0
                         : other && n.type == AnnotationType::Dimension ? sketch::length(other->center - g->center) * view->drawnScale
                                                                        : g->radius * view->drawnScale;
        const Box2 outline = view->box();
        const bool arc = circle && !other && g->curve && g->curve->type == Curve2::Type::Arc && !g->curve->isCircle();
        const P2 away = c - outline.middle();
        double best = 1e300;
        P2 at = c + P2{r + 15.0, r + 10.0};
        for (int step = 0; step < 72; ++step) {
            const double angle = 2.0 * kPi * step / 72.0;
            double aside = 0.0;
            if (arc) { // from where the arc is, best from its middle
                const double off = std::remainder(angle - g->curve->start - 0.5 * g->curve->sweep, 2.0 * kPi);
                if (std::abs(off) > 0.5 * g->curve->sweep) {
                    continue;
                }
                aside = 10.0 * std::abs(off) / (0.5 * g->curve->sweep);
            }
            const P2 u = unit(angle);
            const double slant = std::abs(std::abs(std::remainder(angle, kPi)) - 0.28 * kPi); // about 50 degrees
            for (double reach = 6.0; reach < 130.0; reach += 4.0) {
                const P2 tip = c + u * r, end = c + u * (r + reach);
                const double side = u.x >= 0.0 ? 1.0 : -1.0;
                const P2 text = end + P2{side * (0.5 * w + 1.0 + (n.type == AnnotationType::Dimension ? 0.0 : 3.0)), 0.0};
                Box2 box;
                box.add(text - P2{0.5 * w + 0.5, 0.35 * h + 0.5 * (tall - 1.6 * h)});
                box.add(text + P2{0.5 * w + 0.5, 1.4 * h + 0.5 * (tall - 1.6 * h)});
                double cost = reach + 12.0 * slant + aside;
                cost += sketch::length(away) > 1e-6 ? 8.0 * (1.0 - sketch::dot(u, sketch::normalized(away))) : 0.0;
                if (cost >= best) {
                    break;
                }
                cost += textCost(box, outline);
                if (cost < best) {
                    cost += leaderCost(tip, end);
                }
                if (cost < best) {
                    best = cost;
                    at = text;
                }
            }
        }
        n.place = at - originOf(m_sheet, n);
        return best;
    }

    double putAngle(Annotation& n) const {
        const View* view = m_sheet.view(n.view);
        const AnchorGeometry *a = n.geometry[0].get(), *b = n.geometry[1].get();
        if (!view || !a || !b || !a->curve || !b->curve) {
            return 0.0;
        }
        const P2 u = sketch::normalized(a->curve->b - a->curve->a), v = sketch::normalized(b->curve->b - b->curve->a);
        const double d = sketch::cross(u, v);
        if (std::abs(d) < 1e-9) {
            return 0.0;
        }
        const P2 corner = view->toSheet(a->curve->a + u * (sketch::cross(b->curve->a - a->curve->a, v) / d));
        // The corner between the two edges themselves.
        const P2 p = sketch::normalized(view->toSheet(a->curve->at(0.5)) - corner), q = sketch::normalized(view->toSheet(b->curve->at(0.5)) - corner);
        const P2 bisector = sketch::normalized(p + q);
        const double h = height(n), w = width(n);
        double best = 1e300;
        for (const double sign : {1.0, -1.0}) { // or the one across from it
            for (double reach = 12.0; reach < 60.0; reach += 3.0) {
                const P2 text = corner + bisector * (sign * reach);
                Box2 box;
                box.add(text - P2{0.5 * w, 0.5 * h});
                box.add(text + P2{0.5 * w, 1.4 * h});
                const double cost = reach + (sign < 0.0 ? 15.0 : 0.0) + textCost(box, Box2{});
                if (cost < best) {
                    best = cost;
                    n.place = text - originOf(m_sheet, n);
                }
            }
        }
        return best;
    }

    // Beside the title block if there is room, else as near to it as there is.
    double putNote(Annotation& n) const {
        const View* view = m_sheet.view(n.view);
        const double h = height(n), w = width(n);
        const double tall = 1.6 * h * static_cast<double>(textOf(m_model, m_sheet, n).count(QLatin1Char('\n'))) + h;
        const P2 wanted = m_title.isEmpty() ? P2{m_area.x0 + 0.5 * w + 5.0, m_area.y0 + 0.5 * tall + 5.0}
                                            : P2{m_title.x0 - 0.5 * w - 5.0, m_area.y0 + 0.5 * tall + 5.0};
        double best = 1e300;
        P2 at = wanted;
        for (double y = m_area.y0 + 0.5 * tall + 3.0; y < m_area.y1 - 0.5 * tall; y += 5.0) {
            for (double x = m_area.x0 + 0.5 * w + 3.0; x < m_area.x1 - 0.5 * w; x += 5.0) {
                double cost = sketch::length(P2{x, y} - wanted);
                if (cost >= best) {
                    continue;
                }
                Box2 box;
                box.add(P2{x - 0.5 * w - 3.0, y - 0.5 * tall - 3.0});
                box.add(P2{x + 0.5 * w + 3.0, y + 0.5 * tall + 3.0});
                cost += textCost(box, Box2{});
                if (cost < best) {
                    best = cost;
                    at = {x, y};
                }
            }
        }
        n.place = view ? at - originOf(m_sheet, n) : at;
        return best >= 1000.0 ? best : 0.0; // how far off it is does not matter
    }

    const DrawingModel& m_model;
    Sheet& m_sheet;
    Style m_style;
    std::set<QUuid> m_wanted;
    Box2 m_area, m_title;
    Obstacles m_obstacles;
};

} // namespace

void arrangeLinear(const DrawingModel& model, Sheet& sheet, const QUuid& view, const std::vector<QUuid>& ids) {
    View* v = sheet.view(view);
    if (!v || !v->projection || v->box().isEmpty()) {
        return;
    }
    if (v->kind == ViewKind::Harness) {
        Beside(model, sheet, *v, ids).run();
    } else {
        Lanes(model, sheet, *v).run(ids);
    }
}

double arrangeLeaders(const DrawingModel& model, Sheet& sheet, const std::vector<QUuid>& ids) {
    return Leaders(model, sheet, ids).run();
}

void arrange(const DrawingModel& model, Sheet& sheet, const std::vector<QUuid>& ids) {
    for (const View& v : sheet.views) {
        arrangeLinear(model, sheet, v.id, ids);
    }
    arrangeLeaders(model, sheet, ids);
}

void arrangeBalloons(const DrawingModel& model, Sheet& sheet, const QUuid& id, const std::vector<QUuid>& ids) {
    const View* view = sheet.view(id);
    if (!view) {
        return;
    }
    const Box2 box = view->box();
    const P2 middle = box.middle();
    struct Placed {
        Annotation* n;
        double angle;
    };
    std::vector<Placed> balloons;
    const std::set<QUuid> wanted(ids.begin(), ids.end());
    for (Annotation& n : sheet.annotations) {
        if (wanted.contains(n.id)) {
            const P2 d = originOf(sheet, n) - middle;
            balloons.push_back({&n, std::atan2(d.y, d.x)});
        }
    }
    if (balloons.empty()) {
        return;
    }
    std::sort(balloons.begin(), balloons.end(), [](const Placed& a, const Placed& b) { return a.angle > b.angle; });
    // Round the outline, each at least a balloon's width from the next, near its own direction.
    const double gap = 4.0 * styleFor(model.standard).text;
    const double rx = 0.5 * box.width() + 16.0, ry = 0.5 * box.height() + 16.0;
    const double around = 2.0 * (rx + ry) * 0.8, step = std::min(2.0 * kPi * gap / around, 2.0 * kPi / static_cast<double>(balloons.size()));
    for (int round = 0; round < 60; ++round) { // push neighbours apart until none are too near
        bool moved = false;
        for (size_t i = 0; i < balloons.size() && balloons.size() > 1; ++i) {
            Placed &a = balloons[i], &b = balloons[(i + 1) % balloons.size()];
            const double apart = a.angle - b.angle + (i + 1 == balloons.size() ? 2.0 * kPi : 0.0);
            if (apart < step - 1e-6) {
                const double by = 0.5 * (step - apart) + 1e-6;
                a.angle += by;
                b.angle -= by;
                moved = true;
            }
        }
        if (!moved) {
            break;
        }
    }
    // Clear of the sheet's border and of what else is on it, as near to that place as it goes.
    const SheetFormat format = formatOf(model, sheet);
    std::vector<Box2> taken;
    if (!format.title.isEmpty()) {
        taken.push_back(format.title);
    }
    for (const View& v : sheet.views) {
        if (v.id != id && v.projection) {
            taken.push_back(v.box());
        }
    }
    for (const Annotation& n : sheet.annotations) {
        if (!wanted.contains(n.id)) {
            for (const Item& item : itemsOf(model, sheet, n)) {
                if (n.type == AnnotationType::Table || std::holds_alternative<Label>(item.shape)) {
                    taken.push_back(item.box());
                }
            }
        }
    }
    for (const Item& item : itemsOf(model, sheet, *view)) {
        if (std::holds_alternative<Label>(item.shape)) {
            taken.push_back(item.box());
        }
    }
    const double radius = 2.0 * styleFor(model.standard).text;
    const auto passes = [](P2 a, P2 b, const Box2& box) {
        bool inside = false;
        for (int i = 0; i <= 40 && !inside; ++i) {
            inside = box.contains(a + (b - a) * (i / 40.0));
        }
        return inside;
    };
    std::vector<std::pair<P2, P2>> leaders;
    for (const Placed& b : balloons) {
        const P2 tip = originOf(sheet, *b.n);
        // An item counted by length has it written beside the circle.
        const QString length = textOf(model, sheet, *b.n).section(QLatin1Char('\n'), 1);
        const double text = b.n->textHeight > 0.0 ? b.n->textHeight : styleFor(model.standard).text;
        const double half = 0.5 * textWidth(length, text);
        double least = 1e300;
        Box2 where;
        P2 centre;
        for (const double out : {0.0, -5.0, 6.0, 12.0}) {
            for (int turn = -12; turn <= 12; ++turn) {
                const P2 u = unit(b.angle + turn * kPi / 24.0);
                const double t = std::min((rx + out) / std::max(std::abs(u.x), 1e-9), (ry + out) / std::max(std::abs(u.y), 1e-9));
                const P2 at = middle + u * t;
                Box2 own;
                own.add(at);
                own = own.grown(radius);
                if (!length.isEmpty()) {
                    const P2 base = balloonLengthAt(at, radius, tip, text);
                    own.add(base - P2{half, 0.0});
                    own.add(base + P2{half, text});
                }
                double cost = std::abs(turn) + 0.3 * std::abs(out);
                if (!format.area.isEmpty() && !format.area.contains(own)) {
                    cost += 1000.0;
                }
                for (const Box2& t2 : taken) {
                    cost += t2.overlaps(own) ? 100.0 : passes(at, tip, t2) ? 30.0 : 0.0;
                }
                for (const auto& [from, to] : leaders) {
                    const double side = sketch::cross(to - from, at - from) * sketch::cross(to - from, tip - from);
                    const double other = sketch::cross(tip - at, from - at) * sketch::cross(tip - at, to - at);
                    cost += side < 0.0 && other < 0.0 ? 30.0 : 0.0; // they cross
                }
                if (cost < least) {
                    least = cost;
                    where = own;
                    centre = at;
                }
            }
        }
        taken.push_back(where);
        leaders.emplace_back(centre, tip);
        b.n->place = centre - tip;
    }
}

QStringList offPaper(const DrawingModel& model, const Sheet& sheet) {
    constexpr double kLeast = 1.0; // mm: how wide a text is drawn is not known better than that
    Box2 paper;
    paper.add(P2{-kLeast, -kLeast});
    paper.add(P2{sheet.width() + kLeast, sheet.height() + kLeast});
    QStringList off;
    for (const View& v : sheet.views) {
        if (const Box2 box = v.box(); !box.isEmpty() && !paper.contains(box)) {
            off << v.name;
        }
    }
    for (const Annotation& n : sheet.annotations) {
        Box2 box;
        for (const Item& item : itemsOf(model, sheet, n)) {
            box.add(item.box());
        }
        if (box.isEmpty() || paper.contains(box)) {
            continue;
        }
        QString text = textOf(model, sheet, n).simplified();
        if (text.size() > 40) {
            text = text.left(39) + QChar(0x2026);
        }
        switch (n.type) {
        case AnnotationType::Note: off << QObject::tr("the note \"%1\"").arg(text); break;
        case AnnotationType::Table: off << QObject::tr("a table"); break;
        case AnnotationType::Dimension: off << QObject::tr("the dimension %1").arg(text); break;
        default: off << (text.isEmpty() ? QObject::tr("an annotation") : QObject::tr("the annotation \"%1\"").arg(text)); break;
        }
    }
    return off;
}

Box2 takenBy(const DrawingModel& model, const Sheet& sheet, const View& view) {
    Box2 box = view.box();
    for (const Item& item : itemsOf(model, sheet, view)) {
        // What belongs to its parent (the cutting line, the detail's circle) does not count.
        const Box2 b = item.box();
        if (view.kind != ViewKind::Section && view.kind != ViewKind::Detail) {
            box.add(b);
        } else if (std::holds_alternative<Label>(item.shape) && std::get<Label>(item.shape).text.size() > 3) {
            box.add(b); // the caption
        }
    }
    for (const View& child : sheet.views) {
        if (child.parent == view.id && (child.kind == ViewKind::Section || child.kind == ViewKind::Detail)) {
            for (const Item& item : itemsOf(model, sheet, child)) {
                if (item.layer == Layer::Centre || item.layer == Layer::Cutting) {
                    const Label* l = std::get_if<Label>(&item.shape);
                    if (!l || l->text.size() <= 3) {
                        box.add(item.box());
                    }
                }
            }
        }
    }
    for (const Annotation& n : sheet.annotations) {
        if (n.view == view.id && n.type != AnnotationType::Table) { // a table has its own place
            for (const Item& item : itemsOf(model, sheet, n)) {
                box.add(item.box());
            }
        }
    }
    return box;
}

} // namespace bl::drawing
