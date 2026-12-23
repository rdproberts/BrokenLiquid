#include "TimeLimits.h"
#include "sketch/Dxf.h"
#include "sketch/Operations.h"
#include "sketch/Spline.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <numbers>
#include <random>
#include <string>
#include <vector>

using namespace bl::sketch;

namespace {

// A DXF file of `entities` (ENTITIES section), with `header` and `blocks` sections if given.
std::string dxfOf(const std::string& entities, const std::string& header = {}, const std::string& blocks = {}) {
    std::string out;
    if (!header.empty()) {
        out += "0\nSECTION\n2\nHEADER\n" + header + "0\nENDSEC\n";
    }
    if (!blocks.empty()) {
        out += "0\nSECTION\n2\nBLOCKS\n" + blocks + "0\nENDSEC\n";
    }
    out += "0\nSECTION\n2\nENTITIES\n" + entities + "0\nENDSEC\n0\nEOF\n";
    return out;
}

int count(const Sketch& s, CurveType type) {
    int n = 0;
    for (const Curve& c : s.curves()) {
        n += c.type == type ? 1 : 0;
    }
    return n;
}

int coincident(const Sketch& s) {
    int n = 0;
    for (const Constraint& c : s.constraints()) {
        n += c.type == ConstraintType::Coincident ? 1 : 0;
    }
    return n;
}

double length(const Sketch& s, const Curve& line) {
    const Point* a = s.point(line.p1);
    const Point* b = s.point(line.p2);
    return std::hypot(b->x - a->x, b->y - a->y);
}

} // namespace

// A closed polyline with a rounded corner: three lines and an arc, held together at their four ends.
TEST(Dxf, APolylineWithABulge) {
    // 0,0 -> 20,0 -> 20,10 (then a quarter circle round 10,10... bulge tan(90/4)) -> 10,20 -> 0,20 -> back
    char digits[32];
    std::snprintf(digits, sizeof digits, "%.17g", std::tan(std::numbers::pi / 8));
    const std::string bulge = digits;
    Sketch s;
    const DxfImport r = addDxf(s, dxfOf("0\nLWPOLYLINE\n90\n5\n70\n1\n"
                                        "10\n0\n20\n0\n"
                                        "10\n20\n20\n0\n"
                                        "10\n20\n20\n10\n42\n" + bulge + "\n"
                                        "10\n10\n20\n20\n"
                                        "10\n0\n20\n20\n"));
    ASSERT_TRUE(r.error.empty()) << r.error;
    EXPECT_EQ(r.lines, 4);
    EXPECT_EQ(r.arcs, 1);
    EXPECT_EQ(count(s, CurveType::Arc), 1);
    EXPECT_EQ(coincident(s), 5);
    for (const Curve& c : s.curves()) {
        if (c.type == CurveType::Arc) {
            const Point* centre = s.point(c.center);
            EXPECT_NEAR(centre->x, 10.0, 1e-9);
            EXPECT_NEAR(centre->y, 10.0, 1e-9);
            EXPECT_NEAR(s.arcRadius(c), 10.0, 1e-9);
            EXPECT_NEAR(s.point(c.p1)->x, 20.0, 1e-9); // counter-clockwise from 20,10 to 10,20
            EXPECT_NEAR(s.point(c.p2)->y, 20.0, 1e-9);
        }
    }
}

TEST(Dxf, UnitsBecomeMillimetres) {
    Sketch s;
    const DxfImport r = addDxf(s, dxfOf("0\nLINE\n10\n0\n20\n0\n11\n2\n21\n0\n", "9\n$INSUNITS\n70\n1\n"));
    ASSERT_TRUE(r.error.empty()) << r.error;
    ASSERT_EQ(s.curves().size(), 1u);
    EXPECT_NEAR(length(s, s.curves()[0]), 50.8, 1e-9);
    EXPECT_TRUE(r.unitSaid);
    // US survey feet are a little longer than feet.
    for (const auto& [unit, mm] : {std::pair{"2", 304.8}, std::pair{"21", 1200000.0 / 3937.0}, std::pair{"15", 1e4}}) {
        Sketch t;
        ASSERT_TRUE(addDxf(t, dxfOf("0\nLINE\n10\n0\n20\n0\n11\n1\n21\n0\n", std::string("9\n$INSUNITS\n70\n") + unit + "\n")).error.empty());
        EXPECT_NEAR(length(t, t.curves()[0]), mm, 1e-9 * mm) << unit;
    }
    EXPECT_FALSE(addDxf(s, dxfOf("0\nLINE\n10\n0\n20\n0\n11\n2\n21\n0\n")).unitSaid);
}

// A block put in twice: turned a quarter turn and twice the size, and mirrored.
TEST(Dxf, BlocksArePlacedWhereTheyAreInserted) {
    const std::string block = "0\nBLOCK\n2\nTick\n10\n1\n20\n0\n0\nLINE\n10\n1\n20\n0\n11\n4\n21\n0\n"
                              "0\nARC\n10\n1\n20\n0\n40\n1\n50\n0\n51\n90\n0\nENDBLK\n";
    Sketch s;
    const DxfImport r = addDxf(s, dxfOf("0\nINSERT\n2\nTick\n10\n100\n20\n0\n41\n2\n42\n2\n50\n90\n"
                                        "0\nINSERT\n2\nTick\n10\n-100\n20\n0\n41\n-1\n",
                                        {}, block));
    ASSERT_TRUE(r.error.empty()) << r.error;
    ASSERT_EQ(r.lines, 2);
    ASSERT_EQ(r.arcs, 2);
    const Curve& turned = s.curves()[0];
    EXPECT_NEAR(s.point(turned.p1)->x, 100.0, 1e-9);
    EXPECT_NEAR(s.point(turned.p2)->x, 100.0, 1e-9);
    EXPECT_NEAR(s.point(turned.p2)->y, 6.0, 1e-9);
    const Curve& arc = s.curves()[1];
    EXPECT_NEAR(s.arcRadius(arc), 2.0, 1e-9);
    const Curve& mirrored = s.curves()[2];
    EXPECT_NEAR(s.point(mirrored.p2)->x, -103.0, 1e-9);
    // The mirrored arc runs from 90 to 180 degrees round -100, 0.
    const Curve& back = s.curves()[3];
    EXPECT_NEAR(s.point(back.p1)->x, -100.0, 1e-9);
    EXPECT_NEAR(s.point(back.p1)->y, 1.0, 1e-9);
    EXPECT_NEAR(s.point(back.p2)->x, -101.0, 1e-9);
}

// An arc drawn on a plane that faces down is seen mirrored from above.
TEST(Dxf, ArcsFacingDown) {
    Sketch s;
    const DxfImport r = addDxf(s, dxfOf("0\nARC\n10\n0\n20\n0\n40\n5\n50\n0\n51\n90\n230\n-1\n"));
    ASSERT_TRUE(r.error.empty()) << r.error;
    ASSERT_EQ(s.curves().size(), 1u);
    const Curve& arc = s.curves()[0];
    EXPECT_NEAR(s.point(arc.p1)->y, 5.0, 1e-9); // from 0,5 round to -5,0
    EXPECT_NEAR(s.point(arc.p2)->x, -5.0, 1e-9);
}

// Partial ellipses, also on a plane facing down, and circles and arcs of a block stretched (and
// mirrored) on insertion: exact ellipses, whole or partial, running the way they are seen.
TEST(Dxf, EllipsesStayExact) {
    char quarter[32];
    std::snprintf(quarter, sizeof quarter, "%.17g", std::numbers::pi / 2);
    const std::string q(quarter);
    const std::string block = "0\nBLOCK\n2\nRound\n10\n0\n20\n0\n0\nCIRCLE\n10\n0\n20\n0\n40\n3\n"
                              "0\nARC\n10\n0\n20\n0\n40\n3\n50\n0\n51\n90\n0\nENDBLK\n";
    Sketch s;
    const DxfImport r = addDxf(s, dxfOf("0\nELLIPSE\n10\n0\n20\n0\n11\n10\n21\n0\n40\n0.5\n41\n0\n42\n" + q + "\n"
                                        "0\nELLIPSE\n10\n0\n20\n0\n11\n10\n21\n0\n40\n0.5\n41\n0\n42\n" + q + "\n230\n-1\n"
                                        "0\nINSERT\n2\nRound\n10\n100\n20\n0\n41\n2\n42\n1\n"
                                        "0\nINSERT\n2\nRound\n10\n-100\n20\n0\n41\n-2\n42\n1\n",
                                        {}, block));
    ASSERT_TRUE(r.error.empty()) << r.error;
    EXPECT_EQ(r.ellipses, 6);
    EXPECT_EQ(r.approximated, 0);
    ASSERT_EQ(s.curves().size(), 6u);
    auto at = [&](Id p) { return P2{s.point(p)->x, s.point(p)->y}; };
    auto expectAt = [&](Id p, P2 want) {
        EXPECT_NEAR(at(p).x, want.x, 1e-9);
        EXPECT_NEAR(at(p).y, want.y, 1e-9);
    };
    const std::vector<Curve> c(s.curves().begin(), s.curves().end());
    expectAt(c[0].p1, {10, 0}); // a quarter, counter-clockwise
    expectAt(c[0].p2, {0, 5});
    expectAt(c[1].p1, {0, -5}); // seen from above it runs clockwise from 10, 0
    expectAt(c[1].p2, {10, 0});
    // The stretched circle: half axes 6 and 3.
    EXPECT_FALSE(hasEnds(c[2]));
    EXPECT_NEAR(length(at(c[2].points[0]) - at(c[2].center)), 6.0, 1e-9);
    EXPECT_NEAR(length(at(c[2].points[1]) - at(c[2].center)), 3.0, 1e-9);
    expectAt(c[3].p1, {106, 0});
    expectAt(c[3].p2, {100, 3});
    // Mirrored, the arc runs from -100, 3 round to -106, 0.
    expectAt(c[5].p1, {-100, 3});
    expectAt(c[5].p2, {-106, 0});
    for (const Curve& k : c) {
        EXPECT_EQ(k.type, CurveType::Ellipse);
    }
}

// Splines come in as splines: of degree 1 as lines, clamped or not as the same curve, periodic ones
// closed, weighted ones (here a quarter circle) through points along them. Ellipses as ellipses; a
// circle of an ellipse as a circle.
TEST(Dxf, SplinesAndEllipses) {
    Sketch s;
    const DxfImport r = addDxf(s, dxfOf("0\nSPLINE\n71\n1\n72\n5\n73\n3\n40\n0\n40\n0\n40\n1\n40\n2\n40\n2\n"
                                        "10\n0\n20\n0\n10\n10\n20\n0\n10\n10\n20\n10\n"
                                        "0\nELLIPSE\n10\n50\n20\n0\n11\n10\n21\n0\n40\n0.5\n"
                                        "0\nELLIPSE\n10\n-50\n20\n0\n11\n0\n21\n7\n40\n1\n"));
    ASSERT_TRUE(r.error.empty()) << r.error;
    EXPECT_EQ(r.approximated, 0);
    EXPECT_EQ(r.ellipses, 1);
    EXPECT_EQ(count(s, CurveType::Circle), 1);
    ASSERT_EQ(count(s, CurveType::Ellipse), 1);
    for (const Curve& c : s.curves()) {
        if (c.type == CurveType::Ellipse) {
            EXPECT_FALSE(hasEnds(c));
            EXPECT_NEAR(s.point(c.center)->x, 50.0, 1e-9);
            EXPECT_NEAR(std::abs(s.point(c.points[0])->x - 50.0), 10.0, 1e-9);
            EXPECT_NEAR(std::abs(s.point(c.points[1])->y), 5.0, 1e-9);
        }
    }
    // The degree-1 spline is its control polygon: two lines from 0,0 to 10,0 to 10,10.
    const Curve& first = s.curves()[0];
    ASSERT_EQ(first.type, CurveType::Line);
    EXPECT_NEAR(s.point(first.p1)->x, 0.0, 1e-9);
    EXPECT_NEAR(length(s, first), 10.0, 1e-9);
    EXPECT_NEAR(length(s, s.curves()[1]), 10.0, 1e-9);

    // A cubic Bezier curve, clamped with its own knots 2..4, then unclamped (uniform knots): each
    // is the curve the file describes.
    Sketch c;
    const DxfImport clamped = addDxf(c, dxfOf("0\nSPLINE\n71\n3\n40\n2\n40\n2\n40\n2\n40\n2\n40\n4\n40\n4\n40\n4\n40\n4\n"
                                              "10\n0\n20\n0\n10\n0\n20\n10\n10\n10\n20\n10\n10\n10\n20\n0\n"
                                              "0\nSPLINE\n71\n3\n40\n0\n40\n1\n40\n2\n40\n3\n40\n4\n40\n5\n40\n6\n40\n7\n40\n8\n"
                                              "10\n20\n20\n0\n10\n25\n20\n10\n10\n30\n20\n0\n10\n35\n20\n10\n10\n40\n20\n0\n"));
    ASSERT_TRUE(clamped.error.empty()) << clamped.error;
    EXPECT_EQ(clamped.splines, 2);
    EXPECT_EQ(clamped.approximated, 0);
    ASSERT_EQ(count(c, CurveType::Spline), 2);
    const auto bezier = splineOf(c, c.curves()[0]);
    const P2 mid = bezier->at((bezier->first() + bezier->last()) / 2);
    EXPECT_NEAR(mid.x, 5.0, 1e-9);
    EXPECT_NEAR(mid.y, 7.5, 1e-9);
    // Uniform cubic over poles 20,0 25,10 30,0 35,10 40,0: it starts at (P0 + 4 P1 + P2) / 6.
    const Curve& uniform = c.curves()[1];
    EXPECT_FALSE(uniform.knots.empty());
    const auto u = splineOf(c, uniform);
    EXPECT_NEAR(u->at(u->first()).x, 25.0, 1e-9);
    EXPECT_NEAR(u->at(u->first()).y, 40.0 / 6.0, 1e-9);
    EXPECT_NEAR(u->at(u->last()).x, 35.0, 1e-9);

    // Periodic: uniform knots, the first three poles repeated at the end. A closed spline, and a
    // region of its own.
    Sketch periodic;
    std::string poles;
    const double square[][2] = {{0, 0}, {20, 0}, {20, 20}, {0, 20}, {0, 0}, {20, 0}, {20, 20}};
    for (const auto& p : square) {
        poles += "10\n" + std::to_string(p[0]) + "\n20\n" + std::to_string(p[1]) + "\n";
    }
    std::string knots;
    for (int i = 0; i < 11; ++i) {
        knots += "40\n" + std::to_string(i) + "\n";
    }
    const DxfImport loop = addDxf(periodic, dxfOf("0\nSPLINE\n70\n3\n71\n3\n" + knots + poles));
    ASSERT_TRUE(loop.error.empty()) << loop.error;
    ASSERT_EQ(periodic.curves().size(), 1u);
    EXPECT_TRUE(periodic.curves()[0].closed);
    EXPECT_EQ(periodic.curves()[0].points.size(), 4u);
    EXPECT_EQ(findRegions(periodic).regions.size(), 1u);

    // A weighted quarter circle of radius 10: a spline through points on it.
    Sketch arc;
    char weight[32];
    std::snprintf(weight, sizeof weight, "%.17g", std::sqrt(0.5));
    const DxfImport quarter = addDxf(arc, dxfOf("0\nSPLINE\n71\n2\n40\n0\n40\n0\n40\n0\n40\n1\n40\n1\n40\n1\n"
                                                "10\n10\n20\n0\n41\n1\n10\n10\n20\n10\n41\n" + std::string(weight) +
                                                "\n10\n0\n20\n10\n41\n1\n"));
    ASSERT_TRUE(quarter.error.empty()) << quarter.error;
    EXPECT_EQ(quarter.approximated, 1);
    ASSERT_EQ(count(arc, CurveType::Spline), 1);
    const auto q = splineOf(arc, arc.curves()[0]);
    std::vector<P2> along;
    q->sample(16, along, nullptr, 200);
    for (const P2& p : along) {
        EXPECT_NEAR(std::hypot(p.x, p.y), 10.0, 1e-4);
    }
}

TEST(Dxf, WhatCannotBeReadChangesNothing) {
    Sketch s;
    s.addLine(0, 0, 1, 1);
    const Sketch before = s;
    EXPECT_FALSE(addDxf(s, "PK\x03\x04 not a dxf").error.empty());
    EXPECT_FALSE(addDxf(s, dxfOf("0\nTEXT\n1\nHello\n")).error.empty());
    EXPECT_FALSE(addDxf(s, "0\nSECTION\n2").error.empty());
    EXPECT_EQ(s, before);
    const DxfImport text = addDxf(s, dxfOf("0\nTEXT\n1\nHello\n0\nCIRCLE\n10\n0\n20\n0\n40\n3\n"));
    EXPECT_TRUE(text.error.empty());
    EXPECT_EQ(text.leftOut.text(), "1 text");
    EXPECT_EQ(text.arcs, 1);
}

// Blocks placed inside themselves a thousand by a thousand times: an error, at once.
TEST(Dxf, BlocksPlacedTooOftenFailQuickly) {
    const std::string minsert = "0\nINSERT\n2\nA\n10\n0\n20\n0\n70\n1000\n71\n1000\n44\n1\n45\n1\n";
    const auto start = std::chrono::steady_clock::now();
    Sketch s;
    const DxfImport nested = addDxf(s, dxfOf(minsert, {}, "0\nBLOCK\n2\nA\n10\n0\n20\n0\n" + minsert + "0\nENDBLK\n"));
    EXPECT_NE(nested.error.find("too many times"), std::string::npos) << nested.error;
    const DxfImport many = addDxf(s, dxfOf(minsert, {}, "0\nBLOCK\n2\nA\n10\n0\n20\n0\n0\nLINE\n10\n0\n20\n0\n11\n0.5\n21\n0\n0\nENDBLK\n"));
    EXPECT_NE(many.error.find("too many for a sketch"), std::string::npos) << many.error;
    EXPECT_TRUE(s.curves().empty());
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::duration<double>(bl::test::timeLimit(5.0)));
}

// A file with one of everything, damaged in many seeded ways: each copy is read, or refused with a
// message, quickly, and what is read is in reach of the origin.
TEST(Dxf, DamagedFilesFailCleanly) {
    char bulge[32];
    std::snprintf(bulge, sizeof bulge, "%.17g", std::tan(std::numbers::pi / 8));
    const std::string original = dxfOf(
        "0\nLWPOLYLINE\n90\n4\n70\n1\n10\n0\n20\n0\n10\n20\n20\n0\n42\n" + std::string(bulge) +
            "\n10\n20\n20\n20\n10\n0\n20\n20\n"
            "0\nPOLYLINE\n70\n0\n0\nVERTEX\n10\n0\n20\n30\n0\nVERTEX\n10\n10\n20\n35\n42\n0.5\n0\nVERTEX\n10\n20\n20\n30\n0\nSEQEND\n"
            "0\nCIRCLE\n10\n5\n20\n5\n40\n2\n"
            "0\nARC\n10\n0\n20\n0\n40\n8\n50\n10\n51\n80\n230\n-1\n"
            "0\nELLIPSE\n10\n40\n20\n0\n11\n10\n21\n0\n40\n0.5\n41\n0\n42\n3.14159\n"
            "0\nSPLINE\n71\n3\n40\n0\n40\n0\n40\n0\n40\n0\n40\n1\n40\n1\n40\n1\n40\n1\n"
            "10\n0\n20\n50\n10\n10\n20\n60\n10\n20\n20\n40\n10\n30\n20\n50\n"
            "0\nINSERT\n2\nB\n10\n60\n20\n0\n41\n2\n42\n2\n50\n30\n"
            "0\nINSERT\n2\nB\n10\n60\n20\n40\n70\n3\n71\n2\n44\n5\n45\n5\n",
        "9\n$INSUNITS\n70\n4\n",
        "0\nBLOCK\n2\nB\n10\n0\n20\n0\n0\nLINE\n10\n0\n20\n0\n11\n3\n21\n0\n0\nARC\n10\n0\n20\n0\n40\n3\n50\n0\n51\n90\n"
        "0\nINSERT\n2\nB\n10\n1\n20\n1\n41\n0.5\n42\n0.5\n0\nENDBLK\n");
    {
        Sketch s;
        const DxfImport whole = addDxf(s, original);
        ASSERT_TRUE(whole.error.empty()) << whole.error;
        ASSERT_GT(whole.curves(), 10);
    }

    std::vector<std::string> lines;
    for (std::size_t at = 0; at < original.size();) {
        const std::size_t end = original.find('\n', at);
        lines.push_back(original.substr(at, end - at));
        at = end + 1;
    }
    const char* const values[] = {"nan", "inf", "-inf", "1e308", "-1e308", "1e13", "999999999", "-999999999", "0", "-1",
                                  "", "x", "1000", "1e-300", "2147483648", "BLOCK", "INSERT", "SEQEND", "B", "71"};
    std::mt19937 rng(20261209u);
    const auto pick = [&rng](std::size_t n) { return std::uniform_int_distribution<std::size_t>(0, n - 1)(rng); };
    const auto start = std::chrono::steady_clock::now();
    int read = 0, refused = 0;
    for (int round = 0; round < 400; ++round) {
        std::vector<std::string> damaged = lines;
        const std::size_t changes = 1 + pick(4);
        for (std::size_t c = 0; c < changes && !damaged.empty(); ++c) {
            const std::size_t i = pick(damaged.size());
            switch (pick(5)) {
            case 0: damaged.erase(damaged.begin() + static_cast<std::ptrdiff_t>(i)); break;
            case 1: damaged.insert(damaged.begin() + static_cast<std::ptrdiff_t>(i), damaged[i]); break;
            case 2: std::swap(damaged[i], damaged[pick(damaged.size())]); break;
            default: damaged[i] = values[pick(std::size(values))]; break;
            }
        }
        std::string text;
        for (const std::string& l : damaged) {
            text += l + '\n';
        }
        if (round % 7 == 0) {
            text.resize(pick(text.size() + 1)); // cut off anywhere
        }
        Sketch s;
        const DxfImport r = addDxf(s, text);
        SCOPED_TRACE(round);
        if (!r.error.empty()) {
            ++refused;
            EXPECT_TRUE(s.curves().empty());
            continue;
        }
        ++read;
        for (const Point& p : s.points()) {
            ASSERT_TRUE(std::isfinite(p.x) && std::isfinite(p.y));
            ASSERT_LE(std::max(std::abs(p.x), std::abs(p.y)), 1e12);
        }
    }
    EXPECT_GT(read, 50);
    EXPECT_GT(refused, 10);
    EXPECT_LT(std::chrono::steady_clock::now() - start, std::chrono::seconds(20));
}
