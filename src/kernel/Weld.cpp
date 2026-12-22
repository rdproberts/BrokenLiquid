#include "kernel/Weld.h"

#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Lin.hxx>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <stdexcept>
#include <tuple>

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

// From where to where a shape reaches along an axis.
std::pair<double, double> along(const TopoDS_Shape& shape, const gp_Ax1& axis) {
    gp_Trsf place;
    place.SetTransformation(gp_Ax3(axis.Location(), axis.Direction()));
    Bnd_Box box;
    BRepBndLib::AddOptimal(shape.Moved(TopLoc_Location(place)), box, false, false);
    check(!box.IsVoid(), "The member has no material left.");
    double x0, y0, z0, x1, y1, z1;
    box.SetGap(0);
    box.Get(x0, y0, z0, x1, y1, z1);
    return {z0, z1};
}

double angleBetween(const gp_Dir& a, const gp_Dir& b) { // of the lines, in degrees
    return std::atan2(gp_Vec(a).Crossed(gp_Vec(b)).Magnitude(), std::abs(a.Dot(b))) / degree;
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

// How far the section reaches along `n`, counting only what lies from `low` to `high` along `across`.
double reachWithin(const Stock& m, const gp_Dir& n, const gp_Dir& across, double low, double high) {
    const gp_Ax3 frame(gp_Pnt().Translated(-m.x * gp_Vec(m.frame.XDirection()) - m.y * gp_Vec(m.frame.YDirection())),
                       m.frame.Direction(), m.frame.XDirection());
    gp_Ax3 placed = frame;
    if (!m.frame.Direct()) {
        placed.YReverse();
    }
    const auto profile = profileOf(sectionSketch(m.section), placed);
    const double size = 4 * (m.section.width + m.section.height + std::hypot(m.x, m.y));
    const gp_Ax2 axes(gp_Pnt().Translated(low * gp_Vec(across) - size * gp_Vec(n) - size * gp_Vec(across.Crossed(n))), across, n);
    const auto slab = BRepPrimAPI_MakeBox(axes, 2 * size, 2 * size, high - low).Shape();
    const auto part = BRepAlgoAPI_Common(profile.faces.front(), slab).Shape();
    check(TopExp_Explorer(part, TopAbs_FACE).More(), "The plate would pass beside the members. Change its position.");
    return along(part, gp_Ax1(gp_Pnt(), n)).second;
}

gp_Pnt centre(const Stock& m, int end) {
    const auto& plane = m.ends[end];
    const auto normal = plane.Axis().Direction();
    const auto d = m.frame.Direction();
    const double dot = d.Dot(normal);
    check(std::abs(dot) > eps, "Choose an end plane that crosses the member.");
    return m.frame.Location().Translated(gp_Vec(d) * (gp_Vec(m.frame.Location(), plane.Location()).Dot(normal) / dot));
}

NamedShape bevel(NamedShape shape, const gp_Pln& plane, double span, const std::string& name, bool required = true) {
    const auto axes = plane.Position();
    auto origin = axes.Location().Translated(-span * (gp_Vec(axes.XDirection()) + gp_Vec(axes.YDirection())));
    BRepPrimAPI_MakeBox box(gp_Ax2(origin, axes.Direction(), axes.XDirection()), 2*span, 2*span, span);
    NamedShape tool{box.Shape()};
    tool.add(box.BottomFace(), name);
    auto out = cut(shape, tool);
    check(!out.isNull() && (!required || !out.find(name).empty()), "The angled cut does not cross the member.");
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
    struct End {
        size_t member;
        int end;
        gp_Dir out; // points out of the stock at the corner
    };
    std::vector<std::pair<gp_Pnt, std::vector<End>>> corners;
    for (size_t i = 0; i < members.size(); ++i) {
        const auto& m = members[i];
        for (int end : {0, 1}) {
            if (m.sweep) {
                continue;
            }
            const auto p = end ? m.end : m.frame.Location();
            auto at = std::find_if(corners.begin(), corners.end(), [&](const auto& c) { return c.first.Distance(p) <= eps; });
            if (at == corners.end()) {
                at = corners.insert(corners.end(), {p, {}});
            }
            at->second.push_back({i, end, end ? m.frame.Direction() : m.frame.Direction().Reversed()});
        }
    }
    for (auto& [p, ends] : corners) {
        // Two members in one line run through: the others end at their sides.
        std::vector<End> through;
        for (size_t i = 0; i < ends.size() && ends.size() > 2 && through.empty(); ++i) {
            for (size_t j = i + 1; j < ends.size() && through.empty(); ++j) {
                if (ends[i].out.IsOpposite(ends[j].out, eps)) {
                    through = {ends[i], ends[j]};
                    ends.erase(ends.begin() + j);
                    ends.erase(ends.begin() + i);
                }
            }
        }
        for (size_t i = 0; i < ends.size(); ++i) {
            const auto& u = ends[i].out;
            std::vector<gp_Pln> cuts;
            for (const auto& other : through) {
                const auto plane = trimPlane(members[ends[i].member], ends[i].end, members[other.member]);
                cuts.push_back(gp_Pln(plane.Location().Translated(-gap * gp_Vec(plane.Axis().Direction())), plane.Axis().Direction()));
            }
            double reach = 0;
            bool shorter = false, longer = false;
            for (size_t j = 0; j < ends.size(); ++j) {
                const auto& v = ends[j].out;
                if (i == j || u.IsParallel(v, eps)) {
                    continue;
                }
                if (style == JointStyle::Mitre) {
                    const gp_Dir n(gp_Vec(u) - gp_Vec(v));
                    cuts.push_back(gp_Pln(p.Translated(-0.5 * gap * gp_Vec(n)), n));
                    continue;
                }
                check(u.IsNormal(v, eps), "Butt corners need perpendicular members. Use a mitre instead.");
                const auto& other = members[ends[j].member];
                if ((i < j) != (style == JointStyle::First)) { // ends at the side of the other
                    const double at = -extent(other, u.Reversed()) - gap;
                    reach = shorter ? std::min(reach, at) : at;
                    shorter = true;
                } else if (!shorter && through.empty()) { // covers the end of the other
                    const double at = extent(other, u);
                    reach = longer ? std::max(reach, at) : at;
                    longer = true;
                }
            }
            if (shorter || longer) {
                cuts.push_back(gp_Pln(p.Translated(reach * gp_Vec(u)), u));
            }
            if (!cuts.empty()) {
                auto& m = members[ends[i].member];
                m.ends[ends[i].end] = cuts.front();
                m.more[ends[i].end].assign(cuts.begin() + 1, cuts.end());
            }
        }
    }
}

namespace {
// From the axis of a bend to the middle of the section.
double middleRadius(const Stock& m) {
    gp_Ax3 frame = m.frame;
    frame.Translate(-m.x * gp_Vec(m.frame.XDirection()) - m.y * gp_Vec(m.frame.YDirection()));
    GProp_GProps props;
    BRepGProp::SurfaceProperties(profileOf(sectionSketch(m.section), frame).faces.front(), props);
    return gp_Lin(m.bend).Distance(props.CentreOfMass());
}
} // namespace

NamedShape makeStock(Stock& m) {
    auto frame = m.frame;
    m.flat[0] = m.flat[1] = true;
    const auto section = sectionSketch(m.section);
    const auto d = frame.Direction();
    const auto shift = -m.x * gp_Vec(frame.XDirection()) - m.y * gp_Vec(frame.YDirection());
    if (m.sweep) {
        frame.Translate(shift);
        const auto profile = profileOf(section, frame);
        auto shape = revolve(profile, m.bend, m.sweep, m.key, "Section");
        check(!shape.isNull() && isValid(shape.shape) && withinModelLimit(shape.shape),
              "The section cannot follow this arc. Try a larger bend radius.");
        // As long as the line through the middle of the section, which need not be the line that was drawn.
        m.from = 0;
        m.to = m.sweep;
        m.length = m.sweep * middleRadius(m);
        m.made = shape.shape;
        return shape;
    }
    gp_Pnt p[2] = {centre(m, 0), centre(m, 1)};
    const double length = gp_Vec(p[0], p[1]).Dot(d);
    check(length > eps, "The ends cross. Shorten the cuts or reduce the gap.");
    double allowance[2]{};
    for (int i : {0, 1}) {
        const auto normal = m.ends[i].Axis().Direction();
        const double cosine = std::abs(normal.Dot(d));
        m.angles[i] = angleBetween(normal, d);
        if (m.angles[i] >= eps) {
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
    const double start = gp_Vec(m.frame.Location(), p[0]).Dot(d);
    m.from = start - allowance[0];
    m.to = start + length + allowance[1];
    if (!m.more[0].empty() || !m.more[1].empty()) {
        for (int i : {0, 1}) {
            int count = 1;
            for (const auto& plane : m.more[i]) {
                shape = bevel(shape, plane, span, m.key + (i ? "/EndCap/" : "/StartCap/") + std::to_string(++count), false);
            }
        }
        std::tie(m.from, m.to) = along(shape.shape, gp_Ax1(m.frame.Location(), d));
        m.length = m.to - m.from;
    }
    m.made = shape.shape;
    return shape;
}

Stock movedStock(const Stock& stock, const gp_Trsf& move, const TopoDS_Shape& shape) {
    Stock m = stock;
    const double scale = std::abs(move.ScaleFactor());
    m.frame.Transform(move);
    m.end.Transform(move);
    for (int i : {0, 1}) {
        m.ends[i].Transform(move);
        for (auto& plane : m.more[i]) {
            plane.Transform(move);
        }
    }
    m.bend.Transform(move);
    if (move.IsNegative()) { // a mirror turns the other way round
        m.bend.Reverse();
    }
    if (std::abs(scale - 1) > eps) {
        auto& s = m.section;
        for (double* size : {&s.width, &s.height, &s.wall, &s.flange, &m.x, &m.y, &m.length}) {
            *size *= scale;
        }
        if (!m.sweep) {
            m.from *= scale;
            m.to *= scale;
        }
        if (s.shape == "sketch") {
            Sketch old;
            check(Sketch::fromJson(nlohmann::json::parse(s.sketch), old), "Check the saved profile sketch.");
            for (auto& point : old.points()) {
                point.x *= scale;
                point.y *= scale;
            }
            for (auto& curve : old.curves()) {
                curve.radius *= scale;
            }
            s.sketch = old.toJson().dump();
        }
        char text[80];
        std::snprintf(text, sizeof text, " \u00d7 %.6g", scale);
        s.name += text;
    }
    m.made = shape;
    return m;
}

Stock workedStock(const Stock& stock, const TopoDS_Shape& shape) {
    Stock m = stock;
    double from = m.to, to = m.from;
    if (m.sweep) {
        const gp_Vec start(m.bend.Location(), m.frame.Location()), axis(m.bend.Direction());
        const gp_Vec x = start - axis * start.Dot(axis), y = axis.Crossed(x);
        for (TopExp_Explorer it(shape, TopAbs_EDGE); it.More(); it.Next()) {
            const BRepAdaptor_Curve curve(TopoDS::Edge(it.Current()));
            for (int i = 0; i <= 16; ++i) {
                const gp_Vec v(m.bend.Location(), curve.Value(curve.FirstParameter() + (curve.LastParameter() - curve.FirstParameter()) * i / 16));
                double angle = std::atan2(v.Dot(y), v.Dot(x));
                if (angle < 0.5 * m.sweep - std::numbers::pi) {
                    angle += 2 * std::numbers::pi;
                }
                from = std::min(from, angle);
                to = std::max(to, angle);
            }
        }
    } else {
        std::tie(from, to) = along(shape, gp_Ax1(m.frame.Location(), m.frame.Direction()));
    }
    const double unit = m.sweep ? middleRadius(m) : 1, slack = 1e-4 / unit;
    const bool cut[2] = {from > m.from + slack, to < m.to - slack};
    from = cut[0] ? from : m.from;
    to = cut[1] ? to : m.to;
    if (!cut[0] && !cut[1]) {
        return m;
    }
    m.from = from;
    m.to = to;
    m.length = std::max(0.0, to - from) * unit;
    for (int i : {0, 1}) {
        if (!cut[i]) {
            continue;
        }
        // The largest flat face at the new end, for the angle of the saw.
        m.flat[i] = false;
        m.more[i].clear();
        gp_Ax1 out(m.frame.Location(), m.frame.Direction());
        if (m.sweep) {
            out = gp_Ax1(m.frame.Location(), m.frame.Direction()).Rotated(m.bend, i ? to : from);
        }
        const double end = m.sweep ? 0 : i ? to : from;
        double best = 0;
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
            const auto face = TopoDS::Face(it.Current());
            const auto plane = planeOfFace(face);
            if (!plane || plane->Axis().Direction().Dot(out.Direction()) * (i ? 1 : -1) < 0.05) {
                continue;
            }
            const auto [low, high] = along(face, out);
            const double area = signatureOf(face).area;
            if (std::abs((i ? high : low) - end) < 1e-3 && area > best) {
                best = area;
                m.ends[i] = *plane;
                m.angles[i] = angleBetween(plane->Axis().Direction(), out.Direction());
                m.flat[i] = !m.sweep;
            }
        }
    }
    return m;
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
    check(m.angles[end] < eps && m.more[end].empty() && m.flat[end], "Cap an open end with a square cut.");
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
    // Intersect the two inside walls, where the plate meets them, then measure the legs along them.
    const double low = position - thickness/2, high = position + thickness/2;
    const double reachA = reachWithin(a, gp_Dir(sideA), gp_Dir(n), low, high);
    const double reachB = reachWithin(b, gp_Dir(sideB), gp_Dir(n), low, high);
    const auto origin = corner.Translated((reachB*u + reachA*v) / sine + low*n);
    // Each leg has to lie on its member.
    for (const bool first : {true, false}) {
        const auto& m = first ? a : b;
        const auto& d = first ? u : v;
        const double base = gp_Vec(corner, m.frame.Location()).Dot(d), turn = gp_Vec(m.frame.Direction()).Dot(d);
        const double nearest = base + turn * (turn > 0 ? m.from : m.to), farthest = base + turn * (turn > 0 ? m.to : m.from);
        const double leg = (first ? reachB + reachA * u.Dot(v) : reachA + reachB * u.Dot(v)) / sine;
        check(leg + 0.5 * size > nearest, "The members do not reach the corner where the gusset would sit.");
        check(leg + size < farthest + 1e-4, "The gusset is longer than a member. Use a smaller size.");
    }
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
