#include "kernel/Weld.h"

#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <stdexcept>

namespace bl::kernel {
namespace {
using sketch::P2;
using sketch::Sketch;
constexpr double eps = 1e-6;
constexpr double degree = std::numbers::pi / 180;

void check(bool valid, const char* message) {
    if (!valid) {
        throw std::runtime_error(message);
    }
}

void loop(Sketch& s, const std::vector<P2>& points) {
    auto from = points.back();
    for (auto p : points) {
        s.addLine(from.x, from.y, p.x, p.y);
        from = p;
    }
}

void rectangle(Sketch& s, double x, double y, double c = 0) {
    if (c > eps) {
        loop(s, {{-x+c,-y}, {x-c,-y}, {x,-y+c}, {x,y-c}, {x-c,y}, {-x+c,y}, {-x,y-c}, {-x,-y+c}});
    } else {
        loop(s, {{-x,-y}, {x,-y}, {x,y}, {-x,y}});
    }
}

Profile profileOf(const Sketch& sketch, const gp_Ax3& frame) {
    const auto contours = sketch::findRegions(sketch);
    auto profile = buildProfile(sketch, frame, contours, defaultRegions(contours));
    check(profile.faces.size() == 1, "Draw one closed section, with closed loops for any openings.");
    return profile;
}

NamedShape prism(const Sketch& sketch, const gp_Ax3& frame, double distance, const std::string& key) {
    auto shape = extrude(profileOf(sketch, frame), frame.Direction(), distance, key, "Section");
    check(!shape.isNull() && withinModelLimit(shape.shape), "The section could not be extruded to that length.");
    return shape;
}

double extent(const Stock& m, const gp_Dir& n) {
    const auto& s = m.section;
    const double x = m.frame.XDirection().Dot(n), y = m.frame.YDirection().Dot(n);
    // A sketch origin need not be its centre, and an angle can have an
    // empty corner. Measure their support in the actual cutting direction.
    if (s.shape == "sketch" || s.shape == "angle" || s.shape == "channel" ||
        s.shape == "i" || s.shape == "h") {
        const auto scale = std::hypot(x, y);
        if (scale < eps) {
            return 0;
        }
        const gp_Ax3 local(gp_Pnt(), gp_Dir(0, 0, 1), gp_Dir(x, -y, 0));
        const auto profile = profileOf(sectionSketch(s), local);
        return scale * computeStats(profile.faces.front()).bbox[3] - m.x * x - m.y * y;
    }
    const double support = s.shape == "round" || s.shape == "pipe"
                               ? s.width * std::hypot(x, y) : s.width * std::abs(x) + s.height * std::abs(y);
    return 0.5 * support - m.x * x - m.y * y;
}

gp_Pnt centre(const Stock& m, int end) {
    const auto& plane = m.ends[end];
    const auto normal = plane.Axis().Direction();
    const auto d = m.frame.Direction();
    const double dot = d.Dot(normal);
    check(std::abs(dot) > eps, "Choose an end plane that crosses the member.");
    return m.frame.Location().Translated(gp_Vec(d) * (gp_Vec(m.frame.Location(), plane.Location()).Dot(normal) / dot));
}

NamedShape bevel(NamedShape shape, const gp_Pln& plane, double span, const std::string& name) {
    const auto axes = plane.Position();
    auto origin = axes.Location().Translated(-span * (gp_Vec(axes.XDirection()) + gp_Vec(axes.YDirection())));
    BRepPrimAPI_MakeBox box(gp_Ax2(origin, axes.Direction(), axes.XDirection()), 2*span, 2*span, span);
    NamedShape tool{box.Shape()};
    tool.add(box.BottomFace(), name);
    auto out = cut(shape, tool);
    check(!out.isNull() && !out.find(name).empty(), "The angled cut does not cross the member.");
    return out;
}

} // namespace

Sketch sectionSketch(const StockSection& section) {
    Sketch s;
    const auto& kind = section.shape;
    const double x = section.width / 2, y = section.height / 2, w = section.wall, t = section.flange;
    if (kind == "sketch") {
        std::string why;
        check(Sketch::fromJson(nlohmann::json::parse(section.sketch), s, &why), "Check the saved profile sketch.");
        return s;
    }
    check(x > eps && y > eps, "Enter a positive section width and height.");
    if (kind == "flat") {
        rectangle(s, x, y);
        return s;
    }
    check(w > eps && w < std::min(x, y), "The wall must be thinner than half the section.");
    if (kind == "tube") {
        rectangle(s, x, y);
        rectangle(s, x-w, y-w);
    } else if (kind == "round" || kind == "pipe") {
        s.addCircle(0, 0, x);
        s.addCircle(0, 0, x-w);
    } else if (kind == "angle") {
        loop(s, {{-x,-y}, {x,-y}, {x,-y+w}, {-x+w,-y+w}, {-x+w,y}, {-x,y}});
    } else {
        check(t > eps && t < y, "The flanges must fit within the section.");
        if (kind == "channel") {
            loop(s, {{-x,-y}, {x,-y}, {x,-y+t}, {-x+w,-y+t}, {-x+w,y-t}, {x,y-t}, {x,y}, {-x,y}});
        } else {
            check(kind == "i" || kind == "h", "Choose a section from the profile library.");
            const double a = w / 2;
            loop(s, {{-x,-y}, {x,-y}, {x,-y+t}, {a,-y+t}, {a,y-t}, {x,y-t},
                     {x,y}, {-x,y}, {-x,y-t}, {-a,y-t}, {-a,-y+t}, {-x,-y+t}});
        }
    }
    return s;
}

void joinStock(std::vector<Stock>& members, JointStyle style, double gap) {
    if (style == JointStyle::Separate) {
        return;
    }
    for (size_t i = 0; i < members.size(); ++i) {
        auto& a = members[i];
        for (size_t j = i + 1; j < members.size(); ++j) {
            auto& b = members[j];
            if (a.sweep || b.sweep) {
                continue;
            }
            for (int ai : {0, 1}) {
                for (int bi : {0, 1}) {
                    const auto p = ai ? a.end : a.frame.Location();
                    if (p.Distance(bi ? b.end : b.frame.Location()) > eps) {
                        continue;
                    }
                    // Both directions point out of their own stock at the corner.
                    const auto u = ai ? a.frame.Direction() : a.frame.Direction().Reversed();
                    const auto v = bi ? b.frame.Direction() : b.frame.Direction().Reversed();
                    if (u.IsParallel(v, eps)) {
                        continue;
                    }
                    if (style == JointStyle::Mitre) {
                        const gp_Dir n(gp_Vec(u) - gp_Vec(v));
                        a.ends[ai] = gp_Pln(p.Translated(-0.5*gap*gp_Vec(n)), n);
                        b.ends[bi] = gp_Pln(p.Translated(0.5*gap*gp_Vec(n)), n.Reversed());
                    } else {
                        check(u.IsNormal(v, eps), "Butt corners need perpendicular members. Use a mitre instead.");
                        const bool first = style == JointStyle::First;
                        const double da = first ? extent(b, u) : -extent(b, u.Reversed()) - gap;
                        const double db = first ? -extent(a, v.Reversed()) - gap : extent(a, v);
                        a.ends[ai] = gp_Pln(p.Translated(da*gp_Vec(u)), u);
                        b.ends[bi] = gp_Pln(p.Translated(db*gp_Vec(v)), v);
                    }
                }
            }
        }
    }
}

NamedShape makeStock(Stock& m) {
    auto frame = m.frame;
    const auto section = sectionSketch(m.section);
    const auto d = frame.Direction();
    const auto shift = -m.x * gp_Vec(frame.XDirection()) - m.y * gp_Vec(frame.YDirection());
    if (m.sweep) {
        frame.Translate(shift);
        auto shape = revolve(profileOf(section, frame), m.bend, m.sweep, m.key, "Section");
        check(!shape.isNull() && isValid(shape.shape) && withinModelLimit(shape.shape),
              "The section cannot follow this arc. Try a larger bend radius.");
        return shape;
    }
    gp_Pnt p[2] = {centre(m, 0), centre(m, 1)};
    const double length = gp_Vec(p[0], p[1]).Dot(d);
    check(length > eps, "The ends cross. Shorten the cuts or reduce the gap.");
    double allowance[2]{};
    for (int i : {0, 1}) {
        const auto normal = m.ends[i].Axis().Direction();
        const double cosine = std::abs(normal.Dot(d));
        m.angles[i] = std::acos(std::clamp(cosine, 0., 1.)) / degree;
        if (!normal.IsParallel(d, eps)) {
            allowance[i] = extent(m, normal.Reversed()) / cosine;
        }
    }
    // Cut length is the longest axial extent of the finished piece.
    m.length = length + allowance[0] + allowance[1];
    check(m.length > eps, "The two saw cuts leave no stock.");
    const double span = 4 * (m.length + m.section.width + m.section.height + std::hypot(m.x, m.y));
    frame.SetLocation(p[0].Translated(shift - (allowance[0] + 1) * gp_Vec(d)));
    if (m.angles[0] < eps) {
        frame.SetLocation(p[0].Translated(shift));
    }
    auto shape = prism(section, frame, m.length + (m.angles[0] >= eps) + (m.angles[1] >= eps), m.key);
    for (int i : {0, 1}) {
        if (m.angles[i] >= eps) {
            shape = bevel(shape, m.ends[i], span, m.key + (i ? "/EndCap" : "/StartCap"));
        }
    }
    return shape;
}

gp_Pln trimPlane(const Stock& member, int end, const Stock& target) {
    check(!target.sweep, "For a bent target, pick a flat face.");
    auto d = gp_Vec(member.frame.Direction());
    if (end == 0) {
        d.Reverse();
    }
    const gp_Vec along(target.frame.Direction());
    const auto normal = d - d.Dot(along) * along;
    check(normal.Magnitude() > eps, "Parallel members have no crossing side. Pick a face instead.");
    const gp_Dir n(normal);
    return gp_Pln(target.frame.Location().Translated(-extent(target, n.Reversed()) * gp_Vec(n)), n);
}

NamedShape endCap(const Stock& m, int end, double thickness, double inset, double chamfer,
                   const std::string& key) {
    const auto& s = m.section;
    const bool round = s.shape == "round" || s.shape == "pipe";
    check(round || s.shape == "tube", "Select a hollow tube or pipe for the cap.");
    check(m.angles[end] < eps, "Cap an open end with a square cut.");
    const auto x = s.width/2 - inset, y = s.height/2 - inset;
    check(thickness > eps && inset >= 0 && inset < s.wall && chamfer >= 0 && chamfer < std::min(x, y),
          "Use a positive thickness, inset smaller than the wall and a chamfer that fits the corners.");
    auto frame = m.frame;
    if (m.sweep && end) {
        frame.Rotate(m.bend, m.sweep);
    }
    if (!m.sweep) {
        frame.SetLocation(centre(m, end));
    }
    const auto normal = end ? frame.Direction() : frame.Direction().Reversed();
    auto p = frame.Location().Translated(-m.x*gp_Vec(frame.XDirection()) - m.y*gp_Vec(frame.YDirection()));
    Sketch sCap;
    if (round) {
        sCap.addCircle(0, 0, x);
    } else {
        rectangle(sCap, x, y, chamfer);
    }
    return prism(sCap, gp_Ax3(p, normal, frame.XDirection()), thickness, key);
}

NamedShape gusset(const Stock& a, const Stock& b, double size, double thickness, double position,
                  double clip, const std::string& key) {
    check(!a.sweep && !b.sweep && !a.frame.Direction().IsParallel(b.frame.Direction(), eps),
          "Choose two straight members that form a corner.");
    check(thickness > eps && size > eps && clip >= 0 && 2*clip < size,
          "Use positive gusset sizes and a corner clip smaller than half the leg.");
    gp_Vec u(a.frame.Direction()), v(b.frame.Direction());
    const auto p = a.frame.Location(), q = b.frame.Location();
    const double dot = u.Dot(v);
    const auto offset = gp_Vec(p, q);
    const auto corner = p.Translated(((offset.Dot(u) - dot * offset.Dot(v)) / (1 - dot*dot)) * u);
    check(std::abs(offset.Dot(u.Crossed(v).Normalized())) < eps, "The member axes must lie in one plane.");
    if (gp_Vec(corner, p).Dot(u) + gp_Vec(corner, a.end).Dot(u) < 0) {
        u.Reverse();
    }
    if (gp_Vec(corner, q).Dot(v) + gp_Vec(corner, b.end).Dot(v) < 0) {
        v.Reverse();
    }
    const auto n = u.Crossed(v).Normalized();
    const auto sideA = n.Crossed(u), sideB = v.Crossed(n);
    const double sine = sideA.Dot(v);
    // Intersect the two inside walls, then measure the legs along them.
    const auto origin = corner.Translated((extent(b, gp_Dir(sideB))*u + extent(a, gp_Dir(sideA))*v) / sine +
                                          (position - thickness/2)*n);
    const auto point = [&](double x, double y) { return P2{x + y*u.Dot(v), y*sine}; };
    Sketch plate;
    if (clip > eps) {
        loop(plate, {{0,0}, point(size-clip,0), point(size-clip,clip),
                     point(clip,size-clip), point(0,size-clip)});
    } else {
        loop(plate, {{0,0}, point(size,0), point(0,size)});
    }
    return prism(plate, gp_Ax3(origin, gp_Dir(n), gp_Dir(u)), thickness, key);
}

} // namespace bl::kernel
