#include "kernel/FaceIntegrals.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepTools.hxx>
#include <BRep_Tool.hxx>
#include <Geom2dAdaptor_Curve.hxx>
#include <Geom2d_Curve.hxx>
#include <Geom2d_Line.hxx>
#include <NCollection_Array1.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Edge.hxx>
#include <gp_Dir2d.hxx>
#include <gp_Lin2d.hxx>
#include <gp_Mat.hxx>
#include <gp_Vec.hxx>
#include <gp_Vec2d.hxx>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace bl::kernel {
namespace {

using Sums = std::array<double, 10>;

struct Rule {
    std::vector<double> at, weight; // on -1 .. 1
};

// Gauss-Legendre with n points.
Rule legendre(int n) {
    Rule rule;
    for (int i = 0; i < n; ++i) {
        double x = std::cos(std::numbers::pi * (i + 0.75) / (n + 0.5)), slope = 1.0;
        for (int step = 0; step < 50; ++step) {
            double p = 1.0, before = 0.0;
            for (int k = 1; k <= n; ++k) {
                const double next = ((2.0 * k - 1.0) * x * p - (k - 1.0) * before) / k;
                before = p;
                p = next;
            }
            slope = n * (x * p - before) / (x * x - 1.0);
            const double by = p / slope;
            x -= by;
            if (std::abs(by) < 1e-15) {
                break;
            }
        }
        rule.at.push_back(x);
        rule.weight.push_back(2.0 / ((1.0 - x * x) * slope * slope));
    }
    return rule;
}

constexpr int kMostPoints = 24;

const Rule& gauss(int n) {
    static const std::vector<Rule> rules = [] {
        std::vector<Rule> all(1);
        for (int k = 1; k <= kMostPoints; ++k) {
            all.push_back(legendre(k));
        }
        return all;
    }();
    return rules[static_cast<size_t>(std::clamp(n, 1, kMostPoints))];
}

// Gauss-Kronrod, 7 of the 15 points of which give an estimate of the error.
constexpr std::array<double, 8> kAt{0.991455371120812639206854697526329, 0.949107912342758524526189684047851,
                                    0.864864423359769072789712788640926, 0.741531185599394439863864773280788,
                                    0.586087235467691130294144691258492, 0.405845151377397166906606412076961,
                                    0.207784955007898467600689403773245, 0.0};
constexpr std::array<double, 8> kFine{0.022935322010529224963732008058970, 0.063092092629978553290700663189204,
                                      0.104790010322250183839876322541518, 0.140653259715525918745189590510238,
                                      0.169004726639267902826583426598550, 0.190350578064785409913256402421014,
                                      0.204432940075298892414161999234649, 0.209482141084727828012999174891714};
constexpr std::array<double, 4> kCoarse{0.129484966168869693270611432679082, 0.279705391489276667901467771423780,
                                        0.381830050505118944950369775488975, 0.417959183673469387755102040816327};

void addTo(Sums& sums, const Sums& more, double times) {
    for (size_t i = 0; i < sums.size(); ++i) {
        sums[i] += times * more[i];
    }
}

// The places between `from` and `to` where the pieces of something meet, and more where a piece is long.
std::vector<double> stretches(const NCollection_Array1<double>& pieces, double from, double to, double longest) {
    std::vector<double> at{from};
    const double tiny = 1e-12 * std::max({1.0, std::abs(from), std::abs(to)});
    const auto reach = [&](double next) {
        const double start = at.back();
        const int parts = longest > 0.0 ? std::max(1, static_cast<int>(std::ceil((next - start) / longest - 1e-9))) : 1;
        for (int i = 1; i <= parts; ++i) {
            at.push_back(start + (next - start) * i / parts);
        }
    };
    for (int i = pieces.Lower(); i <= pieces.Upper(); ++i) {
        if (pieces(i) > at.back() + tiny && pieces(i) < to - tiny) {
            reach(pieces(i));
        }
    }
    reach(to);
    return at;
}

constexpr double kLoose = 1e-6; // edges with a tolerance below this lie on their faces

class FaceIntegral {
public:
    FaceIntegral(const TopoDS_Face& face, bool volume, const gp_Pnt& about, double size)
        : m_face(TopoDS::Face(face.Oriented(TopAbs_FORWARD))), m_surface(m_face, false), m_volume(volume), m_about(about.XYZ()) {
        double u0 = 0.0, u1 = 0.0, v0 = 0.0, v1 = 0.0;
        BRepTools::UVBounds(m_face, u0, u1, v0, v1);
        NCollection_Array1<double> u(1, m_surface.NbUIntervals(GeomAbs_CN) + 1), v(1, m_surface.NbVIntervals(GeomAbs_CN) + 1);
        m_surface.UIntervals(u, GeomAbs_CN);
        m_surface.VIntervals(v, GeomAbs_CN);
        const GeomAbs_SurfaceType type = m_surface.GetType();
        const bool turned = type == GeomAbs_Cylinder || type == GeomAbs_Cone || type == GeomAbs_Sphere || type == GeomAbs_Torus ||
                            type == GeomAbs_SurfaceOfRevolution;
        constexpr double kQuarter = std::numbers::pi / 2.0;
        const std::vector<double> us = stretches(u, u0, u1, turned ? kQuarter : 0.0);
        const std::vector<double> vs = stretches(v, v0, v1, type == GeomAbs_Sphere || type == GeomAbs_Torus ? kQuarter : 0.0);
        // Across the face the way it has fewer pieces, along its outline the other way.
        m_swapped = us.size() > vs.size();
        m_across = m_swapped ? vs : us;
        m_along = m_swapped ? us : vs;
        m_points = points(type);
        m_widest = size / 100.0;
        // Millionths of a thousandth of the box round the whole, moments accordingly.
        const double most = 1e-9 * (volume ? size * size * size : size * size);
        for (size_t i = 0; i < m_allowed.size(); ++i) {
            m_allowed[i] = most * (i == 0 ? 1.0 : i < 4 ? size : size * size);
        }
        if (uneven(type)) {
            refineAcross();
        }
    }

    Sums run() {
        Sums sums{};
        bool outlined = false;
        std::vector<gp_XY> starts, ends;
        for (TopExp_Explorer it(m_face, TopAbs_EDGE); it.More(); it.Next()) {
            const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
            if (edge.Orientation() != TopAbs_FORWARD && edge.Orientation() != TopAbs_REVERSED) {
                continue;
            }
            outlined = true;
            double first = 0.0, last = 0.0;
            const Handle(Geom2d_Curve) curve = BRep_Tool::CurveOnSurface(edge, m_face, first, last);
            if (!curve.IsNull()) {
                const bool back = edge.Orientation() == TopAbs_REVERSED;
                alongEdge(Geom2dAdaptor_Curve(curve, first, last), back ? -1.0 : 1.0, sums);
                starts.push_back(curve->Value(back ? last : first).XY());
                ends.push_back(curve->Value(back ? first : last).XY());
            }
        }
        closeCorners(starts, ends, sums);
        if (!outlined) { // the whole surface
            for (size_t i = 0; i + 1 < m_along.size(); ++i) {
                adaptive([this](double b, Sums& value) { inner(m_across.back(), b, value); }, m_along[i], m_along[i + 1], 0, sums);
            }
        }
        if (outlined && m_swapped) { // the outline runs the other way round then
            for (double& s : sums) {
                s = -s;
            }
        }
        return sums;
    }

    Sums gaps() const {
        Sums sums{};
        for (TopExp_Explorer it(m_face, TopAbs_EDGE); it.More(); it.Next()) {
            const TopoDS_Edge& edge = TopoDS::Edge(it.Current());
            if ((edge.Orientation() != TopAbs_FORWARD && edge.Orientation() != TopAbs_REVERSED) || BRep_Tool::Degenerated(edge) ||
                BRep_Tool::Tolerance(edge) < kLoose || BRep_Tool::Tolerance(edge) > m_widest || !BRep_Tool::SameParameter(edge)) {
                continue;
            }
            double first = 0.0, last = 0.0;
            const Handle(Geom2d_Curve) rim = BRep_Tool::CurveOnSurface(edge, m_face, first, last);
            if (rim.IsNull()) {
                continue;
            }
            const BRepAdaptor_Curve curve(edge);
            const double sign = edge.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0;
            const auto value = [&](double t, Sums& out) {
                gp_Pnt2d uv;
                gp_Vec2d along;
                rim->D1(t, uv, along);
                gp_Pnt onFace, onEdge;
                gp_Vec du, dv, edgeWay;
                m_surface.D1(uv.X(), uv.Y(), onFace, du, dv);
                curve.D1(t, onEdge, edgeWay);
                const gp_Vec faceWay = du * along.X() + dv * along.Y(), across(onFace, onEdge);
                const Rule& rule = gauss(4);
                for (size_t k = 0; k < rule.at.size(); ++k) {
                    const double s = (1.0 + rule.at[k]) / 2.0;
                    const gp_Vec way = faceWay * (1.0 - s) + edgeWay * s;
                    piece(onFace.XYZ() + across.XYZ() * s - m_about, across.Crossed(way).XYZ(), sign * rule.weight[k] / 2.0, out);
                }
            };
            NCollection_Array1<double> pieces(1, curve.NbIntervals(GeomAbs_C1) + 1);
            curve.Intervals(pieces, GeomAbs_C1);
            const std::vector<double> stops = stretches(pieces, first, last, 0.0);
            for (size_t i = 0; i + 1 < stops.size(); ++i) {
                adaptive(value, stops[i], stops[i + 1], 0, sums);
            }
        }
        return sums;
    }

private:
    // Surfaces that a number of points does not settle: a sharp conic or a sphere scaled flat turns most of
    // its way within a small part of a piece.
    bool uneven(GeomAbs_SurfaceType type) const {
        switch (type) {
        case GeomAbs_Plane:
        case GeomAbs_Cylinder:
        case GeomAbs_Cone:
        case GeomAbs_Sphere:
        case GeomAbs_Torus: return false;
        case GeomAbs_BSplineSurface:
        case GeomAbs_BezierSurface: return m_surface.IsURational() || m_surface.IsVRational();
        case GeomAbs_SurfaceOfExtrusion: return !m_swapped; // straight the other way
        default: return true;
        }
    }

    // Halves the pieces across the face until halving them once more changes nothing.
    void refineAcross() {
        constexpr int kMostHalvings = 10;
        const double from = m_along.front(), to = m_along.back(), width = to - from;
        if (!(width > 0.0)) {
            return;
        }
        std::vector<double> places;
        for (const double part : {0.03, 0.27, 0.5, 0.77, 0.98}) {
            places.push_back(from + part * width);
        }
        const auto sumOf = [&](double a, double b, double along) {
            Sums sums{};
            across(a, b, along, sums);
            return sums;
        };
        std::vector<double> out{m_across.front()};
        const auto split = [&](const auto& self, double a, double b, int depth) -> void {
            const double middle = (a + b) / 2.0;
            bool good = true;
            for (size_t i = 0; i < places.size() && good && depth < kMostHalvings; ++i) {
                const Sums whole = sumOf(a, b, places[i]);
                Sums halves = sumOf(a, middle, places[i]);
                addTo(halves, sumOf(middle, b, places[i]), 1.0);
                for (size_t k = 0; k < whole.size() && good; ++k) {
                    good = std::abs(whole[k] - halves[k]) * width <= m_allowed[k];
                }
            }
            if (good) {
                out.push_back(b);
                return;
            }
            self(self, a, middle, depth + 1);
            self(self, middle, b, depth + 1);
        };
        for (size_t i = 0; i + 1 < m_across.size(); ++i) {
            split(split, m_across[i], m_across[i + 1], 0);
        }
        m_across = std::move(out);
    }

    // As many points across a piece as its polynomials need, up to the second moments.
    int points(GeomAbs_SurfaceType type) const {
        int degree = 0;
        bool rational = false;
        if (type == GeomAbs_Plane) {
            degree = 1;
        } else if (type == GeomAbs_BSplineSurface || type == GeomAbs_BezierSurface) {
            degree = m_swapped ? m_surface.VDegree() : m_surface.UDegree();
            rational = m_surface.IsURational() || m_surface.IsVRational();
        } else if (type == GeomAbs_SurfaceOfExtrusion && m_swapped) {
            degree = 1; // straight
        } else if ((type == GeomAbs_Cylinder || type == GeomAbs_Cone) && m_swapped) {
            degree = 1;
        } else {
            return 14;
        }
        return std::clamp((5 * degree + 1) / 2 + (rational ? 5 : 0) + (m_volume ? 1 : 5), 3, kMostPoints);
    }

    void at(double a, double b, double times, Sums& sums) const {
        gp_Pnt p;
        gp_Vec du, dv;
        m_surface.D1(m_swapped ? b : a, m_swapped ? a : b, p, du, dv);
        piece(p.XYZ() - m_about, du.XYZ().Crossed(dv.XYZ()), times, sums);
    }

    // A bit of surface at `r`, `n` its area along its normal.
    void piece(const gp_XYZ& r, const gp_XYZ& n, double times, Sums& sums) const {
        double one = times, first = times, second = times;
        if (m_volume) { // cones from the point it is about
            const double d = r.Dot(n) * times;
            one = d / 3.0;
            first = d / 4.0;
            second = d / 5.0;
        } else {
            one = first = second = n.Modulus() * times;
        }
        sums[0] += one;
        sums[1] += first * r.X();
        sums[2] += first * r.Y();
        sums[3] += first * r.Z();
        sums[4] += second * r.X() * r.X();
        sums[5] += second * r.Y() * r.Y();
        sums[6] += second * r.Z() * r.Z();
        sums[7] += second * r.X() * r.Y();
        sums[8] += second * r.X() * r.Z();
        sums[9] += second * r.Y() * r.Z();
    }

    // One piece across the face, or a part of one.
    void across(double from, double to, double b, Sums& sums) const {
        const Rule& rule = gauss(m_points);
        const double half = (to - from) / 2.0, middle = (from + to) / 2.0;
        if (half == 0.0) {
            return;
        }
        for (size_t k = 0; k < rule.at.size(); ++k) {
            at(middle + half * rule.at[k], b, half * rule.weight[k], sums);
        }
    }

    // From the side of the face across it to `a`.
    void inner(double a, double b, Sums& sums) const {
        for (size_t i = 0; i + 1 < m_across.size(); ++i) {
            const bool last = i + 2 == m_across.size();
            if (a <= m_across[i + 1] || last) {
                across(m_across[i], a, b, sums);
                return;
            }
            across(m_across[i], m_across[i + 1], b, sums);
        }
    }

    template <class Function>
    void adaptive(const Function& f, double from, double to, int depth, Sums& sums) const {
        const double half = (to - from) / 2.0, middle = (from + to) / 2.0;
        Sums fine{}, coarse{};
        for (size_t k = 0; k < kAt.size(); ++k) {
            for (const double side : {-1.0, 1.0}) {
                Sums value{};
                f(middle + side * half * kAt[k], value);
                addTo(fine, value, half * kFine[k]);
                if (k % 2 == 1) {
                    addTo(coarse, value, half * kCoarse[k / 2]);
                }
                if (k + 1 == kAt.size()) {
                    break; // the middle, once
                }
            }
        }
        bool good = true;
        for (size_t i = 0; i < fine.size(); ++i) {
            good = good && std::abs(fine[i] - coarse[i]) <= m_allowed[i];
        }
        constexpr int kDeepest = 9;
        if (good || depth >= kDeepest) {
            addTo(sums, fine, 1.0);
            return;
        }
        adaptive(f, from, middle, depth + 1, sums);
        adaptive(f, middle, to, depth + 1, sums);
    }

    // Where rounds meet, one edge can end a hundredth of a millimetre from where the next begins. The outline
    // goes straight across there: left open, the whole width of the face would count for that hundredth.
    void closeCorners(std::vector<gp_XY>& starts, const std::vector<gp_XY>& ends, Sums& sums) const {
        const auto placeOf = [this](const gp_XY& p) { return m_surface.Value(p.X(), p.Y()); };
        for (const gp_XY& end : ends) {
            const auto next = std::min_element(starts.begin(), starts.end(), [&end](const gp_XY& a, const gp_XY& b) {
                return (a - end).SquareModulus() < (b - end).SquareModulus();
            });
            const gp_XY start = *next;
            *next = starts.back();
            starts.pop_back();
            const double by = (start - end).Modulus();
            if (by > 1e-9 && placeOf(end).Distance(placeOf(start)) < m_widest) {
                alongEdge(Geom2dAdaptor_Curve(new Geom2d_Line(end, gp_Dir2d(start - end)), 0.0, by), 1.0, sums);
            }
        }
    }

    void alongEdge(const Geom2dAdaptor_Curve& curve, double sign, Sums& sums) const {
        const double first = curve.FirstParameter(), last = curve.LastParameter();
        const auto alongOf = [this](const gp_XY& p) { return m_swapped ? p.X() : p.Y(); };
        const auto acrossOf = [this](const gp_XY& p) { return m_swapped ? p.Y() : p.X(); };
        NCollection_Array1<double> pieces(1, curve.NbIntervals(GeomAbs_CN) + 1);
        curve.Intervals(pieces, GeomAbs_CN);
        std::vector<double> stops = stretches(pieces, first, last, curve.GetType() == GeomAbs_Circle ? std::numbers::pi / 2.0 : 0.0);
        if (curve.GetType() == GeomAbs_Line) {
            const double slope = alongOf(curve.Line().Direction().XY());
            if (std::abs(slope) < 1e-14) {
                return; // straight across
            }
            const double start = alongOf(curve.Value(first).XY());
            for (const double b : m_along) {
                const double t = first + (b - start) / slope;
                if (t > first && t < last) {
                    stops.push_back(t);
                }
            }
            std::sort(stops.begin(), stops.end());
        }
        const auto value = [&](double t, Sums& out) {
            gp_Pnt2d p;
            gp_Vec2d d;
            curve.D1(t, p, d);
            const double turn = sign * alongOf(d.XY());
            if (turn == 0.0) {
                return;
            }
            Sums width{};
            inner(acrossOf(p.XY()), alongOf(p.XY()), width);
            addTo(out, width, turn);
        };
        for (size_t i = 0; i + 1 < stops.size(); ++i) {
            if (stops[i + 1] > stops[i]) {
                adaptive(value, stops[i], stops[i + 1], 0, sums);
            }
        }
    }

    TopoDS_Face m_face;
    BRepAdaptor_Surface m_surface;
    bool m_volume;
    gp_XYZ m_about;
    bool m_swapped = false; // across is v and along is u
    std::vector<double> m_across, m_along;
    int m_points = 14;
    double m_widest = 0.0; // an edge farther off its face than this was put there wrongly, and there is no gap
    Sums m_allowed{};
};

class Properties : public GProp_GProps {
public:
    Properties(const gp_Pnt& about, const Sums& s) : GProp_GProps(about) {
        dim = s[0];
        if (std::abs(dim) > 1e-30) {
            g = gp_Pnt(s[1] / dim, s[2] / dim, s[3] / dim);
        }
        inertia = gp_Mat(s[5] + s[6], -s[7], -s[8], //
                         -s[7], s[4] + s[6], -s[9], //
                         -s[8], -s[9], s[4] + s[5]);
    }
};

} // namespace

void FaceIntegrals::add(const TopoDS_Face& face) {
    const Sums sums = FaceIntegral(face, m_kind == Kind::Volume, m_about, m_size).run();
    addTo(m_sums, sums, m_kind == Kind::Volume && face.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0);
}

void FaceIntegrals::addGaps(const TopoDS_Face& face) {
    if (m_kind != Kind::Volume) {
        return;
    }
    for (TopExp_Explorer it(face, TopAbs_EDGE); it.More(); it.Next()) {
        if (BRep_Tool::Tolerance(TopoDS::Edge(it.Current())) >= kLoose) {
            addTo(m_sums, FaceIntegral(face, true, m_about, m_size).gaps(), face.Orientation() == TopAbs_REVERSED ? -1.0 : 1.0);
            return;
        }
    }
}

GProp_GProps FaceIntegrals::properties() const { return Properties(m_about, m_sums); }

} // namespace bl::kernel
