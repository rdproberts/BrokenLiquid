#include "doc/FindPins.h"

#include "kernel/Naming.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Circ.hxx>
#include <gp_Pln.hxx>

#include <QObject>

#include <algorithm>
#include <cmath>
#include <map>
#include <numeric>
#include <set>
#include <stdexcept>

namespace bl::doc {
namespace {

// Recognition tolerances only. Never round the positions used to attach wires.
constexpr double tolerance = 1e-4;
using End = PinEnd;

std::optional<End> endOf(const TopoDS_Wire& wire, gp_Dir out, bool hole) {
    std::vector<gp_Pnt> corners;
    std::optional<gp_Circ> circle;
    double angle = 0;
    for (BRepTools_WireExplorer it(wire); it.More(); it.Next()) {
        BRepAdaptor_Curve curve(it.Current());
        if (curve.GetType() == GeomAbs_Circle && corners.empty()) {
            const auto c = curve.Circle();
            if (circle && (circle->Location().Distance(c.Location()) > tolerance ||
                           std::abs(circle->Radius() - c.Radius()) > tolerance)) return {};
            circle = c;
            angle += curve.LastParameter() - curve.FirstParameter();
        } else if (curve.GetType() == GeomAbs_Line && !circle && corners.size() < 4) {
            corners.push_back(curve.Value(it.Current().Orientation() == TopAbs_REVERSED
                                             ? curve.LastParameter() : curve.FirstParameter()));
        } else return {};
    }
    if (circle && std::abs(angle - 2 * std::acos(-1.0)) < tolerance)
        return End{circle->Location(), out, 2 * circle->Radius(), 2 * circle->Radius(), true, hole};
    if (corners.size() != 4) return {};
    const auto side = [&](int a, int b) { return corners[size_t(a)].Distance(corners[size_t(b)]); };
    const double a = side(0, 1), b = side(1, 2);
    if (std::min(a, b) < tolerance || std::abs(side(2, 3) - a) > tolerance || std::abs(side(3, 0) - b) > tolerance ||
        std::abs(side(0, 2) - side(1, 3)) > tolerance) return {};
    return End{gp_Pnt((corners[0].XYZ() + corners[2].XYZ()) * 0.5), out, std::min(a, b), std::max(a, b),
               false, hole, gp_Dir(gp_Vec(corners[1], corners[a > b ? 0 : 2]))};
}

std::vector<End> endsOf(const BuildState& state) {
    std::vector<End> ends;
    for (const auto& body : state.bodies) {
        for (TopExp_Explorer it(body.shape.shape, TopAbs_FACE); it.More(); it.Next()) {
            const auto& face = TopoDS::Face(it.Current());
            try {
                BRepAdaptor_Surface s(face);
                if (s.GetType() != GeomAbs_Plane) continue;
                const auto out = kernel::planeOfFace(face)->Axis().Direction(); // out of the material
                auto outside = BRepTools::OuterWire(face);
                for (TopExp_Explorer w(face, TopAbs_WIRE); w.More(); w.Next()) {
                    auto end = endOf(TopoDS::Wire(w.Current()), out, !outside.IsSame(w.Current()));
                    if (end && end->size > tolerance) ends.push_back(*end);
                }
            } catch (const Standard_Failure&) {
                // One broken loop in an imported solid need not hide the other pins.
            }
        }
    }
    return ends;
}

gp_Dir acrossFace(gp_Dir out) {
    const auto along = std::abs(out.X()) < 0.9 ? gp::DX() : gp::DY();
    return out.Crossed(along).Crossed(out);
}

double project(const gp_Pnt& p, const gp_Dir& dir) { return p.XYZ().Dot(dir.XYZ()); }

// A ring can also have a pin in the middle. Count from the top, clockwise.
bool around(PinGroup& group, const std::vector<gp_Pnt>& points, gp_Dir right) {
    if (points.size() < 5) return false;
    gp_XYZ sum(0, 0, 0);
    for (auto p : points) sum += p.XYZ();
    gp_Pnt centre(sum / double(points.size()));
    double radius = 0;
    for (auto p : points) radius = std::max(radius, centre.Distance(p));
    if (radius < tolerance) return false;
    const auto angle = [&](gp_Pnt p) {
        auto v = gp_Pnt(p.XYZ() - centre.XYZ());
        if (centre.Distance(p) < 0.03 * radius) return 7.0;
        auto a = std::atan2(project(v, right), project(v, group.up));
        return a < -1e-6 ? a + 2 * std::acos(-1.0) : a;
    };
    auto sorted = points;
    for (auto p : points) {
        auto r = centre.Distance(p);
        if (r > 0.03 * radius && r < 0.97 * radius) return false;
    }
    std::ranges::sort(sorted, {}, angle);
    group.ring = true;
    group.pitch = sorted.front().Distance(sorted[1]);
    group.columns = int(sorted.size());
    for (int i = 0; i < group.columns; ++i) group.ends.push_back({sorted[i], 0, i});
    return true;
}

PinGroup layout(const End& sample, const std::vector<gp_Pnt>& points, double pitch) {
    PinGroup group;
    group.pitch = pitch;
    group.out = sample.out;
    group.round = sample.round;
    group.hole = sample.hole;
    group.size = sample.size;
    auto right = acrossFace(sample.out);
    group.up = sample.out.Crossed(right);
    if (around(group, points, right)) return group;

    // Average the parallel short links. Prefer the direction closest to horizontal on a square grid.
    gp_Vec sum(0, 0, 0);
    double best = -1;
    gp_Dir chosen = right;
    for (auto& a : points) {
        for (auto& b : points) {
            gp_Vec v(a, b);
            if (v.Magnitude() < tolerance || v.Magnitude() > 1.3 * pitch) continue;
            v -= gp_Vec(sample.out) * v.Dot(sample.out);
            if (v.Magnitude() < tolerance) continue;
            gp_Dir d(v);
            double score = d.Dot(right);
            if (score < -1e-7 || (std::abs(score) <= 1e-7 && d.Dot(group.up) < 0)) continue;
            if (score > best + 0.12) {
                best = score;
                chosen = d;
                sum = v;
            } else if (d.Dot(chosen) > 0.95) sum += v;
        }
    }
    if (sum.Magnitude() > tolerance) right = gp_Dir(sum);
    group.up = sample.out.Crossed(right);

    const auto ranks = [&](gp_Dir axis) {
        std::vector<int> indices(points.size()), result(points.size());
        std::iota(indices.begin(), indices.end(), 0);
        auto position = [&](int i) { return project(points[i], axis); };
        std::ranges::sort(indices, {}, position);
        double last = position(indices.front());
        int rank = 0;
        for (int i : indices) {
            double gap = position(i) - last;
            if (gap > pitch * 0.28) {
                rank += std::max(1, int(std::round(gap / pitch)));
                last = position(i);
            }
            result[i] = rank;
        }
        return result;
    };
    auto rows = ranks(group.up), cols = ranks(right);
    // Rows are counted as they are, however far apart. A gap in a row is a key, and keeps its column.
    const std::set<int> there(rows.begin(), rows.end());
    for (int& row : rows) row = int(std::distance(there.begin(), there.find(row)));
    group.rows = int(there.size());
    group.columns = 1 + std::ranges::max(cols);
    for (size_t i = 0; i < points.size(); ++i) group.ends.push_back({points[i], rows[i], cols[i]});
    std::ranges::sort(group.ends, {}, [](auto& e) { return std::pair{e.row, e.column}; });
    return group;
}

// Connect neighbours within two pitches so an absent key does not divide a row.
// A widely separated bank, even one of the same size, forms a second suggestion.
void groupsOf(const std::vector<End>& bank, std::vector<PinGroup>& groups) {
    if (bank.size() < 2 || bank.size() > kMostPins) return;
    size_t n = bank.size();
    std::vector<double> nearest(n, 1e100);
    const auto distance = [&](size_t i, size_t j) {
        gp_Vec v(bank[i].at, bank[j].at);
        double d = v.Magnitude();
        if (d < tolerance || std::abs(v.Dot(bank[i].out)) > d * 0.18) return 1e100;
        return d;
    };
    for (size_t i = 0; i < n; ++i) {
        for (size_t j = 0; j < i; ++j) {
            double d = distance(i, j);
            nearest[i] = std::min(nearest[i], d);
            nearest[j] = std::min(nearest[j], d);
        }
    }
    std::vector<bool> used(n);
    for (size_t i = 0; i < n; ++i) {
        if (used[i] || nearest[i] >= 1e100) continue;
        used[i] = true;
        std::vector<size_t> queue{i};
        std::vector<gp_Pnt> points;
        std::vector<double> lengths;
        for (size_t k = 0; k < queue.size(); ++k) {
            auto a = queue[k];
            points.push_back(bank[a].at);
            lengths.push_back(nearest[a]);
            for (size_t j = 0; j < n; ++j) {
                if (!used[j] && distance(a, j) <= 2.15 * std::min(nearest[a], nearest[j])) {
                    used[j] = true;
                    queue.push_back(j);
                }
            }
        }
        if (points.size() > 1) {
            std::ranges::sort(lengths);
            groups.push_back(layout(bank[i], points, lengths[lengths.size() / 2]));
        }
    }
}

PointParams place(gp_Pnt p) { return {PointKind::Coordinates, {}, p.X(), p.Y(), p.Z()}; }

} // namespace

bool PinEnd::flat() const { return length > size + tolerance; }

bool PinEnd::sameAs(const PinEnd& e) const {
    return round == e.round && hole == e.hole && std::abs(size - e.size) <= tolerance &&
           std::abs(length - e.length) <= tolerance;
}

std::vector<PinEnd> pinEnds(const BuildState& state) { return endsOf(state); }

std::vector<PinGroup> findPins(const BuildState& state) {
    std::map<std::array<long long, 6>, std::vector<End>> banks;
    auto key = [](double d) { return std::llround(d / tolerance); };
    for (const auto& e : endsOf(state)) {
        if (e.flat()) continue; // the walls and ribs of any housing look the same
        banks[{key(e.out.X()), key(e.out.Y()), key(e.out.Z()), key(e.size), e.round, e.hole}].push_back(e);
    }
    std::vector<PinGroup> groups;
    for (auto& [_, bank] : banks) groupsOf(bank, groups);
    std::ranges::stable_sort(groups, [](const PinGroup& a, const PinGroup& b) {
        if (a.ends.size() != b.ends.size()) return a.ends.size() > b.ends.size();
        return std::tuple{a.out.Z(), a.out.Y(), a.out.X()} > std::tuple{b.out.Z(), b.out.Y(), b.out.X()};
    });
    return groups;
}

ConnectionParams PinGroup::take(const std::vector<int>& omit, bool reverse, PinOrder order) const {
    std::set<int> skip(omit.begin(), omit.end());
    if (skip.size() >= ends.size() || (!skip.empty() && (*skip.begin() < 0 || *skip.rbegin() >= int(ends.size()))))
        throw std::invalid_argument("Keep at least one pin and omit only numbers in this group.");
    ConnectionParams p;
    p.onEnds = true;
    p.perRow = columns;
    p.rows = rows;
    p.order = order;
    p.out = {{}, {out.X(), out.Y(), out.Z()}, reverse};
    p.up = {{}, {up.X(), up.Y(), up.Z()}};
    gp_Pnt first;
    for (int i = 0; i < int(ends.size()); ++i) {
        if (skip.contains(i)) continue;
        const auto& e = ends[i];
        if (p.seats.empty()) {
            first = e.at;
            p.at = place(first);
        }
        const gp_Vec by(first, e.at);
        p.seats.push_back({e.row, e.column, {by.X(), by.Y(), by.Z()}});
        p.corner = place(e.at);
    }
    return p;
}

bool measurePins(ConnectionParams& p, const BuildState& state) {
    if (!p.seats.empty() || pinCount(p) < 2) return false;
    auto grid = connectionOf(p, state);
    if (!grid) return false;
    double pitch = 1e100;
    auto first = grid->axes.Location();
    for (size_t i = 1; i < grid->pins.size(); ++i) pitch = std::min(pitch, first.Distance(grid->pins[i].at));
    auto ends = endsOf(state);
    std::vector<PinSeat> seats;
    std::optional<End> sample;
    for (auto& pin : grid->pins) {
        auto best = ends.end();
        double distance = 0.3 * pitch;
        for (auto it = ends.begin(); it != ends.end(); ++it) {
            if (std::abs(it->out.Dot(grid->axes.Direction())) < 0.99) continue;
            if (sample && !sample->sameAs(*it)) continue;
            double d = it->at.Distance(pin.at);
            if (d < distance) {
                best = it;
                distance = d;
            }
        }
        if (best == ends.end() || (seats.empty() && distance > tolerance)) return false;
        if (!sample) sample = *best;
        gp_Vec by(first, best->at);
        seats.push_back({pin.row, pin.column, {by.X(), by.Y(), by.Z()}});
        ends.erase(best);
    }
    p.seats = std::move(seats);
    p.onEnds = true;
    return true;
}

bool onPinEnds(const ConnectionParams& p, const BuildState& state) {
    const auto built = connectionOf(p, state);
    return built && !built->pins.empty() && missingPins(*built, state).isEmpty();
}

QString missingPins(const BuiltConnection& point, const BuildState& state) {
    if (point.pins.empty()) return {};
    const auto ends = endsOf(state);
    QStringList gone;
    for (const auto& pin : point.pins) {
        if (std::ranges::none_of(ends, [&](auto& e) { return e.at.Distance(pin.at) < tolerance; }))
            gone << pin.number;
    }
    if (gone.empty()) return {};
    return QObject::tr("No pin face or hole at %1. Check the connector or find pins again.").arg(gone.join(", "));
}

} // namespace bl::doc
