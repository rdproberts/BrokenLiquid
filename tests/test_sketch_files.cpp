// SVG drawings into sketches, and sketches out as DXF and SVG (PLAN.md 12.1).

#include "drawing/Output.h"
#include "sketch/Dxf.h"
#include "sketch/Geometry.h"
#include "sketch/Operations.h"
#include "sketch/Solver.h"
#include "sketch/Spline.h"
#include "sketch/Svg.h"

#include <gtest/gtest.h>

#include <cmath>
#include <numbers>

using namespace bl::sketch;

namespace {

int countOf(const Sketch& s, CurveType type) {
    return static_cast<int>(std::count_if(s.curves().begin(), s.curves().end(), [type](const Curve& c) { return c.type == type; }));
}

// The farthest any point of `from` lies from the curves of `to`.
double farthest(const Sketch& from, const Sketch& to) {
    double worst = 0.0;
    for (const Curve& c : from.curves()) {
        for (const P2 p : tessellate(from, c, 0.05)) {
            double best = 1e300;
            for (const Curve& k : to.curves()) {
                best = std::min(best, distanceToCurve(to, k, p));
            }
            worst = std::max(worst, best);
        }
    }
    return worst;
}

// One of every kind of curve, none of them level or round about the origin.
Sketch everyKind() {
    Sketch s;
    s.addLine(-3, 2, 17, 9);
    s.addArc(10, 20, 14, 20, 10, 24);  // a quarter
    s.addArc(30, 0, 30, -5, 35, 0);    // a quarter from the bottom
    s.addArc(-20, -20, -17, -24, -25, -20); // more than half a turn
    s.addCircle(40, 30, 6.5);
    const P2 c{60, 10}, major{60 + 8 * std::cos(0.4), 10 + 8 * std::sin(0.4)};
    s.addEllipse(c, major, 3.0);
    const P2 o{80, -10}, from = o + P2{8 * std::cos(0.4), 8 * std::sin(0.4)}, to = o + P2{-3 * std::sin(0.4), 3 * std::cos(0.4)};
    s.addEllipse(o, from, 3.0, &from, &to); // a quarter, turned
    s.addSpline({{0, -30}, {5, -20}, {12, -35}, {20, -28}}, false, 3);
    s.addSpline({{30, -30}, {35, -22}, {40, -31}, {44, -25}, {50, -30}}, true, 3);
    s.addSpline({{60, -40}, {64, -30}, {70, -42}, {75, -33}, {80, -41}, {84, -36}}, false, 5);
    const Id conic = s.addConic({90, 20}, {100, 35}, {110, 20}, 0.3);
    EXPECT_NE(conic, 0);
    s.addSpline({{100, -30}, {110, -25}, {115, -35}, {105, -42}}, true, 3, true); // closed
    return s;
}

} // namespace

TEST(SketchSvg, ShapesAndUnits) {
    // A drawing 100 x 50 mm whose viewBox is twice that in units: a unit is half a millimetre.
    const Sketch before;
    Sketch s;
    const SvgImport r = addSvg(s, R"~(<?xml version="1.0"?>
<!DOCTYPE svg PUBLIC "-//W3C//DTD SVG 1.1//EN" "http://www.w3.org/Graphics/SVG/1.1/DTD/svg11.dtd">
<svg xmlns="http://www.w3.org/2000/svg" xmlns:x="urn:x" width="100mm" height="50mm" viewBox="0 0 200 100">
  <!-- a plate with a hole, a slot and a triangle -->
  <rect x="20" y="20" width="60" height="40"/>
  <circle cx="150" cy="50" r="20"/>
  <ellipse cx="50" cy="40" rx="10" ry="5"/>
  <rect x="100" y="70" width="40" height="20" rx="10"/>
  <polygon points="160,80 190,80 175,95"/>
  <polyline points="0,0 10,0 10,10"/>
  <line x1="0" y1="100" x2="20" y2="90"/>
  <text x="10" y="10">left out</text>
  <defs><circle r="5"/></defs>
  <g style="display: none"><circle r="5"/></g>
  <x:circle r="7" cx="100" cy="0"/>
</svg>)~");
    ASSERT_TRUE(r.error.empty()) << r.error;
    EXPECT_EQ(r.lines, 4 + 2 + 3 + 2 + 1); // the slot's straight sides only: its ends are half its height
    EXPECT_EQ(r.arcs, 1 + 4 + 1); // the circle, the slot's rounded corners, the namespaced circle
    EXPECT_EQ(r.ellipses, 1);
    EXPECT_EQ(r.leftOut.count(), 1); // the text
    // y turned up, in millimetres: the plate from (10, -10) to (40, -30).
    const Curve& top = s.curves().front();
    EXPECT_NEAR(pointOf(s, top.p1).x, 10.0, 1e-12);
    EXPECT_NEAR(pointOf(s, top.p1).y, -10.0, 1e-12);
    EXPECT_NEAR(pointOf(s, top.p2).x, 40.0, 1e-12);
    const Curve& hole = s.curves()[4];
    ASSERT_EQ(hole.type, CurveType::Circle);
    EXPECT_NEAR(pointOf(s, hole.center).x, 75.0, 1e-12);
    EXPECT_NEAR(pointOf(s, hole.center).y, -25.0, 1e-12);
    EXPECT_NEAR(hole.radius, 10.0, 1e-12);
    // Corners, the slot's ends and the triangle's are joined: closed regions to extrude.
    const Contours regions = findRegions(s);
    EXPECT_GE(regions.regions.size(), 4u);
    EXPECT_EQ(solve(s).converged, true);

    // Inches, pixels without a viewBox.
    Sketch inch;
    ASSERT_TRUE(addSvg(inch, R"~(<svg width="2in" height="1in" viewBox="0 0 192 96"><line x1="0" y1="0" x2="96" y2="0"/></svg>)~").error.empty());
    EXPECT_NEAR(pointOf(inch, inch.curves().front().p2).x, 25.4, 1e-12);
    Sketch px;
    ASSERT_TRUE(addSvg(px, R"~(<svg><line x1="0" y1="0" x2="96" y2="0"/></svg>)~").error.empty());
    EXPECT_NEAR(pointOf(px, px.curves().front().p2).x, 25.4, 1e-12);
}

TEST(SketchSvg, EveryPathCommand) {
    Sketch s;
    // Units of a millimetre. Compact numbers, relative and absolute commands, repeated pairs.
    const SvgImport r = addSvg(s, R"~(<svg width="200mm" height="200mm" viewBox="0 0 200 200">
<path d="M10-5l1.5.5h2v-1 2-2ZM20 0H30V10L20 10z"/>
<path d="M0 50 A 10 10 0 0 1 20 50"/>
<path d="m40 50a10 5 30 1 0 20 0"/>
<path d="M0 100C0 90 10 90 10 100S20 110 20 100"/>
<path d="M30 100Q35 90 40 100T50 100"/>
<path d="M60 100C62 100 68 100 70 100"/>
<path d="M80 100c0 0 0 0 0 0"/>
</svg>)~");
    ASSERT_TRUE(r.error.empty()) << r.error;
    EXPECT_EQ(r.lines, 6 + 4 + 1); // the first loop, the square, and a straight Bezier
    EXPECT_EQ(r.arcs, 1);
    EXPECT_EQ(r.ellipses, 1);
    EXPECT_EQ(r.splines, 4);
    // Relative after relative: 10,-5 then +1.5,+0.5 -> (11.5, -4.5), y turned: (11.5, 4.5).
    EXPECT_NEAR(pointOf(s, s.curves()[0].p2).x, 11.5, 1e-12);
    EXPECT_NEAR(pointOf(s, s.curves()[0].p2).y, 4.5, 1e-12);
    // The half circle from (0, 50) to (20, 50) clockwise on the page bulges up the page: up here.
    const Curve* arc = nullptr;
    for (const Curve& c : s.curves()) {
        if (c.type == CurveType::Arc) {
            arc = &c;
        }
    }
    ASSERT_NE(arc, nullptr);
    EXPECT_NEAR(pointOf(s, arc->center).x, 10.0, 1e-9);
    EXPECT_NEAR(pointOf(s, arc->center).y, -50.0, 1e-9);
    EXPECT_NEAR(midpointOf(s, *arc).y, -40.0, 1e-9);
    // S reflects the control point before it; T the one Q had.
    std::vector<const Curve*> splines;
    for (const Curve& c : s.curves()) {
        if (c.type == CurveType::Spline) {
            splines.push_back(&c);
        }
    }
    ASSERT_EQ(splines.size(), 4u);
    EXPECT_NEAR(pointOf(s, splines[1]->points[1]).x, 10.0, 1e-12);
    EXPECT_NEAR(pointOf(s, splines[1]->points[1]).y, -110.0, 1e-12);
    EXPECT_EQ(splines[2]->points.size(), 3u);
    EXPECT_NEAR(pointOf(s, splines[3]->points[1]).y, -110.0, 1e-12);
}

TEST(SketchSvg, Transforms) {
    Sketch s;
    const SvgImport r = addSvg(s, R"~(<svg width="100mm" height="100mm" viewBox="0 0 100 100">
<g transform="translate(50 0) rotate(90)"><circle cx="10" cy="0" r="5"/></g>
<g transform="scale(2,1)"><circle cx="10" cy="80" r="5"/></g>
<g transform="matrix(1 0 0 1 0 0) skewX(0)"><path transform="rotate(45 20 20)" d="M10 20 A10 10 0 0 0 30 20"/></g>
<g transform="scale(1 2)"><path d="M60 40 A 5 5 0 0 1 70 40"/></g>
</svg>)~");
    ASSERT_TRUE(r.error.empty()) << r.error;
    EXPECT_EQ(r.arcs, 2);
    EXPECT_EQ(r.ellipses, 2);
    const Curve& turned = s.curves()[0];
    ASSERT_EQ(turned.type, CurveType::Circle);
    EXPECT_NEAR(pointOf(s, turned.center).x, 50.0, 1e-12);
    EXPECT_NEAR(pointOf(s, turned.center).y, -10.0, 1e-12);
    const Curve& wide = s.curves()[1];
    ASSERT_EQ(wide.type, CurveType::Ellipse);
    EXPECT_NEAR(length(pointOf(s, wide.points[0]) - pointOf(s, wide.center)), 10.0, 1e-9);
    EXPECT_NEAR(length(pointOf(s, wide.points[1]) - pointOf(s, wide.center)), 5.0, 1e-9);
    // The stretched arc keeps its ends.
    const Curve& tall = s.curves()[3];
    ASSERT_EQ(tall.type, CurveType::Ellipse);
    const P2 ends[] = {pointOf(s, tall.p1), pointOf(s, tall.p2)};
    EXPECT_TRUE((length(ends[0] - P2{60, -80}) < 1e-9 && length(ends[1] - P2{70, -80}) < 1e-9) ||
                (length(ends[1] - P2{60, -80}) < 1e-9 && length(ends[0] - P2{70, -80}) < 1e-9));
}

TEST(SketchSvg, CopiesOfElements) {
    Sketch s;
    const SvgImport r = addSvg(s, R"~(<svg xmlns:xlink="x" width="100mm" height="100mm" viewBox="0 0 100 100">
        <defs>
          <g id="pair"><line id="one" x1="0" y1="0" x2="1" y2="0"/><use href="#one" y="1"/></g>
          <symbol id="sign" viewBox="0 0 10 10"><circle cx="5" cy="5" r="5"/></symbol>
        </defs>
        <use xlink:href="#pair" x="10" y="20" transform="translate(5 0)"/>
        <use href="#sign" x="40" y="40" width="20" height="30"/>
        <use href="#nowhere"/>
        <g id="self"><use href="#self"/></g>
      </svg>)~");
    EXPECT_TRUE(r.error.empty()) << r.error;
    EXPECT_EQ(r.lines, 2);
    EXPECT_EQ(r.arcs, 1);
    EXPECT_GE(r.leftOut.count(), 1);
    std::vector<P2> starts;
    for (const Curve& c : s.curves()) {
        if (c.type == CurveType::Line) {
            starts.push_back(pointOf(s, c.p1));
        } else {
            EXPECT_NEAR(c.radius, 10.0, 1e-9); // fitted into 20 x 30, in the middle
            EXPECT_NEAR(centerOf(s, c).x, 50.0, 1e-9);
            EXPECT_NEAR(centerOf(s, c).y, -55.0, 1e-9);
        }
    }
    ASSERT_EQ(starts.size(), 2u);
    EXPECT_NEAR(starts[0].x, 15.0, 1e-9);
    EXPECT_NEAR(starts[0].y, -20.0, 1e-9);
    EXPECT_NEAR(starts[1].y, -21.0, 1e-9);
}

TEST(SketchSvg, NotADrawing) {
    Sketch s;
    s.addLine(0, 0, 1, 1);
    EXPECT_FALSE(addSvg(s, "<html><body/></html>").error.empty());
    EXPECT_FALSE(addSvg(s, "just text").error.empty());
    EXPECT_FALSE(addSvg(s, R"~(<svg><path d="M0 0 L10 10"/><rect x="0" y="0" width="5)~").error.empty());
    EXPECT_EQ(s.curves().size(), 1u); // nothing was added
    // A path in error is drawn up to the error.
    EXPECT_EQ(addSvg(s, R"~(<svg><path d="M0 0 L10 10 L20 x"/></svg>)~").lines, 1);
}

TEST(SketchFiles, SvgOutAndBackIn) {
    const Sketch s = everyKind();
    const QByteArray svg = bl::drawing::svgOf(s);
    Sketch back;
    const SvgImport r = addSvg(back, std::string_view(svg.constData(), static_cast<size_t>(svg.size())));
    ASSERT_TRUE(r.error.empty()) << r.error;
    EXPECT_EQ(countOf(back, CurveType::Line), 1);
    EXPECT_EQ(countOf(back, CurveType::Arc), 3);
    EXPECT_EQ(countOf(back, CurveType::Circle), 1);
    EXPECT_EQ(countOf(back, CurveType::Ellipse), 2);
    EXPECT_LT(farthest(s, back), 2e-3); // six decimals; rational and degree-5 pieces to a micron
    EXPECT_LT(farthest(back, s), 2e-3);
}

TEST(SketchFiles, DxfOutAndBackIn) {
    Sketch s = everyKind();
    s.addLine(0, 0, 5, 5);
    s.curves().back().construction = true; // left out unless asked for
    const QByteArray dxf = bl::drawing::dxfOf(s);
    EXPECT_TRUE(dxf.contains("AC1015"));
    Sketch back;
    const DxfImport r = addDxf(back, std::string_view(dxf.constData(), static_cast<size_t>(dxf.size())));
    ASSERT_TRUE(r.error.empty()) << r.error;
    EXPECT_EQ(countOf(back, CurveType::Line), 1);
    EXPECT_EQ(countOf(back, CurveType::Arc), 3);
    EXPECT_EQ(countOf(back, CurveType::Circle), 1);
    EXPECT_EQ(countOf(back, CurveType::Ellipse), 2);
    EXPECT_EQ(r.approximated, 1); // the conic, a weighted spline
    Sketch exact = s;
    exact.remove(exact.curves().back().id);
    EXPECT_LT(farthest(exact, back), 1e-3);
    EXPECT_LT(farthest(back, exact), 1e-3);

    const QByteArray all = bl::drawing::dxfOf(s, true);
    Sketch withConstruction;
    EXPECT_EQ(addDxf(withConstruction, std::string_view(all.constData(), static_cast<size_t>(all.size()))).lines, 2);
}

TEST(SketchFiles, SmallGapsInADrawingInMetresStay) {
    // Two squares 0.6 mm apart: less than a thousandth of a metre, but no slip of the pen.
    std::string dxf = "0\nSECTION\n2\nHEADER\n9\n$INSUNITS\n70\n6\n0\nENDSEC\n0\nSECTION\n2\nENTITIES\n";
    for (const double x : {0.0, 0.0106}) {
        const double at[4][2] = {{x, 0}, {x + 0.01, 0}, {x + 0.01, 0.01}, {x, 0.01}};
        for (int i = 0; i < 4; ++i) {
            const auto& a = at[i];
            const auto& b = at[(i + 1) % 4];
            dxf += "0\nLINE\n8\n0\n10\n" + std::to_string(a[0]) + "\n20\n" + std::to_string(a[1]) + "\n11\n" + std::to_string(b[0]) +
                   "\n21\n" + std::to_string(b[1]) + "\n";
        }
    }
    dxf += "0\nENDSEC\n0\nEOF\n";
    Sketch s;
    ASSERT_TRUE(addDxf(s, dxf).error.empty());
    const Contours found = findRegions(s);
    ASSERT_EQ(found.regions.size(), 2u);
    EXPECT_NEAR(found.regions[0].area, 100.0, 1e-6);
}

TEST(SketchFiles, AWholeTurnToAFewPlaces) {
    // Programs write the end of a whole ellipse to a few places, a hair over or under the turn.
    for (const char* end : {"6.28318531", "6.283185", "6.2831853071795862"}) {
        Sketch s;
        const std::string text = std::string("0\nSECTION\n2\nENTITIES\n0\nELLIPSE\n10\n5\n20\n0\n11\n4\n21\n0\n40\n0.5\n41\n0\n42\n") +
                                 end + "\n0\nENDSEC\n0\nEOF\n";
        const DxfImport r = addDxf(s, text);
        ASSERT_TRUE(r.error.empty()) << r.error;
        ASSERT_EQ(s.curves().size(), 1u) << end;
        EXPECT_FALSE(hasEnds(s.curves().front())) << end;
    }
}
