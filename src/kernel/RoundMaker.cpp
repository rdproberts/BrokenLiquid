#include "kernel/RoundMaker.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBlend_AppFunc.hxx>
#include <BRepBlend_AppSurface.hxx>
#include <BRepBlend_ConstRad.hxx>
#include <BRepBlend_ConstRadInv.hxx>
#include <BRepBlend_EvolRad.hxx>
#include <BRepBlend_EvolRadInv.hxx>
#include <BRepBlend_Line.hxx>
#include <ChFiDS_ElSpine.hxx>
#include <ChFiDS_FilSpine.hxx>
#include <ChFiDS_SurfData.hxx>
#include <Law_Composite.hxx>
#include <Message_ProgressRange.hxx>
#include <Precision.hxx>
#include <Standard_Failure.hxx>
#include <TopExp_Explorer.hxx>
#include <TopOpeBRepBuild_HBuilder.hxx>
#include <TopoDS_Edge.hxx>

#include <algorithm>
#include <cmath>
#include <functional>
#include <memory>
#include <optional>
#include <vector>

namespace bl::kernel {

namespace {

// How many sections of one round are worked out before the usual way is given up, and how many points its line may
// have: those of letters that settle take up to 15,000 and 230. More for a round that is long for its radius.
constexpr int kMostSteps = 20000, kMostPoints = 1000;
constexpr double kStepsPerRadius = 100.0;
constexpr int kLookEvery = 64;       // steps, for whether the user stops it
constexpr double kShortest = 1e-5;   // radii: a piece of it that is this short and still not exact enough is a rough spot
constexpr double kMostOff = 1e-4;    // mm: how far sections may be from the straight way over a rough spot,
constexpr double kLongest = 0.05;    // and how long that way may be, radii
constexpr int kMostBridges = 24;     // tries

// The sections of a round. Where its line comes to turn back on itself the sections move ever faster, and in the
// last bit they are only noise, which would be followed with thousands of pieces. Such a spot can be bridged: between
// its two ends the section goes straight.
class Sections : public BRepBlend_AppFunc {
public:
    Sections(occ::handle<BRepBlend_Line>& line, Blend_Function& function, double tolerance, double from, double to,
             std::function<void()> step)
        : BRepBlend_AppFunc(line, function, tolerance, 1e-5), m_from(from), m_to(to), m_step(std::move(step)) {}

    // From here on: a piece shorter than this throws, and roughAt() is where.
    void setShortest(double length) { m_shortest = length; }
    std::optional<double> roughAt() const { return m_roughAt; }
    // False if it would change the round too much. How far along the straight way a section is does not matter.
    bool bridge(double at, double longest) {
        m_roughAt.reset();
        double half = 4.0 * m_shortest;
        for (auto it = m_bridges.begin(); it != m_bridges.end(); ++it) {
            const double wide = it->to - it->from;
            if (at > it->from - 4.0 * wide && at < it->to + 4.0 * wide) { // the rough spot is wider
                half = 2.0 * wide;
                at = 0.5 * (it->from + it->to);
                m_bridges.erase(it);
                break;
            }
        }
        Bridge b{at - half, at + half, {}, {}};
        if (b.from - m_from < 2.0 * half) {
            b.from = m_from;
        }
        if (m_to - b.to < 2.0 * half) {
            b.to = m_to;
        }
        b.first = section(b.from);
        b.last = section(b.to);
        for (const double part : {1.0 / 64.0, 1.0 / 8.0, 0.5, 7.0 / 8.0, 63.0 / 64.0}) {
            const Section is = section(b.from + part * (b.to - b.from));
            for (int i = 1; i <= is.poles.Length(); ++i) {
                const gp_Vec way(b.first.poles(i), b.last.poles(i)), to(b.first.poles(i), is.poles(i));
                const double along = std::clamp(way.Dot(to) / std::max(way.SquareMagnitude(), 1e-30), 0.0, 1.0);
                const double off = (to - way * along).Magnitude();
                if (!(way.Magnitude() <= longest && off <= kMostOff)) {
                    return false;
                }
            }
        }
        m_bridges.push_back(std::move(b));
        return true;
    }

    int NbIntervals(const GeomAbs_Shape continuity) const override { return static_cast<int>(cuts(continuity).size()) - 1; }
    void Intervals(NCollection_Array1<double>& at, const GeomAbs_Shape continuity) const override {
        const std::vector<double> all = cuts(continuity);
        for (std::size_t i = 0; i < all.size() && at.Lower() + static_cast<int>(i) <= at.Upper(); ++i) {
            at(at.Lower() + static_cast<int>(i)) = all[i];
        }
    }

    bool D0(double at, double first, double last, NCollection_Array1<gp_Pnt>& poles, NCollection_Array1<gp_Pnt2d>& poles2d,
            NCollection_Array1<double>& weights) override {
        if (const Bridge* b = begin(first, last)) {
            b->at(at, poles, poles2d, weights);
            return true;
        }
        return BRepBlend_AppFunc::D0(at, first, last, poles, poles2d, weights);
    }
    bool D1(double at, double first, double last, NCollection_Array1<gp_Pnt>& poles, NCollection_Array1<gp_Vec>& dPoles,
            NCollection_Array1<gp_Pnt2d>& poles2d, NCollection_Array1<gp_Vec2d>& dPoles2d, NCollection_Array1<double>& weights,
            NCollection_Array1<double>& dWeights) override {
        if (const Bridge* b = begin(first, last)) {
            b->at(at, poles, poles2d, weights);
            b->slope(dPoles, dPoles2d, dWeights);
            return true;
        }
        return BRepBlend_AppFunc::D1(at, first, last, poles, dPoles, poles2d, dPoles2d, weights, dWeights);
    }
    bool D2(double at, double first, double last, NCollection_Array1<gp_Pnt>& poles, NCollection_Array1<gp_Vec>& dPoles,
            NCollection_Array1<gp_Vec>& d2Poles, NCollection_Array1<gp_Pnt2d>& poles2d, NCollection_Array1<gp_Vec2d>& dPoles2d,
            NCollection_Array1<gp_Vec2d>& d2Poles2d, NCollection_Array1<double>& weights, NCollection_Array1<double>& dWeights,
            NCollection_Array1<double>& d2Weights) override {
        if (const Bridge* b = begin(first, last)) {
            b->at(at, poles, poles2d, weights);
            b->slope(dPoles, dPoles2d, dWeights);
            d2Poles.Init(gp_Vec());
            d2Poles2d.Init(gp_Vec2d());
            d2Weights.Init(0.0);
            return true;
        }
        return BRepBlend_AppFunc::D2(at, first, last, poles, dPoles, d2Poles, poles2d, dPoles2d, d2Poles2d, weights, dWeights, d2Weights);
    }

private:
    struct Section {
        NCollection_Array1<gp_Pnt> poles;
        NCollection_Array1<gp_Pnt2d> poles2d;
        NCollection_Array1<double> weights;
    };
    struct Bridge {
        double from, to;
        Section first, last;

        void at(double u, NCollection_Array1<gp_Pnt>& poles, NCollection_Array1<gp_Pnt2d>& poles2d, NCollection_Array1<double>& weights) const {
            const double part = std::clamp((u - from) / (to - from), 0.0, 1.0);
            for (int i = 0; i < poles.Length(); ++i) {
                poles(poles.Lower() + i) = first.poles(1 + i).XYZ() * (1.0 - part) + last.poles(1 + i).XYZ() * part;
                weights(weights.Lower() + i) = first.weights(1 + i) * (1.0 - part) + last.weights(1 + i) * part;
            }
            for (int i = 0; i < poles2d.Length(); ++i) {
                poles2d(poles2d.Lower() + i) = first.poles2d(1 + i).XY() * (1.0 - part) + last.poles2d(1 + i).XY() * part;
            }
        }
        void slope(NCollection_Array1<gp_Vec>& poles, NCollection_Array1<gp_Vec2d>& poles2d, NCollection_Array1<double>& weights) const {
            for (int i = 0; i < poles.Length(); ++i) {
                poles(poles.Lower() + i) = gp_Vec((last.poles(1 + i).XYZ() - first.poles(1 + i).XYZ()) / (to - from));
                weights(weights.Lower() + i) = (last.weights(1 + i) - first.weights(1 + i)) / (to - from);
            }
            for (int i = 0; i < poles2d.Length(); ++i) {
                poles2d(poles2d.Lower() + i) = gp_Vec2d((last.poles2d(1 + i).XY() - first.poles2d(1 + i).XY()) / (to - from));
            }
        }
    };

    Section section(double at) {
        int poles = 0, knots = 0, degree = 0;
        SectionShape(poles, knots, degree);
        Section out{NCollection_Array1<gp_Pnt>(1, poles), NCollection_Array1<gp_Pnt2d>(1, std::max(1, Nb2dCurves())),
                    NCollection_Array1<double>(1, poles)};
        if (!BRepBlend_AppFunc::D0(at, m_from, m_to, out.poles, out.poles2d, out.weights)) {
            throw Standard_Failure("The round has no section here.");
        }
        return out;
    }

    // Before each section of the piece: the bridge it is on, if any.
    const Bridge* begin(double first, double last) {
        m_step();
        const double little = 1e-3 * m_shortest;
        for (const Bridge& b : m_bridges) {
            if (first >= b.from - little && last <= b.to + little) {
                return &b;
            }
        }
        if (last - first < m_shortest) {
            m_roughAt = 0.5 * (first + last);
            throw Standard_Failure("The round has a rough spot.");
        }
        return nullptr;
    }

    std::vector<double> cuts(GeomAbs_Shape continuity) const {
        NCollection_Array1<double> own(1, BRepBlend_AppFunc::NbIntervals(continuity) + 1);
        BRepBlend_AppFunc::Intervals(own, continuity);
        std::vector<double> all(own.begin(), own.end());
        for (const Bridge& b : m_bridges) {
            std::erase_if(all, [&b](double at) { return at > b.from && at < b.to; });
            for (const double end : {b.from, b.to}) {
                if (end > m_from && end < m_to) {
                    all.push_back(end);
                }
            }
        }
        std::sort(all.begin(), all.end());
        return all;
    }

    double m_from, m_to, m_shortest = 0.0;
    std::function<void()> m_step;
    std::optional<double> m_roughAt;
    std::vector<Bridge> m_bridges;
};

// Leaves out points of a line that has far more than are of use (each section looks its neighbours up).
void thin(BRepBlend_Line& line) {
    const int stride = line.NbPoints() / kMostPoints;
    for (int i = 2; stride > 1 && i + stride - 2 < line.NbPoints(); ++i) {
        line.Remove(i, i + stride - 2);
    }
}

} // namespace

void RoundBuilder::step(int& steps, int most) {
    ++steps;
    m_over = m_over || (steps % kLookEvery == 0 && m_range && m_range->UserBreak());
    if (m_over || steps > most) {
        throw Standard_Failure("The round was given up.");
    }
}

// As the library's own, but for the sections.
bool RoundBuilder::PerformSurf(NCollection_Sequence<occ::handle<ChFiDS_SurfData>>& pieces, const occ::handle<ChFiDS_ElSpine>& guide,
                               const occ::handle<ChFiDS_Spine>& spine, int side, const occ::handle<BRepAdaptor_Surface>& s1,
                               const occ::handle<Adaptor3d_TopolTool>& i1, const occ::handle<BRepAdaptor_Surface>& s2,
                               const occ::handle<Adaptor3d_TopolTool>& i2, double maxStep, double sag, double guideTolerance, double& first,
                               double& last, bool inside, bool approach, bool forward, bool onS1, bool onS2, const math_Vector& start,
                               int& atFirst, int& atLast) {
    const occ::handle<ChFiDS_FilSpine> round = occ::down_cast<ChFiDS_FilSpine>(spine);
    int steps = 0;
    if (round.IsNull() || m_over) {
        throw Standard_Failure("No round can be made here.");
    }
    occ::handle<ChFiDS_SurfData> data = pieces(1);
    const double from = first;
    if (atFirst) {
        first = round->FirstParameter(1);
    }
    if (atLast) {
        last = round->LastParameter(round->NbEdges());
    }
    const auto make = [&](auto& function, auto& inverse) {
        occ::handle<BRepBlend_Line> line;
        bool gd1 = false, gd2 = false, gf1 = false, gf2 = false;
        done = ComputeData(data, guide, spine, line, s1, i1, s2, i2, function, inverse, from, maxStep, sag, guideTolerance, first, last, inside,
                           approach, forward, start, atFirst, atLast, gd1, gd2, gf1, gf2, onS1, onS2);
        if (!done) {
            return false;
        }
        thin(*line);
        const double start1 = line->Point(1).Parameter(), end1 = line->Point(line->NbPoints()).Parameter();
        const double radius = std::max(round->MaxRadFromSeqAndLaws(), 1e-7), radii = std::min(1e6, std::abs(last - first) / radius);
        const int most = std::max(kMostSteps, static_cast<int>(kStepsPerRadius * radii));
        const occ::handle<Sections> sections =
            new Sections(line, function, tolapp3d, start1, end1, [this, &steps, most] { step(steps, most); });
        std::unique_ptr<BRepBlend_AppSurface> made;
        for (int i = 0; !made && i <= kMostBridges; ++i) {
            steps = 0;
            try {
                made = std::make_unique<BRepBlend_AppSurface>(sections, start1, end1, tolapp3d, 1e-5, tolappangle, myConti, 20, 5000);
            } catch (const Standard_Failure&) {
                if (m_over || (i > 0 && !sections->roughAt())) {
                    break;
                }
                sections->setShortest(kShortest * radius);
                if (i > 0 && !sections->bridge(*sections->roughAt(), kLongest * radius)) {
                    break;
                }
            }
        }
        if (!made) {
            m_over = true;
            throw Standard_Failure("The surface of the round does not settle.");
        }
        const BRepBlend_AppSurface& surface = *made;
        done = surface.IsDone() && StoreData(data, surface, line, s1, s2, s1->Face().Orientation(), gd1, gd2, gf1, gf2);
        if (!done) {
            throw Standard_Failure("The surface of the round could not be made.");
        }
        if (function.GetMinimalDistance() <= 100.0 * tolapp3d) {
            SplitSurf(pieces, line);
        }
        return true;
    };
    if (round->IsConstant()) {
        BRepBlend_ConstRad function(s1, s2, guide);
        BRepBlend_ConstRadInv inverse(s1, s2, guide);
        function.Set(round->Radius(), side);
        inverse.Set(round->Radius(), side);
        function.Set(BlendFunc_Rational);
        return make(function, inverse);
    }
    BRepBlend_EvolRad function(s1, s2, guide, round->Law(guide));
    BRepBlend_EvolRadInv inverse(s1, s2, guide, round->Law(guide));
    function.Set(side);
    inverse.Set(side);
    function.Set(BlendFunc_Rational);
    return make(function, inverse);
}

void RoundMaker::Add(double first, double last, const TopoDS_Edge& edge) {
    m_builder.Add(edge);
    int in = 0;
    if (const int contour = m_builder.Contains(edge, in)) {
        if (std::abs(first - last) < Precision::Confusion()) {
            first = last = 0.5 * (first + last);
        }
        m_builder.SetRadius(gp_XY(0.0, first), contour, in);
        m_builder.SetRadius(gp_XY(1.0, last), contour, in);
    }
}

void RoundMaker::Build(const Message_ProgressRange& range) {
    m_builder.watch(&range);
    m_builder.Compute();
    m_builder.watch(nullptr);
    if (m_builder.IsDone()) {
        Done();
        myShape = m_builder.Shape();
        for (TopExp_Explorer it(myShape, TopAbs_FACE); it.More(); it.Next()) {
            m_faces.Add(it.Current());
        }
    }
}

const NCollection_List<TopoDS_Shape>& RoundMaker::Modified(const TopoDS_Shape& face) {
    myGenerated.Clear();
    for (const TopAbs_State state : {TopAbs_OUT, TopAbs_IN, TopAbs_ON}) {
        if (m_builder.Builder()->IsSplit(face, state)) {
            for (const TopoDS_Shape& piece : m_builder.Builder()->Splits(face, state)) {
                myGenerated.Append(piece);
            }
        }
    }
    return myGenerated;
}

bool RoundMaker::IsDeleted(const TopoDS_Shape& face) {
    const auto builder = m_builder.Builder();
    return !(m_faces.Contains(face) || builder->IsSplit(face, TopAbs_OUT) || builder->IsSplit(face, TopAbs_IN) || builder->IsSplit(face, TopAbs_ON));
}

} // namespace bl::kernel
