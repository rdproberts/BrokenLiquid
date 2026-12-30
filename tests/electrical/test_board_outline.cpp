// The outline of a board, its holes and its keep-outs as sketches: what is worked out from them, what is wrong with them, and
// that nothing of them is lost on the way through undo, files and other changes.

#include "bench/OutlineFixture.h"
#include "board/Check.h"
#include "board/DesignFile.h"
#include "board/FormEdit.h"
#include "board/LayoutLook.h"
#include "board/LayoutScene.h"
#include "core/ProcessInfo.h"
#include "doc/Archive.h"
#include "doc/BoardShape.h"
#include "doc/EdgeProjection.h"
#include "doc/Equations.h"
#include "doc/PartFile.h"
#include "drawing/Output.h"
#include "sketch/Dxf.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>

#include <QFile>
#include <QTemporaryDir>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>
#include <random>

namespace bl::board {
namespace {

using planar::kPerMm;
using sketch::ConstraintType;
using sketch::Sketch;
using Kind = Fault::Kind;

Point mm(double x, double y) { return {planar::fromMm(x), planar::fromMm(y)}; }

// The same on every computer, which the distributions of the standard library are not.
struct Random {
    std::mt19937_64 source;
    explicit Random(std::uint64_t seed) : source(seed) {}
    Length between(Length low, Length high) { return low + static_cast<Length>(source() % static_cast<std::uint64_t>(high - low + 1)); }
};

std::uint64_t mixed(std::uint64_t hash, const std::vector<Point>& points) {
    for (const Point p : points) {
        for (const Length l : {p.x, p.y}) {
            hash = (hash ^ static_cast<std::uint64_t>(l)) * 1099511628211ULL;
        }
    }
    return hash;
}

double areaMm(const planar::Area& area) { // in mm²
    double twice = 0.0;
    for (const planar::Ring& ring : area.rings()) {
        for (std::size_t i = 0, j = ring.size() - 1; i < ring.size(); j = i++) {
            twice += planar::toMm(ring[j].x) * planar::toMm(ring[i].y) - planar::toMm(ring[i].x) * planar::toMm(ring[j].y);
        }
    }
    return twice / 2.0;
}

Sketch closed(const std::vector<sketch::P2>& corners) {
    Sketch s;
    std::vector<sketch::Id> lines;
    for (std::size_t i = 0; i < corners.size(); ++i) {
        const auto a = corners[i], b = corners[(i + 1) % corners.size()];
        lines.push_back(s.addLine(a.x, a.y, b.x, b.y));
    }
    for (std::size_t i = 0; i < lines.size(); ++i) {
        s.addRelation(ConstraintType::Coincident, {s.curve(lines[i])->p2, s.curve(lines[(i + 1) % lines.size()])->p1});
    }
    return s;
}
Sketch box(double x0, double y0, double x1, double y1) { return closed({{x0, y0}, {x1, y0}, {x1, y1}, {x0, y1}}); }
std::shared_ptr<Sketch> shared(Sketch s) { return std::make_shared<Sketch>(std::move(s)); }

std::vector<Kind> kinds(const QList<Fault>& faults) {
    std::vector<Kind> out;
    for (const Fault& f : faults) {
        out.push_back(f.kind);
    }
    std::ranges::sort(out);
    return out;
}
bool same(const Design& a, const Design& b) { return a.layout == b.layout && a.form == b.form; }
std::vector<Kind> kindsOf(const Sketch& s) { return kinds(shapeOf(s).faults); }

struct Board {
    BoardDocument document{QStringLiteral("Board1"), Design()};

    Board() = default;
    explicit Board(Sketch s, const QMap<int, HoleNote>& holes = {}) {
        QString why;
        EXPECT_TRUE(startForm(document, QStringLiteral("Outline"), {.sketch = shared(std::move(s)), .holes = holes}, &why)) << why.toStdString();
    }
    const Design& design() const { return document.design(); }
    const FormShape& shape() const { return *design().form.shape; }
    const Sketch& outline() const { return design().form.sketch(design().form.outline)->sketch; }
    void edit(const std::function<void(Sketch&)>& change) {
        document.form().transact(QStringLiteral("Edit Sketch"), [&](doc::PartModel& model) {
            Sketch& s = model.sketch(design().form.outline)->sketch;
            change(s);
            sketch::solve(s);
            return true;
        });
    }
    bool says(const QString& text) const {
        return std::ranges::any_of(document.problems(), [&](const Finding& f) { return f.text.contains(text); });
    }
    std::string told() const {
        std::string out;
        for (const Finding& f : document.problems()) {
            out += f.text.toStdString() + "\n";
        }
        return out;
    }
};

RectangleForm card() { return {80 * kPerMm, 50 * kPerMm, 3 * kPerMm, 3'200'000, 5 * kPerMm}; }

sketch::Id dimensionOf(const Sketch& s, ConstraintType type, double value) {
    for (const sketch::Constraint& c : s.constraints()) {
        if (c.type == type && std::abs(c.value - value) < 1e-9 && !c.with) {
            return c.id;
        }
    }
    return 0;
}

// --- whole nanometres --------------------------------------------------------------------------------------

TEST(BoardOutline, ArcsAsPointsStayNearAndAreAlwaysTheSame) {
    Random random(153);
    std::uint64_t hash = 14695981039346656037ULL;
    std::size_t most = 0;
    for (int i = 0; i < 1500; ++i) {
        const Length radius = i % 3 == 0 ? random.between(1'000, 200'000) : i % 3 == 1 ? random.between(200'000, 10 * kPerMm) : random.between(10 * kPerMm, 600 * kPerMm);
        const Point centre{random.between(-100 * kPerMm, 100 * kPerMm), random.between(-100 * kPerMm, 100 * kPerMm)};
        // Two places on the circle by Pythagoras' triples, without a sine that differs between libraries.
        const auto on = [&] {
            const double t = static_cast<double>(random.between(-1000, 1000)) / 1000.0, n = 1.0 + t * t;
            const double x = (1.0 - t * t) / n * static_cast<double>(radius), y = 2.0 * t / n * static_cast<double>(radius);
            const Point p{static_cast<Length>(std::floor(x + 0.5)), static_cast<Length>(std::floor(y + 0.5))};
            return centre + (random.between(0, 1) ? p : Point{-p.x, -p.y});
        };
        const Point from = on(), to = i % 10 == 0 ? from : on();
        const std::vector<Point> points = arcPoints(centre, from, to);
        hash = mixed(hash, points);
        most = std::max(most, points.size());
        ASSERT_EQ(points.front(), from);
        ASSERT_EQ(points.back(), to);
        double turned = 0.0;
        for (std::size_t k = 1; k < points.size(); ++k) {
            const auto a = points[k - 1] - centre, b = points[k] - centre;
            const double ax = static_cast<double>(a.x), ay = static_cast<double>(a.y), bx = static_cast<double>(b.x), by = static_cast<double>(b.y);
            const double step = std::atan2(ax * by - ay * bx, ax * bx + ay * by);
            ASSERT_GT(step, 0.0) << "always onwards";
            turned += step;
            ASSERT_NEAR(std::hypot(bx, by), static_cast<double>(radius), 2.0);
            // The middle of the straight line is where it is furthest from the arc.
            ASSERT_NEAR(std::hypot((ax + bx) / 2, (ay + by) / 2), static_cast<double>(radius), 500.0) << radius;
        }
        const auto a = from - centre, b = to - centre;
        double sweep = std::atan2(static_cast<double>(b.y), static_cast<double>(b.x)) - std::atan2(static_cast<double>(a.y), static_cast<double>(a.x));
        if (sweep <= 0.0) {
            sweep += 2.0 * std::numbers::pi;
        }
        ASSERT_NEAR(turned, sweep, 1e-6);
    }
    EXPECT_LT(most, 5'000u);
    // Worked out once and written down: another compiler, another processor or a change of the code would give another number.
    EXPECT_EQ(hash, 2476449780281438841ULL);
    // A circle has its four sides where they are.
    const std::vector<Point> round = arcPoints({0, 0}, {kPerMm, 0}, {kPerMm, 0});
    for (const Point side : {Point{0, kPerMm}, Point{-kPerMm, 0}, Point{0, -kPerMm}}) {
        EXPECT_TRUE(std::ranges::count(round, side) == 1);
    }
}

TEST(BoardOutline, NoiseOfTheSolverChangesNothing) {
    for (const double noise : {0.0, 1e-11, -1e-11, 3e-10, -3e-10}) {
        EXPECT_EQ(sketchLength(12.3456785 + noise), 12'345'679) << noise; // halfway: always up
        EXPECT_EQ(sketchLength(-12.3456785 + noise), -12'345'678) << noise;
        EXPECT_EQ(sketchLength(25.4 / 3 + noise), 8'466'667) << noise;
    }
    // The same board drawn again, with every place a little off, comes out the same to the nanometre.
    Random random(7);
    const Sketch clean = rectangleOf(card());
    const FormShape want = shapeOf(clean);
    ASSERT_EQ(want.loops.size(), 5u);
    for (int i = 0; i < 50; ++i) {
        Sketch s = clean;
        for (sketch::Point& p : s.points()) {
            p.x += static_cast<double>(random.between(-300, 300)) * 1e-12;
            p.y += static_cast<double>(random.between(-300, 300)) * 1e-12;
        }
        const FormShape is = shapeOf(s);
        ASSERT_EQ(is.board, want.board);
        ASSERT_EQ(is.holes, want.holes);
        for (std::size_t k = 0; k < want.loops.size(); ++k) {
            ASSERT_EQ(is.loops[k].lines, want.loops[k].lines);
            ASSERT_EQ(is.loops[k].ring, want.loops[k].ring);
        }
    }
    EXPECT_EQ(want.holes[0].from, mm(5, 5));
    EXPECT_EQ(want.holes[0].size, 3'200'000);
    // 80 × 50 without what the four round corners take away.
    EXPECT_NEAR(areaMm(want.board), 4000.0 - (4.0 - std::numbers::pi) * 9.0, 0.005);
}

TEST(BoardOutline, TheSameNumbersOnEveryComputer) {
    // An outline with everything that is turned into points: arcs, a circle, a slot, an ellipse and a spline.
    Sketch s = rectangleOf({100 * kPerMm, 60 * kPerMm, 7'123'457, 0, 0});
    s.addCircle(20.1234567, 20, 4.4444444);
    sketch::addSlot(s, {40, 20}, {52.5, 27.25}, 2.2);
    s.addEllipse({75, 20}, {83, 22}, 3.3);
    s.addSpline({{30, 45}, {40, 52}, {50, 44}, {40, 38}}, true, 3, true);
    const FormShape shape = shapeOf(s);
    EXPECT_TRUE(shape.faults.isEmpty());
    std::uint64_t hash = 14695981039346656037ULL;
    for (const FormLoop& loop : shape.loops) {
        hash = mixed(hash, loop.ring);
    }
    EXPECT_EQ(shape.loops.size(), 5u);
    EXPECT_EQ(hash, 5822754041996659002ULL);
}

// --- what the lines stand for ------------------------------------------------------------------------------

TEST(BoardOutline, EdgeCutOutsHolesAndSlots) {
    Sketch s = rectangleOf(card());
    for (const auto& [x0, y0, x1, y1] : {std::tuple(20, 10, 30, 20), {35, 10, 45, 20}}) {
        for (const auto& [ax, ay, bx, by] : {std::tuple(x0, y0, x1, y0), {x1, y0, x1, y1}, {x1, y1, x0, y1}, {x0, y1, x0, y0}}) {
            s.addLine(ax, ay, bx, by);
        }
    }
    sketch::addSlot(s, {30, 35}, {50, 35}, 1.5);
    const sketch::Id helper = s.addCircle(0, 0, 90); // round everything, but only to help
    s.curve(helper)->construction = true;
    Board b(std::move(s));
    const FormShape& shape = b.shape();
    EXPECT_TRUE(shape.faults.isEmpty()) << b.told();
    ASSERT_EQ(shape.loops.size(), 8u);
    EXPECT_EQ(shape.loops[0].kind, FormLoop::Kind::Edge);
    EXPECT_EQ(std::ranges::count(shape.loops, FormLoop::Kind::CutOut, &FormLoop::kind), 2);
    ASSERT_EQ(shape.holes.size(), 5);
    const BoardHole& slot = shape.holes.back();
    EXPECT_TRUE(slot.isSlot());
    EXPECT_EQ(slot.from, mm(30, 35));
    EXPECT_EQ(slot.to, mm(50, 35));
    EXPECT_EQ(slot.size, 3 * kPerMm);
    QStringList names;
    for (const BoardHole& h : shape.holes) {
        names << h.name;
    }
    EXPECT_EQ(names, (QStringList{"H1", "H2", "H3", "H4", "H5"}));
    EXPECT_NEAR(areaMm(shape.board), 4000.0 - (4.0 - std::numbers::pi) * 9.0 - 200.0, 0.005);
    for (const FormLoop& loop : shape.loops) { // all of them counter-clockwise, and closed
        EXPECT_GT(areaMm(planar::Area(loop.ring)), 0.0);
        for (std::size_t i = 0; i < loop.lines.size(); ++i) {
            EXPECT_EQ(loop.lines[i].to, loop.lines[(i + 1) % loop.lines.size()].from);
        }
    }
    // The board of the 3D view has the same: a slot is cut out there, round holes are drilled.
    const doc::BoardShape solid = boardShapeOf(b.design());
    EXPECT_EQ(solid.outline.size(), 8u);
    EXPECT_EQ(solid.cutouts.size(), 3u);
    ASSERT_EQ(solid.holes.size(), 4u);
    EXPECT_EQ(solid.holes[0].at, mm(5, 5));
    EXPECT_EQ(solid.thickness, 1'600'000);
}

TEST(BoardOutline, MistakesAreSaidAtOnce) {
    EXPECT_EQ(kindsOf(Sketch()), std::vector{Kind::Empty});
    {
        Sketch s; // the last line ends half a millimetre short
        for (const auto& [ax, ay, bx, by] : {std::tuple(0., 0., 80., 0.), {80., 0., 80., 50.}, {80., 50., 0., 50.}, {0., 50., 0., 0.5}}) {
            s.addLine(ax, ay, bx, by);
        }
        Board b(s);
        EXPECT_EQ(kinds(b.shape().faults), std::vector{Kind::Gap});
        EXPECT_TRUE(b.shape().board.empty());
        EXPECT_EQ(b.shape().loose.size(), 4u);
        EXPECT_TRUE(b.says(QStringLiteral("does not close"))) << b.told();
        EXPECT_TRUE(b.says(QStringLiteral("0.5 mm away"))) << b.told();
    }
    { // two micrometres are a gap, four tenths of one are not
        for (const auto& [gap, count] : {std::pair(0.002, 1), {0.0004, 0}}) {
            Sketch s;
            for (const auto& [ax, ay, bx, by] : {std::tuple(0., 0., 80., 0.), {80., 0., 80., 50.}, {80., 50., 0., 50.}, {0., 50., 0., gap}}) {
                s.addLine(ax, ay, bx, by);
            }
            EXPECT_EQ(shapeOf(s).faults.size(), count) << gap;
        }
    }
    {
        Board b(closed({{0, 0}, {80, 50}, {80, 0}, {0, 50}}));
        EXPECT_EQ(kinds(b.shape().faults), std::vector{Kind::Crossing});
        EXPECT_EQ(b.shape().faults[0].at, mm(40, 25));
        EXPECT_TRUE(b.shape().board.empty());
        EXPECT_TRUE(b.says(QStringLiteral("crosses or touches itself at X 40, Y 25 mm"))) << b.told();
    }
    {
        Sketch s = box(0, 0, 80, 50);
        s.addCircle(80, 20, 2);                      // half of it over the edge
        s.addCircle(100, 20, 2);                     // wholly outside
        s.addCircle(20, 20, 3), s.addCircle(24, 20, 3); // into each other
        s.addCircle(50, 20, 5), s.addCircle(50, 20, 2); // one in the other
        Board b(std::move(s));
        EXPECT_EQ(kinds(b.shape().faults), (std::vector{Kind::OverEdge, Kind::Together, Kind::Inside, Kind::Outside}));
        EXPECT_FALSE(b.shape().board.empty()) << "the edge itself is good";
        EXPECT_TRUE(b.says(QStringLiteral("Hole H1 reaches over the edge"))) << b.told();
        EXPECT_TRUE(b.says(QStringLiteral("Hole H2 lies outside the edge"))) << b.told();
        EXPECT_TRUE(b.says(QStringLiteral("Hole H3 and hole H4 run into each other"))) << b.told();
        EXPECT_TRUE(b.says(QStringLiteral("Hole H6 lies in hole H5"))) << b.told();
    }
    {
        Sketch s = box(0, 0, 80, 50);
        s.addLine(80, 50, 90, 60); // three lines at one corner, and one that ends nowhere
        EXPECT_EQ(kindsOf(s), (std::vector{Kind::Gap, Kind::Branch}));
    }
    EXPECT_GT(std::ranges::count(kindsOf(box(0, 0, 900, 50)), Kind::TooFar), 0);
}

TEST(BoardOutline, FaultsAsASlowSearchFindsThem) {
    Random random(11);
    int tried = 0;
    for (int run = 0; run < 400; ++run) {
        const Length w = random.between(20, 60) * kPerMm, h = random.between(20, 60) * kPerMm;
        Sketch s = box(0, 0, planar::toMm(w), planar::toMm(h));
        struct Round {
            int curve;
            double x, y, r;
        };
        std::vector<Round> rounds;
        const auto count = random.between(1, 8);
        for (Length i = 0; i < count; ++i) {
            const double x = planar::toMm(random.between(-8 * kPerMm, w + 8 * kPerMm)), y = planar::toMm(random.between(-8 * kPerMm, h + 8 * kPerMm));
            const double r = planar::toMm(random.between(300'000, 6 * kPerMm));
            rounds.push_back({s.addCircle(x, y, r), x, y, r});
        }
        const double W = planar::toMm(w), H = planar::toMm(h);
        std::multiset<std::tuple<Kind, int, int>> want;
        bool close = false; // too near to call with chords for arcs
        for (std::size_t i = 0; i < rounds.size(); ++i) {
            const Round& c = rounds[i];
            // The distance from the middle to the edge of the board, by the four sides.
            double edge = 1e9;
            for (const auto& [ax, ay, bx, by] : {std::tuple(0., 0., W, 0.), {W, 0., W, H}, {0., H, W, H}, {0., 0., 0., H}}) {
                edge = std::min(edge, std::hypot(c.x - std::clamp(c.x, ax, bx), c.y - std::clamp(c.y, ay, by)));
            }
            const bool in = c.x > 0 && c.x < W && c.y > 0 && c.y < H;
            close = close || std::abs(edge - c.r) < 0.002;
            if (edge < c.r) {
                want.insert({Kind::OverEdge, c.curve, 0});
            } else if (!in) {
                want.insert({Kind::Outside, c.curve, 0});
                continue;
            }
        }
        // Two circles; one that lies in several is told once.
        for (std::size_t i = 0; i < rounds.size(); ++i) {
            bool inside = false;
            for (std::size_t k = 0; k < rounds.size(); ++k) {
                if (i == k) {
                    continue;
                }
                const Round &a = rounds[i], &b = rounds[k];
                const double d = std::hypot(a.x - b.x, a.y - b.y);
                close = close || std::abs(d - (a.r + b.r)) < 0.002 || std::abs(d - std::abs(a.r - b.r)) < 0.002;
                if (i < k && d < a.r + b.r && d > std::abs(a.r - b.r)) {
                    want.insert({Kind::Together, std::min(a.curve, b.curve), std::max(a.curve, b.curve)});
                }
                inside = inside || (a.r < b.r && d < b.r - a.r);
            }
            if (inside && !want.contains({Kind::Outside, rounds[i].curve, 0})) {
                want.insert({Kind::Inside, rounds[i].curve, 0});
            }
        }
        if (close) {
            continue;
        }
        ++tried;
        std::multiset<std::tuple<Kind, int, int>> got;
        for (const Fault& f : shapeOf(s).faults) {
            const bool two = f.kind == Kind::Together;
            got.insert({f.kind, two ? std::min(f.one, f.other) : f.one, two ? std::max(f.one, f.other) : 0});
        }
        ASSERT_EQ(got, want) << run;
    }
    EXPECT_GT(tried, 300);
}

// --- changed by dimensions, equations and hand -------------------------------------------------------------

TEST(BoardOutline, ADimensionMovesTheEdgeAndNothingElse) {
    Design design = bench::boardOf(20);
    bench::route(design, 60);
    BoardDocument document(QStringLiteral("Board1"), design);
    QString why;
    // Wide enough for all of it at first.
    planar::Bounds all;
    for (const Placement& p : design.layout.placements) {
        all.add(p.place.at);
    }
    const double w = planar::toMm(all.high.x) + 10, h = planar::toMm(all.high.y) + 10;
    Sketch s = box(-10, -10, w, h);
    const sketch::Id across = s.addDimension(ConstraintType::Distance, {s.curves()[0].id}, w + 10);
    s.addRelation(ConstraintType::Fix, {s.curves()[3].id});
    s.addRelation(ConstraintType::Horizontal, {s.curves()[0].id});
    s.addRelation(ConstraintType::Horizontal, {s.curves()[2].id});
    s.addRelation(ConstraintType::Vertical, {s.curves()[1].id});
    ASSERT_TRUE(startForm(document, QStringLiteral("Outline"), {.sketch = shared(s)}, &why)) << why.toStdString();
    EXPECT_TRUE(document.outside().isEmpty());
    const Layout before = document.design().layout;
    QList<LayoutChange> changes;
    QObject::connect(&document, &BoardDocument::layoutChanged, [&](const LayoutChange& change) { changes << change; });
    const QUuid outline = document.design().form.outline;
    ASSERT_TRUE(document.form().transact(QStringLiteral("Change Dimension"), [&](doc::PartModel& model) {
        return doc::setModelValue(model, doc::dimensionValueName(model, outline, across), QString::number(planar::toMm(all.high.x) + 5), &why);
    })) << why.toStdString();
    EXPECT_EQ(document.undoLabel(), QStringLiteral("Change Dimension"));
    ASSERT_FALSE(changes.isEmpty());
    EXPECT_TRUE(changes[0].form);
    EXPECT_TRUE(changes[0].placements.empty() && changes[0].tracks.empty() && changes[0].vias.empty());
    EXPECT_EQ(document.design().layout.placements, before.placements);
    EXPECT_EQ(document.design().layout.tracks, before.tracks);
    EXPECT_EQ(document.design().form.outline, outline);
    const Length right = all.high.x - 5 * kPerMm; // the left side stands at -10
    EXPECT_EQ(document.design().form.shape->board.bounds().high.x, right);
    // What is outside now is marked: every part whose pads reach over that line, by looking at each.
    QSet<QUuid> want;
    const Parts parts(document.design());
    for (const Placement& p : document.design().layout.placements) {
        for (const PlacedPad& pad : parts.pads(p)) {
            if (planar::Area out = copperOf(pad.pad).subtract(document.design().form.shape->board); !out.empty()) {
                want.insert(p.id);
            }
        }
    }
    QSet<QUuid> found;
    for (const QUuid& id : document.outside()) {
        if (document.design().layout.placements.contains(id)) {
            found.insert(id);
        }
    }
    EXPECT_FALSE(want.isEmpty());
    EXPECT_EQ(found, want);
    document.undo();
    EXPECT_TRUE(document.outside().isEmpty());
    EXPECT_EQ(document.design().form.shape->board.bounds().high.x, planar::fromMm(w));
    document.redo();
    EXPECT_EQ(document.design().form.shape->board.bounds().high.x, right);
}

TEST(BoardOutline, AnEquationDrivesIt) {
    Board b(rectangleOf(card()));
    ASSERT_TRUE(b.document.form().transact(QStringLiteral("Equations"), [&](doc::PartModel& model) {
        model.equations = {{QStringLiteral("grid"), QStringLiteral("20")}, {QStringLiteral("Outline.D1"), QStringLiteral("grid * 3")}};
        return true;
    }));
    EXPECT_EQ(b.shape().board.bounds().high, mm(60, 50)) << b.told();
    ASSERT_TRUE(b.document.form().transact(QStringLiteral("Equations"), [&](doc::PartModel& model) {
        model.equations[0].expression = QStringLiteral("30");
        return true;
    }));
    EXPECT_EQ(b.shape().board.bounds().high, mm(90, 50));
    EXPECT_EQ(b.shape().holes[1].from, mm(85, 5)) << "the holes go along";
    // The hole that an equation sets is not changed behind its back.
    ASSERT_TRUE(b.document.form().transact(QStringLiteral("Equations"), [&](doc::PartModel& model) {
        const Sketch& s = model.sketch(b.design().form.outline)->sketch;
        model.equations.push_back({doc::dimensionValueName(model, b.design().form.outline, dimensionOf(s, ConstraintType::Diameter, 3.2)), QStringLiteral("grid / 10")});
        return true;
    }));
    EXPECT_EQ(b.shape().holes[2].size, 3 * kPerMm) << b.told();
    QString why;
    EXPECT_FALSE(changeHoles(b.document, {{b.shape().holes[0].id, {.size = 4 * kPerMm}}}, &why));
    EXPECT_TRUE(why.contains(QStringLiteral("equation"))) << why.toStdString();
    // What an equation says survives a file.
    QTemporaryDir dir;
    ASSERT_TRUE(saveDesign(b.design(), dir.filePath(QStringLiteral("a.blpcb")), &why)) << why.toStdString();
    const LoadedDesign loaded = loadDesign(dir.filePath(QStringLiteral("a.blpcb")));
    ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
    EXPECT_EQ(loaded.design.form.shape->board, b.shape().board);
    EXPECT_EQ(loaded.design.form.sketches->equations.size(), 3u);
}

TEST(BoardOutline, HolesHaveNamesSizesAndPlating) {
    Board b(rectangleOf(card()));
    const QUuid second = b.shape().holes[1].id;
    QString why;
    ASSERT_TRUE(changeHoles(b.document, {{second, {.name = QStringLiteral("Ground"), .plated = true}}}, &why)) << why.toStdString();
    const auto step = b.document.undoLabel();
    EXPECT_EQ(step, QStringLiteral("Change Hole"));
    EXPECT_EQ(b.shape().hole(second)->name, QStringLiteral("Ground"));
    EXPECT_TRUE(b.shape().hole(second)->plated);
    EXPECT_FALSE(changeHoles(b.document, {{second, {.name = QStringLiteral("H3")}}}, &why));
    EXPECT_TRUE(why.contains(QStringLiteral("already"))) << why.toStdString();
    EXPECT_FALSE(changeHoles(b.document, {{second, {.name = QStringLiteral("  ")}}}, &why));
    // All four have one dimension: it is that one that changes, not a second one that would contradict.
    ASSERT_TRUE(changeHoles(b.document, {{second, {.size = 2'700'000}}}, &why)) << why.toStdString();
    for (const BoardHole& h : b.shape().holes) {
        EXPECT_EQ(h.size, 2'700'000);
    }
    b.document.undo();
    EXPECT_EQ(b.shape().holes[0].size, 3'200'000);
    EXPECT_EQ(b.shape().hole(second)->name, QStringLiteral("Ground"));
    b.document.undo();
    EXPECT_EQ(b.shape().hole(second)->name, QStringLiteral("H2"));
    b.document.redo();
    // Another outline keeps the names of the holes that are at the same place.
    RectangleForm larger = card();
    larger.width = 120 * kPerMm;
    ASSERT_TRUE(startForm(b.document, QStringLiteral("Outline"), {.sketch = shared(rectangleOf(larger))}, &why));
    EXPECT_FALSE(std::ranges::any_of(b.shape().holes, [](const BoardHole& h) { return h.name == QLatin1String("Ground"); })) << "that one is elsewhere";
    ASSERT_TRUE(startForm(b.document, QStringLiteral("Outline"), {.sketch = shared(rectangleOf(card()))}, &why));
    b.document.undo(), b.document.undo();
    EXPECT_EQ(b.shape().hole(second)->name, QStringLiteral("Ground"));
    EXPECT_FALSE(startForm(b.document, QStringLiteral("Outline"), {.sketch = shared(rectangleOf(card()))}, &why)) << "it is the same one";
    Sketch another = rectangleOf(card());
    another.addCircle(40, 25, 3);
    ASSERT_TRUE(startForm(b.document, QStringLiteral("Outline"), {.sketch = shared(std::move(another))}, &why));
    ASSERT_EQ(b.shape().holes.size(), 5);
    EXPECT_EQ(b.shape().holes[1].name, QStringLiteral("Ground"));
    EXPECT_TRUE(b.shape().holes[1].plated);
    // A slot and a circle without dimensions change too.
    Sketch s = box(0, 0, 80, 50);
    s.addCircle(20, 20, 2);
    sketch::addSlot(s, {40, 20}, {50, 30}, 1.5);
    Board loose(std::move(s));
    ASSERT_EQ(loose.shape().holes.size(), 2);
    ASSERT_TRUE(changeHoles(loose.document, {{loose.shape().holes[0].id, {.size = 5 * kPerMm}}, {loose.shape().holes[1].id, {.size = 4 * kPerMm}}}, &why)) << why.toStdString();
    EXPECT_EQ(loose.document.undoLabel(), QStringLiteral("Change Holes"));
    EXPECT_EQ(loose.shape().holes[0].size, 5 * kPerMm);
    EXPECT_EQ(loose.shape().holes[1].size, 4 * kPerMm);
    // Either all or none.
    const Form was = loose.design().form;
    EXPECT_FALSE(changeHoles(loose.document, {{loose.shape().holes[0].id, {.size = 6 * kPerMm}}, {loose.shape().holes[1].id, {.size = 0}}}, &why));
    EXPECT_EQ(loose.design().form, was);
}

// --- files and undo ----------------------------------------------------------------------------------------

Sketch withEverything() {
    Sketch s = rectangleOf(card());
    for (const auto& [ax, ay, bx, by] : {std::tuple(20, 10, 30, 10), {30, 10, 30, 20}, {30, 20, 20, 20}, {20, 20, 20, 10}}) {
        s.addLine(ax, ay, bx, by);
    }
    sketch::addSlot(s, {40, 35}, {52, 38}, 1.25);
    return s;
}

TEST(BoardOutline, FilesHoldAllOfIt) {
    Board b(withEverything());
    QString why;
    ASSERT_TRUE(changeHoles(b.document, {{b.shape().holes[0].id, {.name = QStringLiteral("Ground, \"left\""), .plated = true}}}, &why));
    const QUuid keepOut = putKeepOut(b.document, {.name = QStringLiteral("Antenna"), .height = 2'500'000}, shared(box(60, 10, 75, 40)), &why);
    ASSERT_FALSE(keepOut.isNull()) << why.toStdString();
    ASSERT_TRUE(b.document.form().transact(QStringLiteral("Equations"), [](doc::PartModel& model) {
        model.equations.push_back({QStringLiteral("Outline.D2"), QStringLiteral("55")});
        return true;
    }));
    QTemporaryDir dir;
    for (const bool plain : {false, true}) {
        const QString path = dir.filePath(plain ? QStringLiteral("text.blpcb") : QStringLiteral("zip.blpcb"));
        ASSERT_TRUE(saveDesign(b.design(), path, &why, {}, plain)) << why.toStdString();
        const LoadedDesign loaded = loadDesign(path);
        ASSERT_TRUE(loaded.ok) << loaded.error.toStdString();
        const Design& is = loaded.design;
        EXPECT_EQ(is.form, b.design().form);
        ASSERT_TRUE(is.form.shape);
        EXPECT_EQ(is.form.shape->board, b.shape().board);
        EXPECT_EQ(is.form.shape->holes, b.shape().holes);
        EXPECT_EQ(is.form.shape->loops.size(), b.shape().loops.size());
        EXPECT_EQ(is.layout.keepOuts, b.design().layout.keepOuts);
        EXPECT_EQ(is.layout.keepOuts.find(keepOut)->outline.size(), 4);
        // Saved again it is the same file: nothing in it depends on when or where it was worked out.
        const QString again = path + QStringLiteral(".again");
        ASSERT_TRUE(saveDesign(is, again, &why, {}, plain));
        if (plain) {
            QFile one(path), two(again);
            ASSERT_TRUE(one.open(QIODevice::ReadOnly) && two.open(QIODevice::ReadOnly));
            EXPECT_EQ(one.readAll(), two.readAll());
        } else {
            auto one = doc::readArchive(path), two = doc::readArchive(again);
            ASSERT_TRUE(one && two);
            EXPECT_EQ(one->erase(QStringLiteral("manifest.json")) + two->erase(QStringLiteral("manifest.json")), 2u); // says when it was saved
            EXPECT_EQ(*one, *two);
        }
    }
    // There is one home for the lines: the layout of a file has no points of the keep-out.
    const nlohmann::json layout = toJson(b.design().layout);
    ASSERT_TRUE(layout.contains("keepOuts"));
    EXPECT_FALSE(layout.at("keepOuts")[0].contains("outline"));
}

TEST(BoardOutline, UndoGoesThroughEveryStep) {
    Board b;
    std::vector<Design> steps{b.design()};
    QString why;
    const auto step = [&](bool done) {
        ASSERT_TRUE(done) << why.toStdString() << " " << steps.size();
        steps.push_back(b.design());
    };
    step(startForm(b.document, QStringLiteral("Outline"), {.sketch = shared(withEverything())}, &why));
    b.edit([](Sketch& s) { s.constraint(dimensionOf(s, ConstraintType::Distance, 80))->value = 95; });
    step(true);
    step(changeHoles(b.document, {{b.shape().holes[2].id, {.name = QStringLiteral("Far")}}}, &why));
    const QUuid area = putKeepOut(b.document, {.tracks = false}, shared(box(10, 30, 20, 40)), &why);
    step(!area.isNull());
    KeepOut other = *b.design().layout.keepOuts.find(area);
    other.name = QStringLiteral("Under the lid"), other.height = kPerMm;
    step(putKeepOut(b.document, other, nullptr, &why) == area);
    EXPECT_EQ(b.design().form.sketch(area)->name, QStringLiteral("Under the lid"));
    step(removeFromForm(b.document, {b.shape().holes[4].id}, &why)); // the slot
    EXPECT_EQ(b.shape().holes.size(), 4);
    step(removeFromForm(b.document, {area}, &why));
    EXPECT_FALSE(b.design().form.sketch(area));
    step(removeFromForm(b.document, {b.design().form.outline}, &why));
    EXPECT_FALSE(b.design().form.shape);
    for (int round = 0; round < 2; ++round) {
        for (std::size_t i = steps.size() - 1; i-- > 0;) {
            ASSERT_TRUE(b.document.canUndo());
            (i % 2 ? b.document.undo() : b.document.form().undo()); // both are the same history
            EXPECT_TRUE(same(b.design(), steps[i])) << i;
            EXPECT_EQ(b.document.form().model().sketches.size(), steps[i].form.sketches ? steps[i].form.sketches->sketches.size() : 0u);
        }
        EXPECT_FALSE(b.document.form().canUndo());
        for (std::size_t i = 1; i < steps.size(); ++i) {
            (i % 2 ? b.document.form().redo() : b.document.redo());
            EXPECT_TRUE(same(b.design(), steps[i])) << i;
            if (steps[i].form.shape) {
                EXPECT_EQ(b.shape().board, steps[i].form.shape->board);
                EXPECT_EQ(b.shape().holes, steps[i].form.shape->holes);
            }
        }
    }
}

TEST(BoardOutline, TheSketchesAreADocument) {
    Board b(rectangleOf(card()));
    FormDocument& form = b.document.form();
    EXPECT_EQ(&form, &b.document.form());
    EXPECT_EQ(form.title(), b.document.title());
    b.document.markSaved();
    EXPECT_FALSE(form.isModified());
    // Solids have no place in it, nor sketches that do not lie on the board.
    EXPECT_FALSE(form.transact(QStringLiteral("Extrude"), [](doc::PartModel& model) {
        doc::Feature f;
        f.id = QUuid::createUuid();
        f.type = doc::FeatureType::Extrude;
        model.features.push_back(f);
        return true;
    }));
    EXPECT_FALSE(form.editError().isEmpty());
    EXPECT_FALSE(form.transact(QStringLiteral("Sketch"), [](doc::PartModel& model) {
        model.sketches[0].plane = gp_Ax3(gp_Pnt(0, 0, 5), gp_Dir(0, 0, 1));
        return true;
    }));
    EXPECT_FALSE(form.isModified());
    EXPECT_EQ(form.model().features.size(), 1u);
    // Taking the sketch of a keep-out away takes the keep-out.
    QString why;
    const QUuid area = putKeepOut(b.document, {}, shared(box(10, 30, 20, 40)), &why);
    ASSERT_TRUE(form.transact(QStringLiteral("Delete"), [&](doc::PartModel& model) {
        removeSketch(model, area);
        return true;
    }));
    EXPECT_FALSE(b.design().layout.keepOuts.contains(area));
    b.document.undo();
    EXPECT_TRUE(b.design().layout.keepOuts.contains(area));
    EXPECT_TRUE(form.model().sketch(area));
    // A change of the circuit leaves it alone, and its undo steps are the board's.
    ASSERT_TRUE(b.document.transact(QStringLiteral("Name"), [](Design& d) {
        d.layout.origin = {kPerMm, 0};
        return true;
    }));
    EXPECT_EQ(form.undoLabel(), QStringLiteral("Name"));
    const size_t mark = form.undoMark();
    b.edit([](Sketch& s) { s.addCircle(30, 25, 1); });
    b.edit([](Sketch& s) { s.addCircle(40, 25, 1); });
    form.joinUndo(mark, QStringLiteral("Edit Outline"));
    EXPECT_EQ(b.document.undoLabel(), QStringLiteral("Edit Outline"));
    EXPECT_EQ(b.shape().holes.size(), 6);
    b.document.undo();
    EXPECT_EQ(b.shape().holes.size(), 4);
}

TEST(BoardOutline, LinksToOtherPartsStay) {
    Board b(rectangleOf(card()));
    ASSERT_TRUE(b.document.form().transact(QStringLiteral("Link"), [&](doc::PartModel& model) {
        doc::ExternalReference link;
        link.id = QUuid::createUuid();
        link.feature = b.design().form.outline;
        link.component = QStringLiteral("Housing1");
        link.source = QUuid::createUuid();
        link.sourceFile = QUuid::createUuid();
        link.frozen = true;
        model.external.push_back(link);
        return true;
    }));
    const LoadedDesign back = [&] {
        QTemporaryDir dir;
        QString why;
        EXPECT_TRUE(saveDesign(b.design(), dir.filePath(QStringLiteral("a.blpcb")), &why)) << why.toStdString();
        return loadDesign(dir.filePath(QStringLiteral("a.blpcb")));
    }();
    ASSERT_TRUE(back.ok);
    ASSERT_EQ(back.design.form.sketches->external.size(), 1u);
    EXPECT_EQ(back.design.form.sketches->external[0], b.design().form.sketches->external[0]);
    b.document.undo();
    EXPECT_TRUE(b.design().form.sketches->external.empty());
}

// --- quick starts ------------------------------------------------------------------------------------------

TEST(BoardOutline, RectanglesFromTheirNumbers) {
    EXPECT_TRUE(problemWith(card()).isEmpty());
    for (const RectangleForm& wrong : {RectangleForm{0, 50 * kPerMm, 0, 0, 0}, {80 * kPerMm, 900 * kPerMm, 0, 0, 0}, {80 * kPerMm, 50 * kPerMm, 25 * kPerMm, 0, 0},
                                       {80 * kPerMm, 50 * kPerMm, 0, 4 * kPerMm, 2 * kPerMm}, {80 * kPerMm, 50 * kPerMm, 0, 4 * kPerMm, 24 * kPerMm},
                                       {80 * kPerMm, 50 * kPerMm, 20 * kPerMm, 4 * kPerMm, 3 * kPerMm}, {80 * kPerMm, 50 * kPerMm, -1, 0, 0}}) {
        EXPECT_FALSE(problemWith(wrong).isEmpty()) << wrong.width << " " << wrong.radius << " " << wrong.inset;
    }
    Random random(5);
    int good = 0;
    for (int i = 0; i < 300; ++i) {
        const RectangleForm f{random.between(1'000, 200'000) * 1'000, random.between(1'000, 200'000) * 1'000, random.between(0, 3) ? random.between(0, 30'000) * 1'000 : 0,
                              random.between(0, 3) ? random.between(100, 6'000) * 1'000 : 0, random.between(1'000, 12'000) * 1'000};
        const FormShape shape = shapeOf(rectangleOf(problemWith(f).isEmpty() ? f : card()));
        if (!problemWith(f).isEmpty()) {
            continue;
        }
        ++good;
        ASSERT_TRUE(shape.faults.isEmpty()) << f.width << " " << f.height << " " << f.radius << " " << f.hole << " " << f.inset;
        ASSERT_EQ(shape.holes.size(), f.hole ? 4 : 0);
        ASSERT_EQ(shape.board.bounds().low, (Point{0, 0}));
        ASSERT_EQ(shape.board.bounds().high, (Point{f.width, f.height}));
        for (const BoardHole& h : shape.holes) {
            ASSERT_EQ(h.size, f.hole);
        }
        if (f.hole) {
            ASSERT_EQ(shape.holes[2].from, (Point{f.width - f.inset, f.height - f.inset}));
        }
    }
    EXPECT_GT(good, 60);
    // All of it is dimensioned.
    EXPECT_EQ(sketch::solve(*shared(rectangleOf(card()))).status, sketch::SketchStatus::FullyDefined);
}

TEST(BoardOutline, FromADxfFile) {
    const Sketch drawn = withEverything();
    const FormStart start = formFromDxf(drawing::dxfOf(drawn));
    ASSERT_TRUE(start.sketch) << start.error.toStdString();
    const FormShape is = shapeOf(*start.sketch), want = shapeOf(drawn);
    EXPECT_TRUE(is.faults.isEmpty());
    ASSERT_EQ(is.holes.size(), want.holes.size());
    EXPECT_EQ(is.loops.size(), want.loops.size());
    EXPECT_NEAR(areaMm(is.board), areaMm(want.board), 1e-3);
    EXPECT_FALSE(formFromDxf("nothing").error.isEmpty());
    EXPECT_FALSE(formFromDxf({}).error.isEmpty());
}

TEST(BoardOutline, FromABoardFileAndBack) {
    doc::BoardShape read;
    read.outline = boardShapeOf(Board(withEverything()).design()).outline;
    read.cutouts.push_back({{"1", mm(20, 10), mm(30, 10), {}}, {"2", mm(30, 10), mm(30, 20), {}}, {"3", mm(30, 20), mm(20, 10), {}}});
    read.holes = {{.name = "MP1", .at = mm(5, 5), .diameter = 3 * kPerMm, .plated = true}, {.name = "MP1", .at = mm(75, 5), .diameter = 3 * kPerMm},
                  {.name = "J1", .at = mm(40, 25), .diameter = kPerMm, .plated = true, .owner = "J1"}, {.name = "via", .at = mm(42, 25), .diameter = 300'000, .plated = true, .owner = "via"}};
    doc::BoardShape::Area low;
    low.kind = doc::BoardShape::Area::Kind::Parts;
    low.boundary = {{"1", mm(40, 5), mm(60, 5), {}}, {"2", mm(60, 5), mm(60, 15), {}}, {"3", mm(60, 15), mm(40, 15), {}}, {"4", mm(40, 15), mm(40, 5), {}}};
    low.bottom = true;
    low.height = 2'500'000;
    read.areas = {low, low};
    read.areas[1].kind = doc::BoardShape::Area::Kind::Copper, read.areas[1].bottom = false, read.areas[1].both = true, read.areas[1].height.reset();
    const FormStart start = formFromShape(read);
    ASSERT_TRUE(start.sketch) << start.error.toStdString();
    EXPECT_EQ(start.notes.size(), 2); // of the holes that belong to parts, and the vias
    BoardDocument document(QStringLiteral("Board1"), Design());
    QString why;
    ASSERT_TRUE(startForm(document, QStringLiteral("Outline"), start, &why)) << why.toStdString();
    const FormShape& shape = *document.design().form.shape;
    EXPECT_TRUE(shape.faults.isEmpty());
    ASSERT_EQ(shape.holes.size(), 2);
    EXPECT_EQ(shape.holes[0].name, QStringLiteral("MP1"));
    EXPECT_TRUE(shape.holes[0].plated);
    EXPECT_NE(shape.holes[1].name, QStringLiteral("MP1"));
    ASSERT_EQ(document.design().layout.keepOuts.size(), 2);
    const doc::BoardShape back = boardShapeOf(document.design());
    EXPECT_EQ(back.outline.size(), read.outline.size());
    ASSERT_EQ(back.areas.size(), 2u);
    const auto& limit = back.areas[0].kind == doc::BoardShape::Area::Kind::Parts ? back.areas[0] : back.areas[1];
    EXPECT_EQ(limit.height, std::optional<Length>(2'500'000));
    EXPECT_TRUE(limit.bottom && !limit.both);
    const auto& copper = &limit == &back.areas[0] ? back.areas[1] : back.areas[0];
    EXPECT_EQ(copper.kind, doc::BoardShape::Area::Kind::Copper);
    EXPECT_TRUE(copper.both);
    EXPECT_FALSE(formFromShape({}).error.isEmpty());
}

TEST(BoardOutline, FromAFaceFarAway) {
    Sketch outline;
    for (TopExp_Explorer e(BRepPrimAPI_MakeBox(gp_Pnt(2000, 1000, 0), 70, 40, 5).Shape(), TopAbs_FACE); e.More(); e.Next()) {
        outline = doc::outlineOf(TopoDS::Face(e.Current()));
        const FormStart start = formFromSketch(outline);
        ASSERT_TRUE(start.sketch) << start.error.toStdString();
        EXPECT_TRUE(shapeOf(*start.sketch).faults.isEmpty());
    }
    Sketch far = box(2000, 1000, 2070, 1040);
    const FormStart moved = formFromSketch(far);
    ASSERT_TRUE(moved.sketch);
    EXPECT_EQ(moved.notes.size(), 1);
    EXPECT_EQ(shapeOf(*moved.sketch).board.bounds().high, mm(70, 40));
    EXPECT_FALSE(formFromSketch(box(0, 0, 900, 10)).error.isEmpty() && formFromSketch(box(-900, 0, 900, 10)).error.isEmpty());
}

// --- keep-outs ---------------------------------------------------------------------------------------------

TEST(BoardOutline, KeepOutsAreSketchesToo) {
    Design d;
    KeepOut points{.id = QUuid::createUuid(), .name = QStringLiteral("Old")};
    points.outline = {mm(0, 0), mm(10, 0), mm(10, 5), mm(0, 5)};
    BoardDocument document(QStringLiteral("Board1"), d);
    ASSERT_TRUE(document.transact(QStringLiteral("Keep-out"), [&](Design& now) { return now.layout.keepOuts.put(points), true; }));
    const auto keepOut = [&]() -> const KeepOut& { return *document.design().layout.keepOuts.find(points.id); };
    ASSERT_TRUE(document.design().form.sketch(points.id)) << "one that is only points gets a sketch";
    EXPECT_EQ(document.design().form.sketch(points.id)->name, QStringLiteral("Old"));
    EXPECT_NEAR(areaMm(planar::Area({keepOut().outline.begin(), keepOut().outline.end()})), 50.0, 1e-9);
    // The sketch has the say.
    ASSERT_TRUE(document.form().transact(QStringLiteral("Draw"), [&](doc::PartModel& model) {
        model.sketch(points.id)->sketch = box(0, 0, 20, 5);
        return true;
    }));
    EXPECT_NEAR(areaMm(planar::Area({keepOut().outline.begin(), keepOut().outline.end()})), 100.0, 1e-9);
    // Renamed there, and here.
    ASSERT_TRUE(document.form().transact(QStringLiteral("Rename"), [&](doc::PartModel& model) {
        model.sketch(points.id)->name = QStringLiteral("Lid");
        return true;
    }));
    EXPECT_EQ(keepOut().name, QStringLiteral("Lid"));
    ASSERT_TRUE(document.transact(QStringLiteral("Rename"), [&](Design& now) { return now.layout.keepOuts.edit(points.id, [](KeepOut& k) { k.name = QStringLiteral("Foot"); }); }));
    EXPECT_EQ(document.design().form.sketch(points.id)->name, QStringLiteral("Foot"));
    // Other points: another sketch.
    ASSERT_TRUE(document.transact(QStringLiteral("Points"), [&](Design& now) {
        return now.layout.keepOuts.edit(points.id, [](KeepOut& k) { k.outline = {mm(0, 0), mm(4, 0), mm(0, 4)}; });
    }));
    EXPECT_NEAR(areaMm(planar::Area({keepOut().outline.begin(), keepOut().outline.end()})), 8.0, 1e-9);
    ASSERT_TRUE(document.transact(QStringLiteral("Delete"), [&](Design& now) { return now.layout.keepOuts.remove(points.id); }));
    EXPECT_FALSE(document.design().form.sketch(points.id));
    document.undo();
    EXPECT_EQ(keepOut().outline.size(), 3);
    // One that does not close forbids nothing, and says so.
    ASSERT_TRUE(document.form().transact(QStringLiteral("Draw"), [&](doc::PartModel& model) {
        Sketch s;
        s.addLine(0, 0, 10, 0);
        s.addLine(10, 0, 10, 10);
        model.sketch(points.id)->sketch = s;
        return true;
    }));
    EXPECT_TRUE(keepOut().outline.isEmpty());
    ASSERT_EQ(document.problems().size(), 1);
    EXPECT_TRUE(document.problems()[0].text.contains(QStringLiteral("does not close"))) << document.problems()[0].text.toStdString();
    EXPECT_TRUE(document.problems()[0].text.contains(QStringLiteral("forbids nothing")));
}

TEST(BoardOutline, SeveralLinesOfAKeepOutAreOneArea) {
    Random random(23);
    int several = 0;
    for (int run = 0; run < 200; ++run) {
        Sketch s;
        std::vector<planar::Ring> rings;
        const auto count = random.between(1, 6);
        for (Length i = 0; i < count; ++i) {
            const Point low{random.between(0, 40) * kPerMm, random.between(0, 40) * kPerMm};
            const Point high = low + Point{random.between(1, 30) * kPerMm + 500'000 / (i + 1), random.between(1, 30) * kPerMm + 300'000 / (i + 1)};
            const sketch::P2 a{planar::toMm(low.x), planar::toMm(low.y)}, b{planar::toMm(high.x), planar::toMm(high.y)};
            for (const auto& [p, q] : {std::pair(a, sketch::P2{b.x, a.y}), {sketch::P2{b.x, a.y}, b}, {b, sketch::P2{a.x, b.y}}, {sketch::P2{a.x, b.y}, a}}) {
                s.addLine(p.x, p.y, q.x, q.y);
            }
            rings.push_back({low, {high.x, low.y}, high, {low.x, high.y}});
        }
        const std::vector<FormLoop> loops = closedLoops(s);
        if (loops.empty()) {
            continue; // they cross or share corners
        }
        several += loops.size() > 1;
        const QList<Point> one = oneOutline(loops);
        const planar::Area joined = planar::Area::clean(std::vector<planar::Ring>{{one.begin(), one.end()}});
        for (int probe = 0; probe < 60; ++probe) { // counting the boxes a place is in
            const Point p{random.between(0, 72 * kPerMm) / 2 * 2 + 1, random.between(0, 72 * kPerMm) / 2 * 2 + 1};
            int in = 0;
            for (const planar::Ring& r : rings) {
                in += r[0].x < p.x && p.x < r[2].x && r[0].y < p.y && p.y < r[2].y;
            }
            ASSERT_EQ(joined.contains(p), in % 2 == 1) << run;
        }
    }
    EXPECT_GT(several, 30);
}

TEST(BoardOutline, TheRuleCheckObeysTheSameLines) {
    Design design = bench::boardOf(4);
    BoardDocument document(QStringLiteral("Board1"), design);
    QString why;
    Sketch outline = box(-10, -10, 60, 60);
    outline.addCircle(40, 40, 2);
    ASSERT_TRUE(startForm(document, QStringLiteral("Outline"), {.sketch = shared(outline)}, &why));
    const QUuid net = document.circuit().nets.front().id;
    const auto breaches = [&](Point from, Point to) {
        return document.check().of(Track{.id = QUuid::createUuid(), .net = net, .width = 200'000, .from = from, .to = to}).size();
    };
    EXPECT_EQ(breaches(mm(30, 50), mm(50, 50)), 0u);
    EXPECT_GT(breaches(mm(30, 40), mm(50, 40)), 0u) << "through the hole";
    EXPECT_GT(breaches(mm(50, 50), mm(70, 50)), 0u) << "over the edge";
    const QUuid area = putKeepOut(document, {.name = QStringLiteral("Antenna")}, shared(box(35, 48, 45, 52)), &why);
    EXPECT_GT(breaches(mm(30, 50), mm(50, 50)), 0u);
    ASSERT_TRUE(document.form().transact(QStringLiteral("Draw"), [&](doc::PartModel& model) {
        model.sketch(area)->sketch = box(35, 52, 45, 56); // the lines move, and with them what is forbidden
        return true;
    }));
    EXPECT_EQ(breaches(mm(30, 50), mm(50, 50)), 0u);
    ASSERT_TRUE(document.form().transact(QStringLiteral("Draw"), [&](doc::PartModel& model) {
        Sketch& s = model.sketch(document.design().form.outline)->sketch;
        s.curves().back().radius = 11; // the hole grows
        return true;
    }));
    EXPECT_GT(breaches(mm(30, 50), mm(50, 50)), 0u);
    document.undo(), document.undo();
    EXPECT_GT(breaches(mm(30, 50), mm(50, 50)), 0u) << "the antenna is back";
}

TEST(BoardOutline, WhatIsOutsideAsWorkedOutFromScratch) {
    Design design = bench::boardOf(30);
    bench::route(design, 120);
    BoardDocument document(QStringLiteral("Board1"), design);
    QString why;
    Random random(29);
    ASSERT_TRUE(startForm(document, QStringLiteral("Outline"), {.sketch = shared(box(-10, -10, 40, 40))}, &why));
    int most = 0;
    for (int run = 0; run < 40; ++run) {
        const std::vector<const Placement*> parts = document.design().layout.placements.sorted();
        const Placement p = *parts[static_cast<std::size_t>(random.between(0, static_cast<Length>(parts.size()) - 1))];
        if (run % 4 == 0) {
            const double x = planar::toMm(random.between(20, 70) * kPerMm), y = planar::toMm(random.between(20, 70) * kPerMm);
            Sketch s = box(-10, -10, x, y);
            s.addLine(5, 5, 15, 5), s.addLine(15, 5, 10, 15), s.addLine(10, 15, 5, 5);
            ASSERT_TRUE(startForm(document, QStringLiteral("Outline"), {.sketch = shared(std::move(s))}, &why));
        } else if (run % 7 == 0) {
            document.undo();
        } else {
            document.transact(QStringLiteral("Move"), [&](Design& d) {
                return d.layout.placements.edit(p.id, [&](Placement& now) { now.place.at = {random.between(-15, 70) * kPerMm, random.between(-15, 70) * kPerMm}; });
            });
        }
        Outside fresh;
        ASSERT_EQ(document.outside(), fresh.follow(document.design())) << run;
        most = std::max(most, static_cast<int>(document.outside().size()));
        // And as cutting the copper shows it.
        for (const Track& t : document.design().layout.tracks) {
            const planar::Area copper = planar::Area::track(t.from, t.to, t.width / 2 - 2'000);
            if (!copper.subtract(document.design().form.shape->board).empty()) {
                ASSERT_TRUE(document.outside().contains(t.id)) << run;
            }
        }
    }
    EXPECT_GT(most, 10);
}

// The board of the benchmark, smaller.
TEST(BoardOutline, TheEdgeOfACrowdedBoardMoves) {
    bench::OutlineBoard b(60, 400);
    EXPECT_TRUE(b.right());
    EXPECT_TRUE(b.document.outside().isEmpty());
    EXPECT_GT(b.document.design().layout.tracks.size(), 200u);
    const Layout before = b.document.design().layout;
    for (const double by : {-20.0, 14.0, -12.0, 18.0}) {
        ASSERT_TRUE(b.moveEdge(by));
        ASSERT_TRUE(b.right()) << by;
        ASSERT_EQ(b.document.outside().isEmpty(), by > 0.0) << by;
        ASSERT_TRUE(b.document.design().layout == before) << "nothing but the edge moved";
    }
}

// --- in the window -----------------------------------------------------------------------------------------

TEST(BoardOutline, TheLayoutShowsAndPicksIt) {
    Board b(withEverything());
    LayoutScene scene;
    scene.follow(b.design());
    Look look = lookOf(b.design().layout.stack);
    show(LayoutPreset::All, look);
    const std::vector<int> all = look.frontToBack();
    // The outline is picked on its edge, a hole anywhere in it.
    const auto at = [&](Point p) {
        for (const int number : scene.scene().at(p, 100'000, all)) {
            const QUuid id = scene.scene().shape(number).id;
            if (!id.isNull() && (id == b.design().form.outline || b.shape().hole(id))) {
                return id;
            }
        }
        return QUuid();
    };
    EXPECT_EQ(at(mm(40, 0)), b.design().form.outline);
    EXPECT_EQ(at(mm(25, 10)), b.design().form.outline) << "a cut-out belongs to it";
    EXPECT_EQ(at(mm(5, 5)), b.shape().holes[0].id);
    EXPECT_EQ(scene.kindOf(b.design().form.outline), LayoutKind::Outline);
    // A keep-out is hatched, but not where it leaves a hole, and has no line from its edge to that hole.
    Sketch around = box(50, 8, 70, 28);
    around.addCircle(60, 18, 5);
    QString said;
    const QUuid keepOut = putKeepOut(b.document, {.name = QStringLiteral("Coil")}, shared(std::move(around)), &said);
    ASSERT_FALSE(keepOut.isNull()) << said.toStdString();
    scene.follow(b.design());
    EXPECT_EQ(scene.kindOf(keepOut), LayoutKind::KeepOut);
    std::size_t across = 0;
    for (const int number : scene.scene().of(keepOut)) {
        const auto* line = std::get_if<Stroke>(&scene.scene().shape(number).figure);
        ASSERT_TRUE(line);
        const Point middle{(line->from.x + line->to.x) / 2, (line->from.y + line->to.y) / 2};
        const double off = std::hypot(planar::toMm(middle.x) - 60.0, planar::toMm(middle.y) - 18.0);
        EXPECT_GT(off, 4.99);
        across += off > 5.01 && middle.x != planar::fromMm(50) && middle.x != planar::fromMm(70) && middle.y != planar::fromMm(8) && middle.y != planar::fromMm(28);
    }
    EXPECT_GT(across, 15u);
    EXPECT_EQ(scene.kindOf(b.shape().holes[0].id), LayoutKind::Hole);
    // Its properties, and setting them.
    QSet<QUuid> hole{b.shape().holes[0].id};
    const QList<Property> list = propertiesOf(b.design(), hole);
    ASSERT_FALSE(list.isEmpty());
    EXPECT_EQ(titleOf(b.design(), hole), QStringLiteral("Hole H1"));
    QString why;
    ASSERT_TRUE(setFormProperty(b.document, hole, QStringLiteral("hole.plated"), true, &why)) << why.toStdString();
    EXPECT_TRUE(b.shape().holes[0].plated);
    EXPECT_EQ(titleOf(b.design(), {b.design().form.outline}), QStringLiteral("Outline of the board"));
    // The scene that followed step by step is the one that is made anew.
    const auto same = [&] {
        LayoutScene fresh;
        fresh.follow(b.design());
        const planar::Bounds one = scene.scene().bounds(), two = fresh.scene().bounds();
        return one.low == two.low && one.high == two.high && at(mm(40, 0)) == b.design().form.outline;
    };
    scene.follow(b.design());
    EXPECT_TRUE(same());
    b.edit([](Sketch& s) { s.constraint(dimensionOf(s, ConstraintType::Distance, 80))->value = 95; });
    scene.follow(b.design());
    EXPECT_TRUE(same());
    EXPECT_EQ(at(mm(95, 25)), b.design().form.outline);
    EXPECT_TRUE(at(mm(80, 25)).isNull());
    QString w;
    ASSERT_TRUE(removeFromForm(b.document, {b.design().form.outline}, &w));
    scene.follow(b.design());
    EXPECT_TRUE(at(mm(95, 25)).isNull());
}

} // namespace
} // namespace bl::board
