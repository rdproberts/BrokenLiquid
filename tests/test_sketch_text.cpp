// Sketch text (PLAN.md 12.1): letters from an installed font, kept with the sketch, placed by the
// solver from where the text starts or along a line or an arc, and closed regions a feature can
// use. The font is whatever the computer has, so the checks hold for any ordinary one.

#include "SketchFixtures.h"
#include "kernel/Features.h"
#include "kernel/Fonts.h"
#include "kernel/ShapeInfo.h"
#include "kernel/TextOrder.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"
#include "sketch/Spline.h"

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

#include <cmath>
#include <numbers>

using namespace bl;
using namespace bl::sketch;
using namespace bl::sketch::test;

namespace {

constexpr double kPi = std::numbers::pi;
const gp_Ax3 kFront(gp_Pnt(0, 0, 0), gp_Dir(0, 0, 1), gp_Dir(1, 0, 0));

Text laidOut(const std::string& words, double height = 5.0) {
    Text t;
    t.text = words;
    t.height = height;
    std::string error;
    EXPECT_TRUE(kernel::layoutText(t, &error)) << error;
    return t;
}

// The box round every point of the text's curves.
struct Extent {
    P2 lo{1e300, 1e300}, hi{-1e300, -1e300};
};
Extent extentOf(const Sketch& s, Id text) {
    Extent e;
    for (Id c : s.text(text)->curves) {
        std::vector<P2> pts;
        splineOf(s, *s.curve(c))->sample(8, pts);
        for (const P2& p : pts) {
            e.lo = {std::min(e.lo.x, p.x), std::min(e.lo.y, p.y)};
            e.hi = {std::max(e.hi.x, p.x), std::max(e.hi.y, p.y)};
        }
    }
    return e;
}

} // namespace

TEST(SketchText, LettersFromTheFont) {
    EXPECT_FALSE(kernel::fontFamilies().empty());
    const Text t = laidOut("HOI\nH", 5.0);
    EXPECT_FALSE(t.font.empty());
    ASSERT_EQ(t.glyphs.size(), 4u);
    EXPECT_EQ(t.glyphs[0].contours.size(), 1u); // H
    EXPECT_EQ(t.glyphs[1].contours.size(), 2u); // O and its hole
    EXPECT_EQ(t.glyphs[2].contours.size(), 1u); // I
    EXPECT_EQ(t.glyphs[3].x, 0.0);              // the second line starts again, lower
    EXPECT_GT(t.glyphs[3].y, 5.0);
    double top = 0.0;
    for (const TextContour& c : t.glyphs[0].contours) {
        EXPECT_EQ((c.poles.size() - 1) % static_cast<size_t>(c.degree), 0u);
        EXPECT_EQ(c.poles.front(), c.poles.back());
        for (const P2& p : c.poles) {
            top = std::max(top, p.y);
        }
    }
    EXPECT_NEAR(top, 5.0, 1e-6); // capitals as tall as asked
    EXPECT_GT(t.glyphs[1].x, t.glyphs[0].x);
}

TEST(SketchText, PlacedAndSolved) {
    Sketch s;
    const Id text = s.addText(laidOut("HOI"), {10, 20});
    ASSERT_NE(text, 0);
    const Text& t = *s.text(text);
    ASSERT_EQ(t.curves.size(), 4u);
    EXPECT_EQ(s.name(text), "Text1");
    EXPECT_EQ(s.name(t.curves[2]), "Text1.3");
    for (Id c : t.curves) {
        EXPECT_TRUE(s.curve(c)->closed);
        EXPECT_FALSE(hasEnds(*s.curve(c)));
        EXPECT_TRUE(splineOf(s, *s.curve(c))->clampedLoop());
    }
    // H, O and I stand on the baseline, as tall as asked (the O over and under it by a hair).
    Extent e = extentOf(s, text);
    EXPECT_NEAR(e.hi.y, 25.0, 0.15);
    EXPECT_NEAR(e.lo.y, 20.0, 0.15);
    EXPECT_GT(e.lo.x, 10.0 - 1e-9);

    // Only where it starts is free; the solver carries the letters with it.
    SolveResult r = solve(s);
    EXPECT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 2);
    s.addDimension(ConstraintType::HorizontalDistance, {s.origin(), t.anchor}, 30.0);
    s.addDimension(ConstraintType::VerticalDistance, {s.origin(), s.text(text)->anchor}, 0.0);
    r = solve(s);
    EXPECT_TRUE(r.converged);
    EXPECT_EQ(r.dof, 0);
    const Extent moved = extentOf(s, text);
    EXPECT_NEAR(moved.lo.x - e.lo.x, 20.0, 1e-6);
    EXPECT_NEAR(moved.hi.y - e.hi.y, -20.0, 1e-6);

    // Turned a quarter, centred on where it starts.
    s.text(text)->angle = kPi / 2;
    s.text(text)->align = TextAlign::Middle;
    s.placeText(text);
    const Extent turned = extentOf(s, text);
    EXPECT_NEAR(turned.hi.x, 30.0, 0.15);
    EXPECT_NEAR(turned.lo.x, 25.0, 0.15);
    EXPECT_NEAR(0.5 * (turned.lo.y + turned.hi.y), 0.0, 0.5);
}

TEST(SketchText, RegionsAndSolid) {
    Sketch s;
    const Id text = s.addText(laidOut("HOI", 10.0), {0, 0});
    const Contours letters = findRegions(s);
    EXPECT_EQ(letters.regions.size(), 4u); // H, the ring of O, its middle, I; all but the middle used
    std::string error;
    const kernel::Profile profile = kernel::buildProfile(s, kFront, letters, kernel::defaultRegions(letters), &error);
    ASSERT_EQ(profile.faces.size(), 3u) << error;
    const kernel::NamedShape solid = kernel::extrude(profile, gp::DZ(), 2.0, "E", "S", &error);
    ASSERT_FALSE(solid.isNull()) << error;
    const kernel::ShapeStats stats = kernel::computeStats(solid.shape);
    EXPECT_TRUE(stats.valid);
    EXPECT_GT(stats.volume, 0.0);
    EXPECT_FALSE(solid.find("E/Side(S:" + std::to_string(s.text(text)->curves[0]) + ")").empty());

    // A plate round the letters: the letters are holes in it, the O's middle an island.
    const Extent e = extentOf(s, text);
    const Id a = s.addLine(e.lo.x - 2, e.lo.y - 2, e.hi.x + 2, e.lo.y - 2);
    const Id b = s.addLine(e.hi.x + 2, e.lo.y - 2, e.hi.x + 2, e.hi.y + 2);
    const Id c = s.addLine(e.hi.x + 2, e.hi.y + 2, e.lo.x - 2, e.hi.y + 2);
    const Id d = s.addLine(e.lo.x - 2, e.hi.y + 2, e.lo.x - 2, e.lo.y - 2);
    for (auto [p, q] : {std::pair{a, b}, {b, c}, {c, d}, {d, a}}) {
        s.addRelation(ConstraintType::Coincident, {s.curve(p)->p2, s.curve(q)->p1});
    }
    const Contours plate = findRegions(s);
    EXPECT_EQ(plate.regions.size(), 5u);
    EXPECT_TRUE(diagnose(s, 0.0).empty());
}

TEST(SketchText, AlongALineOrAnArc) {
    Sketch s;
    const Id line = s.addLine(0, 0, 100, 0);
    Text spec = laidOut("HH");
    spec.along = line;
    spec.align = TextAlign::Middle;
    const Id onLine = s.addText(spec);
    ASSERT_NE(onLine, 0);
    EXPECT_EQ(s.text(onLine)->anchor, 0);
    Extent e = extentOf(s, onLine);
    EXPECT_NEAR(0.5 * (e.lo.x + e.hi.x), 50.0, 0.5);
    EXPECT_NEAR(e.hi.y, 5.0, 1e-6);
    // The line moves; the text follows it.
    s.point(s.curve(line)->p2)->y = 100.0;
    s.point(s.curve(line)->p2)->x = 0.0;
    solve(s);
    e = extentOf(s, onLine);
    EXPECT_NEAR(e.lo.x, -5.0, 1e-6); // up the line, the letters on its left
    EXPECT_NEAR(0.5 * (e.lo.y + e.hi.y), 50.0, 0.5);

    // Across the top of an arc, letters outside it; flipped, inside it along the bottom.
    const Id top = s.addArc(0, 200, 50, 200, -50, 200);
    spec.along = top;
    const Id over = s.addText(spec);
    for (Id c : s.text(over)->curves) {
        for (Id p : s.curve(c)->points) {
            const double r = length(pointOf(s, p) - P2{0, 200});
            EXPECT_GT(r, 50.0 - 0.1);
            EXPECT_LT(r, 55.5);
        }
    }
    EXPECT_GT(extentOf(s, over).lo.y, 240.0);
    const Id bottom = s.addArc(0, 400, -50, 400, 50, 400);
    spec.along = bottom;
    spec.flip = true;
    const Id under = s.addText(spec);
    EXPECT_LT(extentOf(s, under).hi.y, 360.0);
    EXPECT_GT(extentOf(s, under).lo.y, 345.0 - 0.1);
    EXPECT_EQ(s.addText([&] {
                  Text bad = spec;
                  bad.along = s.addCircle(0, 0, 3);
                  return bad;
              }()),
              0);

    // The line goes: the text stays where it was, straight, starting from a point of its own.
    const Extent before = extentOf(s, onLine);
    ASSERT_TRUE(s.remove(line));
    ASSERT_NE(s.text(onLine), nullptr);
    EXPECT_NE(s.text(onLine)->anchor, 0);
    EXPECT_EQ(s.text(onLine)->along, 0);
    const Extent after = extentOf(s, onLine);
    EXPECT_NEAR(after.lo.x, before.lo.x, 1e-6);
    EXPECT_NEAR(after.hi.y, before.hi.y, 1e-6);
}

TEST(SketchText, EditRemoveAndFile) {
    Sketch s;
    const Id text = s.addText(laidOut("HI"), {0, 0});
    const Id box = s.addCircle(0, 0, 50);
    const Id rel = s.addRelation(ConstraintType::Fix, {s.text(text)->anchor});
    ASSERT_NE(rel, 0);
    const Id h = s.text(text)->curves[0];
    // A point on a letter: held, since the letters do not move but with the text.
    const Id p = s.addPoint(1, 1);
    const Id on = s.addRelation(ConstraintType::PointOnCurve, {p, h});
    ASSERT_NE(on, 0);
    EXPECT_TRUE(solve(s).converged);
    EXPECT_LT(distanceToCurve(s, *s.curve(h), pointOf(s, p)), 1e-6);

    // New words: new curves, the relations to the old ones gone, the rest kept.
    Text again = *s.text(text);
    again.text = "HOI";
    ASSERT_TRUE(kernel::layoutText(again));
    s.setGlyphs(text, again.glyphs);
    EXPECT_EQ(s.text(text)->curves.size(), 4u);
    EXPECT_EQ(s.curve(h), nullptr);
    EXPECT_EQ(s.constraint(on), nullptr);
    EXPECT_NE(s.constraint(rel), nullptr);

    // Saved and read back as it was.
    Sketch back;
    std::string error;
    ASSERT_TRUE(Sketch::fromJson(s.toJson(), back, &error)) << error;
    EXPECT_EQ(back, s);
    nlohmann::json broken = s.toJson();
    broken["texts"][0]["curves"].push_back(box);
    EXPECT_FALSE(Sketch::fromJson(broken, back, &error));

    // A letter or the anchor takes the whole text with it.
    const size_t points = s.points().size();
    ASSERT_TRUE(s.remove(s.text(text)->curves[1]));
    EXPECT_EQ(s.text(text), nullptr);
    EXPECT_EQ(s.constraint(rel), nullptr);
    EXPECT_LT(s.points().size(), points);
    EXPECT_EQ(s.curves().size(), 1u);
}

TEST(SketchText, CrossedByOtherCurves) {
    // A line through the letters cuts them into pieces that still bound regions.
    Sketch s;
    Text spec = laidOut("OH", 10.0);
    const Id text = s.addText(spec, {0, 0});
    const Extent e = extentOf(s, text);
    s.addLine(e.lo.x - 5, 5, e.hi.x + 5, 5);
    const Contours cut = findRegions(s);
    EXPECT_EQ(cut.regions.size(), 6u); // the O's ring, its middle and the H, each in two
    std::string error;
    const kernel::Profile profile = kernel::buildProfile(s, kFront, cut, kernel::defaultRegions(cut), &error);
    EXPECT_FALSE(profile.faces.empty()) << error;
}



TEST(SketchText, Mirrored) {
    Sketch s;
    const Id text = s.addText(laidOut("HO", 10.0), {5, 0});
    const std::vector<Id> letters = s.text(text)->curves;
    const Id axis = s.addLine(0, -20, 0, 20);
    s.curve(axis)->construction = true;
    s.addRelation(ConstraintType::Fix, {axis});
    s.addRelation(ConstraintType::Fix, {s.text(text)->anchor});
    const std::vector<Id> copies = mirror(s, letters, axis);
    ASSERT_EQ(copies.size(), letters.size());
    const SolveResult r = solve(s);
    EXPECT_TRUE(r.converged);
    for (size_t i = 0; i < copies.size(); ++i) {
        const Curve& a = *s.curve(letters[i]);
        const Curve& b = *s.curve(copies[i]);
        EXPECT_TRUE(b.closed);
        EXPECT_EQ(b.text, 0);
        for (size_t j = 0; j < a.points.size(); ++j) {
            const P2 p = pointOf(s, a.points[j]), q = pointOf(s, b.points[j]);
            EXPECT_NEAR(p.x, -q.x, 1e-6);
            EXPECT_NEAR(p.y, q.y, 1e-6);
        }
    }
    EXPECT_EQ(findRegions(s).regions.size(), 6u); // H, the O's ring and middle, both sides
}

TEST(SketchText, OrderOfRightToLeftWriting) {
    const auto all = [](char32_t) { return true; };
    const auto set = [&](std::u32string_view s) {
        const std::vector<char32_t> out = kernel::setInOrder({s.begin(), s.end()}, all);
        return std::u32string(out.begin(), out.end());
    };
    EXPECT_EQ(set(U"Size 12.5 (mm)"), U"Size 12.5 (mm)");
    // Hebrew from the right; numbers and words of the other kind keep their own way, brackets turn.
    EXPECT_EQ(set(U"\u05D0\u05D1\u05D2"), U"\u05D2\u05D1\u05D0");
    EXPECT_EQ(set(U"\u05D0\u05D1 12.5"), U"12.5 \u05D1\u05D0");
    EXPECT_EQ(set(U"\u05D0 (12) mm"), U"mm (12) \u05D0");
    EXPECT_EQ(set(U"AB \u05D0\u05D1 CD"), U"AB \u05D1\u05D0 CD");
    EXPECT_EQ(set(U"AB \u05D0\u05D1 12"), U"AB 12 \u05D1\u05D0");
    // A mark stays with its letter, after it.
    EXPECT_EQ(set(U"\u05D0\u05B8\u05D1"), U"\u05D1\u05D0\u05B8");
    // Arabic letters join: beh at the start, in the middle and at the end; alef joins only what is before it.
    EXPECT_EQ(set(U"\u0628\u0628\u0628"), U"\uFE90\uFE92\uFE91");
    EXPECT_EQ(set(U"\u0628\u0627\u0628"), U"\uFE8F\uFE8E\uFE91");
    EXPECT_EQ(set(U"\u0644\u0627"), U"\uFEFB"); // lam and alef are one
    EXPECT_EQ(set(U"\u0628\u0644\u0627"), U"\uFEFC\uFE91");
    // Shapes the font lacks stay as typed.
    const std::vector<char32_t> plain = kernel::setInOrder({U'\u0628', U'\u0628'}, [](char32_t) { return false; });
    EXPECT_EQ(plain, (std::vector<char32_t>{U'\u0628', U'\u0628'}));
}

TEST(SketchText, CharactersNoFontHas) {
    Text t;
    t.text = "A\xF1\x90\x80\x80" "B"; // U+50000 is no character
    std::string error, left;
    ASSERT_TRUE(kernel::layoutText(t, &error, &left)) << error;
    EXPECT_EQ(t.glyphs.size(), 2u);
    EXPECT_NE(left.find("U+50000"), std::string::npos) << left;
    t.text = "\xE0\xA4\xA8"; // Devanagari
    ASSERT_TRUE(kernel::layoutText(t, &error, &left)) << error;
    EXPECT_TRUE(t.glyphs.empty());
    EXPECT_NE(left.find("Devanagari"), std::string::npos) << left;
    t.text = "A B\xE2\x80\x8B"; // a space of no width draws nothing
    ASSERT_TRUE(kernel::layoutText(t, &error, &left)) << error;
    EXPECT_TRUE(left.empty()) << left;
}

TEST(SketchText, LinesOnACurveEachInTheMiddle) {
    Sketch s;
    Text t = laidOut("HH\nHHHHHH", 10.0);
    t.along = s.addLine(0, 0, 200, 0);
    t.align = TextAlign::Middle;
    const Id id = s.addText(t);
    double lo[2] = {1e9, 1e9}, hi[2] = {-1e9, -1e9};
    for (const Id c : s.text(id)->curves) {
        std::vector<P2> pts;
        splineOf(s, *s.curve(c))->sample(4, pts);
        const int line = pts.front().y > -1e-6 ? 0 : 1;
        for (const P2& p : pts) {
            lo[line] = std::min(lo[line], p.x);
            hi[line] = std::max(hi[line], p.x);
        }
    }
    EXPECT_NEAR((lo[0] + hi[0]) / 2, 100.0, 0.5);
    EXPECT_NEAR((lo[1] + hi[1]) / 2, 100.0, 0.5);
}
