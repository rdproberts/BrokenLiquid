#include "kernel/Rails.h"

#include <BRepAdaptor_CompCurve.hxx>
#include <BRepAdaptor_Curve.hxx>
#include <BRepBuilderAPI_FindPlane.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepFill_CompatibleWires.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <BRep_Tool.hxx>
#include <GCPnts_AbscissaPoint.hxx>
#include <GeomAPI_Interpolate.hxx>
#include <GeomAPI_ProjectPointOnCurve.hxx>
#include <Geom_BSplineCurve.hxx>
#include <Geom_Plane.hxx>
#include <NCollection_HArray1.hxx>
#include <NCollection_Sequence.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Vertex.hxx>
#include <gp_Pln.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <optional>

namespace bl::kernel {
namespace {

constexpr double kTouch = 0.01;   // mm: closer than this, a rail touches a profile
constexpr int kAlongSide = 33;    // points a curved side is drawn through

struct Side {
    BRepAdaptor_Curve curve;
    double first = 0.0, last = 0.0;
    bool line = false;
    double length = 0.0;

    // 0 to 1 the way the wire goes
    gp_XYZ at(double s) const { return curve.Value(first + (last - first) * s).XYZ(); }
};

std::vector<Side> sidesOf(const TopoDS_Wire& wire) {
    std::vector<Side> sides;
    for (BRepTools_WireExplorer it(wire); it.More(); it.Next()) {
        Side side{BRepAdaptor_Curve(it.Current())};
        side.first = side.curve.FirstParameter();
        side.last = side.curve.LastParameter();
        if (it.Current().Orientation() == TopAbs_REVERSED) {
            std::swap(side.first, side.last);
        }
        side.line = side.curve.GetType() == GeomAbs_Line;
        side.length = GCPnts_AbscissaPoint::Length(side.curve);
        sides.push_back(std::move(side));
    }
    return sides;
}

// How much each of the profiles counts for the section a part `f` of the way from profile `span` to the next: a
// smooth curve through all of them, straight between two.
std::vector<double> weights(const std::vector<double>& knots, std::size_t span, double f) {
    const std::size_t n = knots.size();
    const double h = knots[span + 1] - knots[span], a = 1.0 - f, b = f;
    std::vector<double> all(n, 0.0);
    for (std::size_t one = 0; one < n; ++one) {
        const auto y = [one](std::size_t i) { return i == one ? 1.0 : 0.0; };
        // The second derivatives of the natural spline that is 1 at this profile and 0 at the others.
        std::vector<double> m(n, 0.0), c(n, 0.0), d(n, 0.0);
        for (std::size_t i = 1; i + 1 < n; ++i) {
            const double h0 = knots[i] - knots[i - 1], h1 = knots[i + 1] - knots[i];
            const double under = 2.0 * (h0 + h1) - h0 * c[i - 1];
            c[i] = h1 / under;
            d[i] = (6.0 * ((y(i + 1) - y(i)) / h1 - (y(i) - y(i - 1)) / h0) - h0 * d[i - 1]) / under;
        }
        for (std::size_t i = n - 1; i-- > 1;) {
            m[i] = d[i] - c[i] * m[i + 1];
        }
        all[one] = a * y(span) + b * y(span + 1) + ((a * a * a - a) * m[span] + (b * b * b - b) * m[span + 1]) * h * h / 6.0;
    }
    return all;
}

// The parameter of the point of a curve closest to `p`.
double nearestOn(const BRepAdaptor_CompCurve& curve, const gp_Pnt& p) {
    constexpr int kSteps = 400;
    const double first = curve.FirstParameter(), last = curve.LastParameter(), step = (last - first) / kSteps;
    double best = first, distance = curve.Value(first).SquareDistance(p);
    for (int i = 1; i <= kSteps; ++i) {
        const double t = first + step * i, d = curve.Value(t).SquareDistance(p);
        if (d < distance) {
            best = t;
            distance = d;
        }
    }
    double low = std::max(first, best - step), high = std::min(last, best + step);
    for (int i = 0; i < 80 && high - low > 1e-12 * std::max(1.0, std::abs(last)); ++i) {
        const double a = low + (high - low) * 0.382, b = low + (high - low) * 0.618;
        (curve.Value(a).SquareDistance(p) < curve.Value(b).SquareDistance(p) ? high : low) =
            curve.Value(a).SquareDistance(p) < curve.Value(b).SquareDistance(p) ? b : a;
    }
    for (const double end : {first, last}) { // exactly there, if it is an end
        if (curve.Value(end).SquareDistance(p) <= curve.Value(0.5 * (low + high)).SquareDistance(p) + 1e-18) {
            return end;
        }
    }
    return 0.5 * (low + high);
}

struct Rail {
    BRepAdaptor_CompCurve curve;
    std::vector<double> t; // where it touches each profile
    std::vector<double> x; // where on the profile: the number of the side and the part of it, 2.5 half way the third
};

// The profiles with their sides matched one to one, in one direction and from one start.
std::vector<TopoDS_Wire> matched(const std::vector<TopoDS_Wire>& profiles) {
    NCollection_Sequence<TopoDS_Shape> all;
    for (const TopoDS_Wire& w : profiles) {
        all.Append(w);
    }
    BRepFill_CompatibleWires op(all);
    op.Perform();
    std::vector<TopoDS_Wire> out;
    if (op.IsDone()) {
        for (int i = 1; i <= op.Shape().Length(); ++i) {
            out.push_back(TopoDS::Wire(op.Shape()(i)));
        }
    }
    return out;
}

struct Loft {
    std::vector<std::vector<Side>> profiles;
    std::vector<std::optional<gp_Dir>> normals;
    std::vector<double> knots;
    std::vector<Rail> rails;
    bool closed = false;

    std::size_t sides() const { return profiles.front().size(); }
};

gp_XYZ centreOf(const std::vector<Side>& sides) {
    gp_XYZ sum(0, 0, 0);
    double length = 0.0;
    for (const Side& s : sides) {
        constexpr int kSteps = 16;
        for (int i = 0; i < kSteps; ++i) {
            sum += s.at((i + 0.5) / kSteps) * (s.length / kSteps);
        }
        length += s.length;
    }
    return length > 0.0 ? sum / length : sum;
}

// One section between profiles: the profiles mixed, and moved onto the rails.
class Station {
public:
    Station(const Loft& loft, std::size_t span, double f) : m_loft(loft), m_span(span), m_f(f), m_mix(weights(loft.knots, span, f)) {
        const std::size_t n = loft.sides();
        m_start.assign(n + 1, 0.0);
        for (std::size_t j = 0; j < n; ++j) {
            m_start[j + 1] = m_start[j] + (1.0 - f) * loft.profiles[span][j].length + f * loft.profiles[span + 1][j].length;
        }
        gp_XYZ centre(0, 0, 0);
        for (std::size_t i = 0; i < m_mix.size(); ++i) {
            centre += centreOf(loft.profiles[i]) * m_mix[i];
        }
        gp_Vec along(gp_Pnt(centreOf(loft.profiles[span])), gp_Pnt(centreOf(loft.profiles[span + 1])));
        const auto &a = loft.normals[span], &b = loft.normals[span + 1];
        if (a && b) {
            const gp_Vec mixed = gp_Vec(*a) * (1.0 - f) + gp_Vec(*b) * f;
            if (mixed.Magnitude() > 1e-3) {
                along = mixed;
            }
        }
        for (const Rail& rail : loft.rails) {
            double x = rail.x[span], to = rail.x[span + 1];
            if (loft.closed) { // the shorter way round
                to = x + std::remainder(to - x, static_cast<double>(n));
            }
            x += (to - x) * f;
            if (loft.closed) {
                x = x < 0.0 ? x + static_cast<double>(n) : x >= static_cast<double>(n) ? x - static_cast<double>(n) : x;
            }
            const auto side = std::min(static_cast<std::size_t>(x), n - 1);
            const double t = crossing(rail, centre, along);
            const bool corner = [&] {
                const auto whole = [](double v) { return std::abs(v - std::round(v)) < 1e-9; };
                return whole(rail.x[span]) && whole(rail.x[span + 1]) && whole(x);
            }();
            m_rails.push_back({lengthTo(side, x - static_cast<double>(side)),
                               rail.curve.Value(t).XYZ() - mixed(side, x - static_cast<double>(side)), corner});
        }
        std::sort(m_rails.begin(), m_rails.end(), [](const Held& a, const Held& b) { return a.length < b.length; });
    }

    // The section as a wire; nothing if it cannot be made.
    TopoDS_Wire wire() const {
        const std::size_t n = m_loft.sides();
        std::vector<TopoDS_Vertex> corners;
        for (std::size_t j = 0; j < n; ++j) {
            corners.push_back(BRepBuilderAPI_MakeVertex(gp_Pnt(at(j, 0.0))));
        }
        corners.push_back(m_loft.closed ? corners.front() : BRepBuilderAPI_MakeVertex(gp_Pnt(at(n - 1, 1.0))).Vertex());
        BRepBuilderAPI_MakeWire wire;
        for (std::size_t j = 0; j < n; ++j) {
            if (straight(j)) {
                wire.Add(BRepBuilderAPI_MakeEdge(corners[j], corners[j + 1]).Edge());
                continue;
            }
            const Handle(NCollection_HArray1<gp_Pnt>) points = new NCollection_HArray1<gp_Pnt>(1, kAlongSide);
            const Handle(NCollection_HArray1<double>) places = new NCollection_HArray1<double>(1, kAlongSide);
            for (int k = 0; k < kAlongSide; ++k) {
                const double s = static_cast<double>(k) / (kAlongSide - 1);
                points->SetValue(k + 1, gp_Pnt(at(j, s)));
                places->SetValue(k + 1, s);
            }
            points->SetValue(1, BRep_Tool::Pnt(corners[j]));
            points->SetValue(kAlongSide, BRep_Tool::Pnt(corners[j + 1]));
            GeomAPI_Interpolate curve(points, places, false, 1e-9);
            constexpr double kStep = 1e-4;
            curve.Load(gp_Vec((at(j, kStep) * 4.0 - at(j, 0.0) * 3.0 - at(j, 2 * kStep)) / (2 * kStep)),
                       gp_Vec((at(j, 1.0) * 3.0 - at(j, 1.0 - kStep) * 4.0 + at(j, 1.0 - 2 * kStep)) / (2 * kStep)), false);
            curve.Perform();
            if (!curve.IsDone()) {
                return {};
            }
            // With its parameters: a section of one round side starts and ends at the same corner.
            wire.Add(BRepBuilderAPI_MakeEdge(curve.Curve(), corners[j], corners[j + 1], 0.0, 1.0).Edge());
        }
        return wire.IsDone() ? wire.Wire() : TopoDS_Wire();
    }

private:
    struct Held {
        double length = 0.0; // along the section
        gp_XYZ move;
        bool corner = false;
    };

    gp_XYZ mixed(std::size_t side, double s) const {
        gp_XYZ p(0, 0, 0);
        for (std::size_t i = 0; i < m_mix.size(); ++i) {
            p += m_loft.profiles[i][side].at(s) * m_mix[i];
        }
        return p;
    }

    double lengthTo(std::size_t side, double s) const { return m_start[side] + (m_start[side + 1] - m_start[side]) * s; }

    // Where a rail goes through the plane of the section, or as far along it as the section is.
    double crossing(const Rail& rail, const gp_XYZ& centre, const gp_Vec& along) const {
        double low = rail.t[m_span], high = rail.t[m_span + 1];
        const auto above = [&](double t) { return (rail.curve.Value(t).XYZ() - centre).Dot(along.XYZ()); };
        const double a = above(low), b = above(high);
        if (a * b >= 0.0) {
            return low + (high - low) * m_f;
        }
        for (int i = 0; i < 60; ++i) {
            const double middle = 0.5 * (low + high);
            (above(middle) * a > 0.0 ? low : high) = middle;
        }
        return 0.5 * (low + high);
    }

    bool straightSides(double from, double to) const { // every side between two places on the section
        for (std::size_t j = 0; j < m_loft.sides(); ++j) {
            const double middle = 0.5 * (m_start[j] + m_start[j + 1]);
            const bool between = from < to ? middle > from && middle < to : middle > from || middle < to;
            if (between && !lineEverywhere(j)) {
                return false;
            }
        }
        return true;
    }

    bool lineEverywhere(std::size_t side) const {
        return std::ranges::all_of(m_loft.profiles, [side](const std::vector<Side>& p) { return p[side].line; });
    }

    // The two rails a place lies between and how far it is from the first to the second.
    struct Between {
        const Held *a, *b;
        double part = 0.0;
        bool even = false;
    };
    Between between(double length) const {
        const double all = m_start.back();
        const auto next = std::upper_bound(m_rails.begin(), m_rails.end(), length, [](double l, const Held& h) { return l < h.length; });
        if (m_rails.size() == 1 || (!m_loft.closed && (next == m_rails.begin() || next == m_rails.end()))) {
            const Held& only = next == m_rails.begin() ? m_rails.front() : m_rails.back();
            return {&only, &only, 0.0, true};
        }
        const Held& b = next == m_rails.end() ? m_rails.front() : *next;
        const Held& a = next == m_rails.begin() ? m_rails.back() : *std::prev(next);
        const double stretch = b.length > a.length ? b.length - a.length : b.length - a.length + all;
        const double part = (length >= a.length ? length - a.length : length - a.length + all) / stretch;
        return {&a, &b, std::clamp(part, 0.0, 1.0), a.corner && b.corner && straightSides(a.length, b.length)};
    }

    bool straight(std::size_t side) const {
        const Between middle = between(0.5 * (m_start[side] + m_start[side + 1]));
        return middle.even && lineEverywhere(side) &&
               (middle.a != middle.b || m_loft.closed || m_rails.size() == 1 || wholeSide(side));
    }

    // Beyond the outermost rails of an open section: whether that is so for all of the side.
    bool wholeSide(std::size_t side) const {
        return std::ranges::none_of(m_rails, [&](const Held& h) {
            return h.length > m_start[side] + 1e-9 && h.length < m_start[side + 1] - 1e-9;
        });
    }

    gp_XYZ at(std::size_t side, double s) const {
        const Between where = between(lengthTo(side, s));
        const double part = where.even ? where.part : 0.5 * (1.0 - std::cos(std::numbers::pi * where.part));
        return mixed(side, s) + where.a->move * (1.0 - part) + where.b->move * part;
    }

    const Loft& m_loft;
    std::size_t m_span;
    double m_f;
    std::vector<double> m_mix;
    std::vector<double> m_start; // how far along the section each side starts, and the end
    std::vector<Held> m_rails;
};

std::string number(std::size_t i) { return std::to_string(i + 1); }

} // namespace

std::vector<TopoDS_Wire> sectionsAlong(const std::vector<TopoDS_Wire>& profiles, const std::vector<TopoDS_Wire>& rails,
                                       int steps, std::string* error) {
    const auto refuse = [error](const std::string& why) {
        if (error) {
            *error = why;
        }
        return std::vector<TopoDS_Wire>{};
    };
    const std::vector<TopoDS_Wire> wires = matched(profiles);
    if (wires.size() != profiles.size() || wires.size() < 2) {
        return refuse("the profiles do not match each other: all closed or all open");
    }
    Loft loft;
    loft.closed = wires.front().Closed() || BRep_Tool::IsClosed(wires.front());
    for (const TopoDS_Wire& w : wires) {
        loft.profiles.push_back(sidesOf(w));
        BRepBuilderAPI_FindPlane plane(w);
        loft.normals.push_back(plane.Found() ? std::optional<gp_Dir>(plane.Plane()->Pln().Axis().Direction()) : std::nullopt);
        const gp_XYZ centre = centreOf(loft.profiles.back());
        if (const std::size_t i = loft.profiles.size() - 1; i == 0) {
            loft.knots.push_back(0.0);
        } else {
            loft.knots.push_back(loft.knots.back() + std::max(1e-6, (centre - centreOf(loft.profiles[i - 1])).Modulus()));
        }
        if (loft.profiles.back().size() != loft.profiles.front().size() || loft.profiles.back().empty()) {
            return refuse("the profiles do not match each other");
        }
    }
    // The planes all face the way the loft goes.
    for (std::size_t i = 0; i < loft.normals.size(); ++i) {
        const std::size_t a = i + 1 < loft.normals.size() ? i : i - 1;
        const gp_XYZ way = centreOf(loft.profiles[a + 1]) - centreOf(loft.profiles[a]);
        if (loft.normals[i] && loft.normals[i]->XYZ().Dot(way) < 0.0) {
            loft.normals[i]->Reverse();
        }
    }
    const double around = static_cast<double>(loft.sides());
    for (std::size_t r = 0; r < rails.size(); ++r) {
        Rail rail{BRepAdaptor_CompCurve(rails[r])};
        for (std::size_t i = 0; i < wires.size(); ++i) {
            BRepExtrema_DistShapeShape touch(rails[r], wires[i]);
            if (!touch.IsDone() || touch.NbSolution() == 0 || touch.Value() > kTouch) {
                char far[32];
                std::snprintf(far, sizeof far, "%.3g", touch.IsDone() && touch.NbSolution() > 0 ? touch.Value() : 0.0);
                return refuse("rail " + number(r) + " passes profile " + number(i) + " at a distance of " + far +
                              " mm: it has to touch each profile");
            }
            const gp_Pnt on = touch.PointOnShape2(1);
            rail.t.push_back(nearestOn(rail.curve, on));
            // The place on the profile, a corner exactly if it is one.
            double x = 0.0, closest = 1e300;
            for (std::size_t j = 0; j < loft.sides(); ++j) {
                const Side& side = loft.profiles[i][j];
                double s = 0.0, away = (side.at(0.0) - on.XYZ()).Modulus();
                if (const double end = (side.at(1.0) - on.XYZ()).Modulus(); end < away) {
                    s = 1.0;
                    away = end;
                }
                if (away > 1e-4) {
                    constexpr int kSteps = 64;
                    for (int k = 1; k < kSteps; ++k) {
                        if (const double d = (side.at(static_cast<double>(k) / kSteps) - on.XYZ()).Modulus(); d < away) {
                            away = d;
                            s = static_cast<double>(k) / kSteps;
                        }
                    }
                    double low = std::max(0.0, s - 1.0 / kSteps), high = std::min(1.0, s + 1.0 / kSteps);
                    for (int k = 0; k < 60; ++k) {
                        const double a = low + (high - low) * 0.382, b = low + (high - low) * 0.618;
                        if ((side.at(a) - on.XYZ()).Modulus() < (side.at(b) - on.XYZ()).Modulus()) {
                            high = b;
                        } else {
                            low = a;
                        }
                    }
                    s = 0.5 * (low + high);
                    away = (side.at(s) - on.XYZ()).Modulus();
                }
                if (away < closest - 1e-9) {
                    closest = away;
                    x = static_cast<double>(j) + s;
                }
            }
            rail.x.push_back(loft.closed && x >= around ? x - around : x);
        }
        if (rail.t.back() < rail.t.front()) { // it runs from the last profile to the first: only the order matters
            for (std::size_t i = 1; i < rail.t.size(); ++i) {
                if (rail.t[i] >= rail.t[i - 1]) {
                    return refuse("rail " + number(r) + " does not touch the profiles in their order");
                }
            }
        } else {
            for (std::size_t i = 1; i < rail.t.size(); ++i) {
                if (rail.t[i] <= rail.t[i - 1]) {
                    return refuse("rail " + number(r) + " does not touch the profiles in their order");
                }
            }
        }
        for (std::size_t q = 0; q < loft.rails.size(); ++q) {
            for (std::size_t i = 0; i < rail.x.size(); ++i) {
                if (std::abs(rail.x[i] - loft.rails[q].x[i]) < 1e-6) {
                    return refuse("rails " + number(q) + " and " + number(r) + " touch profile " + number(i) + " at one point");
                }
            }
        }
        loft.rails.push_back(std::move(rail));
    }
    // Seen from the first rail, the others follow in one order at every profile.
    for (std::size_t i = 1; i < wires.size() && loft.rails.size() > 1; ++i) {
        const auto order = [&](std::size_t profile) {
            std::vector<std::size_t> all(loft.rails.size());
            for (std::size_t r = 0; r < all.size(); ++r) {
                all[r] = r;
            }
            const double from = loft.closed ? loft.rails.front().x[profile] : 0.0;
            const auto place = [&](std::size_t r) {
                const double x = loft.rails[r].x[profile] - from;
                return loft.closed && x < 0.0 ? x + around : x;
            };
            std::ranges::sort(all, [&](std::size_t a, std::size_t b) { return place(a) < place(b); });
            return all;
        };
        if (order(i) != order(0)) {
            return refuse("the rails cross between profile 1 and profile " + number(i));
        }
    }
    std::vector<TopoDS_Wire> all;
    for (std::size_t i = 0; i < wires.size(); ++i) {
        all.push_back(wires[i]);
        for (int k = 1; i + 1 < wires.size() && k < steps; ++k) {
            const TopoDS_Wire between = Station(loft, i, static_cast<double>(k) / steps).wire();
            if (between.IsNull()) {
                return refuse("no section could be made between profile " + number(i) + " and the next");
            }
            all.push_back(between);
        }
    }
    return all;
}

double railGap(const TopoDS_Shape& loft, const std::vector<TopoDS_Wire>& profiles, const std::vector<TopoDS_Wire>& rails) {
    double gap = 0.0;
    for (const TopoDS_Wire& wire : rails) {
        const BRepAdaptor_CompCurve rail(wire);
        const auto touching = [&](const TopoDS_Wire& profile) {
            BRepExtrema_DistShapeShape touch(wire, profile);
            return nearestOn(rail, touch.IsDone() && touch.NbSolution() > 0 ? touch.PointOnShape2(1) : rail.Value(rail.FirstParameter()));
        };
        const double from = touching(profiles.front()), to = touching(profiles.back());
        constexpr int kSteps = 21;
        for (int i = 0; i < kSteps; ++i) {
            const TopoDS_Vertex p = BRepBuilderAPI_MakeVertex(rail.Value(from + (to - from) * (i + 0.5) / kSteps));
            if (BRepExtrema_DistShapeShape d(p, loft); d.IsDone()) {
                gap = std::max(gap, d.Value());
            }
        }
    }
    return gap;
}

std::vector<int> liesOn(const TopoDS_Wire& wire, const std::vector<TopoDS_Edge>& edges) {
    std::vector<int> out;
    for (BRepTools_WireExplorer it(wire); it.More(); it.Next()) {
        const BRepAdaptor_Curve curve(it.Current());
        const TopoDS_Vertex p = BRepBuilderAPI_MakeVertex(curve.Value(0.5 * (curve.FirstParameter() + curve.LastParameter())));
        int found = -1;
        double nearest = 1e-3;
        for (std::size_t i = 0; i < edges.size(); ++i) {
            if (BRepExtrema_DistShapeShape d(p, edges[i]); d.IsDone() && d.Value() < nearest) {
                nearest = d.Value();
                found = static_cast<int>(i);
            }
        }
        out.push_back(found);
    }
    return out;
}

} // namespace bl::kernel
