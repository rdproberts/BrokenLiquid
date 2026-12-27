#include "kernel/Weld.h"

#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAlgoAPI_Common.hxx>
#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <BRepFilletAPI_MakeFillet2d.hxx>
#include <BRepGProp.hxx>
#include <BRepOffsetAPI_MakeOffset.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepTools.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <Bnd_Box.hxx>
#include <GProp_GProps.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <TopExp.hxx>
#include <TopExp_Explorer.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>
#include <gp_Lin.hxx>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <initializer_list>
#include <mutex>
#include <numbers>
#include <stdexcept>
#include <tuple>
#include <unordered_map>
#include <utility>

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

struct Corner {
    P2 at;
    double radius = 0;
};

// A closed line with rounded corners, round by the left.
void roundedLoop(Sketch& s, const std::vector<Corner>& corners) {
    const size_t n = corners.size();
    std::vector<std::array<P2, 2>> cut(n); // where a corner's round begins and ends
    for (size_t i = 0; i < n; ++i) {
        const P2 p = corners[i].at, a = corners[(i + n - 1) % n].at, b = corners[(i + 1) % n].at;
        const double r = corners[i].radius, la = std::hypot(a.x - p.x, a.y - p.y), lb = std::hypot(b.x - p.x, b.y - p.y);
        cut[i] = {P2{p.x + (a.x - p.x) / la * r, p.y + (a.y - p.y) / la * r}, P2{p.x + (b.x - p.x) / lb * r, p.y + (b.y - p.y) / lb * r}};
    }
    for (size_t i = 0; i < n; ++i) {
        const P2 from = cut[(i + n - 1) % n][1], to = cut[i][0], p = corners[i].at;
        if (std::hypot(to.x - from.x, to.y - from.y) > eps) {
            s.addLine(from.x, from.y, to.x, to.y);
        }
        if (corners[i].radius > eps) { // all corners are square ones
            const P2 next = cut[i][1];
            const P2 centre{to.x + next.x - p.x, to.y + next.y - p.y};
            const double turn = (p.x - to.x) * (next.y - p.y) - (p.y - to.y) * (next.x - p.x);
            if (turn > 0) {
                s.addArc(centre.x, centre.y, to.x, to.y, next.x, next.y);
            } else {
                s.addArc(centre.x, centre.y, next.x, next.y, to.x, to.y);
            }
        }
    }
}

void roundedBox(Sketch& s, double x, double y, double r) {
    roundedLoop(s, {{{-x, -y}, r}, {{x, -y}, r}, {{x, y}, r}, {{-x, y}, r}});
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
        s.shape == "i" || s.shape == "h" || (s.shape == "tube" && s.corner > 0 && std::abs(x) > eps && std::abs(y) > eps)) {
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
    std::string why;
    auto out = cut(shape, tool, &why);
    if (out.isNull()) {
        throw std::runtime_error("The angled cut failed: " + why + ".");
    }
    check(!required || !out.find(name).empty(), "The angled cut does not cross the member.");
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
    const double corner = section.corner, root = section.root, toe = section.toe;
    check(corner >= 0 && root >= 0 && toe >= 0, "The corner radii of the section must not be negative.");
    if (kind == "tube") {
        if (corner > eps) {
            check(corner < std::min(x, y), "The corner radius must be less than half the section.");
            roundedBox(s, x, y, corner);
            if (corner - w > eps) {
                roundedBox(s, x-w, y-w, corner-w);
            } else {
                rectangle(s, x-w, y-w);
            }
        } else {
            rectangle(s, x, y);
            rectangle(s, x-w, y-w);
        }
    } else if (kind == "round" || kind == "pipe") {
        s.addCircle(0, 0, x);
        s.addCircle(0, 0, x-w);
    } else if (kind == "angle" && section.rounded()) {
        check(toe < w && root + toe < 2*std::min(x, y) - w, "The radii of the section are too large.");
        roundedLoop(s, {{{-x,-y}}, {{x,-y}}, {{x,-y+w}, toe}, {{-x+w,-y+w}, root}, {{-x+w,y}, toe}, {{-x,y}}});
    } else if (kind == "angle") {
        loop(s, {{-x,-y}, {x,-y}, {x,-y+w}, {-x+w,-y+w}, {-x+w,y}, {-x,y}});
    } else {
        check(t > eps && t < y, "The flanges must fit within the section.");
        if (kind == "channel" && section.rounded()) {
            check(corner + root < 2*x && root < y - t && corner < y, "The radii of the section are too large.");
            roundedLoop(s, {{{-x,-y}, corner}, {{x,-y}}, {{x,-y+t}}, {{-x+w,-y+t}, root}, {{-x+w,y-t}, root}, {{x,y-t}}, {{x,y}}, {{-x,y}, corner}});
        } else if (kind == "channel") {
            loop(s, {{-x,-y}, {x,-y}, {x,-y+t}, {-x+w,-y+t}, {-x+w,y-t}, {x,y-t}, {x,y}, {-x,y}});
        } else {
            check(kind == "i" || kind == "h", "Choose a section from the profile library.");
            const double a = w / 2;
            if (section.rounded()) {
                check(root < x - a && root < y - t, "The radii of the section are too large.");
                roundedLoop(s, {{{-x,-y}}, {{x,-y}}, {{x,-y+t}}, {{a,-y+t}, root}, {{a,y-t}, root}, {{x,y-t}},
                                            {{x,y}}, {{-x,y}}, {{-x,y-t}}, {{-a,y-t}, root}, {{-a,-y+t}, root}, {{-x,-y+t}}});
                return s;
            }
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

namespace {
// What makes a member the shape it is, as a key.
std::string recipe(const Stock& m) {
    std::string key = m.key + '\n' + m.section.shape + '\n' + m.section.sketch + '\n';
    const auto put = [&key](std::initializer_list<double> values) {
        for (const double v : values) {
            key.append(reinterpret_cast<const char*>(&v), sizeof v);
        }
    };
    const auto place = [&put](const gp_XYZ& p) { put({p.X(), p.Y(), p.Z()}); };
    const auto& s = m.section;
    put({s.width, s.height, s.wall, s.flange, s.corner, s.root, s.toe, m.x, m.y, m.sweep});
    for (const gp_Dir& d : {m.frame.Direction(), m.frame.XDirection(), m.frame.YDirection(), m.bend.Direction()}) {
        place(d.XYZ());
    }
    place(m.frame.Location().XYZ());
    place(m.end.XYZ());
    place(m.bend.Location().XYZ());
    for (int i : {0, 1}) {
        put({double(m.more[i].size())});
        for (size_t k = 0; k <= m.more[i].size(); ++k) {
            const gp_Pln& plane = k == 0 ? m.ends[i] : m.more[i][k - 1];
            place(plane.Location().XYZ());
            place(plane.Axis().Direction().XYZ());
            place(plane.XAxis().Direction().XYZ());
        }
    }
    return key;
}

NamedShape makeAnew(Stock& m);
} // namespace

// A change to one line of a frame leaves most members as they were: those are not made again.
NamedShape makeStock(Stock& m) {
    struct Made {
        Stock stock;
        NamedShape shape;
    };
    static std::mutex lock;
    static std::unordered_map<std::string, Made> made, older;
    const std::string key = recipe(m);
    {
        const std::scoped_lock guard(lock);
        auto at = made.find(key);
        if (at == made.end()) {
            if (const auto was = older.find(key); was != older.end()) {
                at = made.insert(older.extract(was)).position;
            }
        }
        if (at != made.end()) {
            StockSection section = std::move(m.section); // with the name it goes by here
            const bool turned = m.turned;
            m = at->second.stock;
            m.section = std::move(section);
            m.turned = turned;
            return at->second.shape;
        }
    }
    NamedShape shape = makeAnew(m);
    const std::scoped_lock guard(lock);
    if (made.size() >= 1000) {
        older = std::exchange(made, {});
    }
    made.insert_or_assign(key, Made{m, shape});
    return shape;
}

namespace {
NamedShape makeAnew(Stock& m) {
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

using Slopes = std::array<gp_XY, 2>;

// How the planes of the two ends rise along the width and the height of the section. In a frame that turns
// to the right: a mirrored member is looked at from its other end, which makes its section the drawn one.
Slopes slopesOf(const Stock& m) {
    Slopes s;
    if (m.sweep) {
        return s;
    }
    for (int i : {0, 1}) {
        const gp_Dir n = m.ends[i].Axis().Direction();
        const double d = n.Dot(m.frame.Direction());
        if (std::abs(d) > eps) {
            s[i] = gp_XY(-n.Dot(m.frame.XDirection()) / d, -n.Dot(m.frame.YDirection()) / d);
        }
    }
    if (!m.frame.Direct()) {
        return {s[1].Reversed(), s[0].Reversed()};
    }
    return s;
}

// The body between the sides of the section's box and the end planes: its corners and planes.
struct Hull {
    std::vector<gp_Pln> planes;
    std::vector<gp_Pnt> corners;
    std::vector<gp_Vec> edges;
};

Hull hullOf(const Stock& m) {
    Hull h;
    const gp_Vec x(m.frame.XDirection()), y(m.frame.YDirection());
    const gp_Pnt middle = m.frame.Location().Translated(-m.x * x - m.y * y);
    const double w = 0.5 * m.section.width, t = 0.5 * m.section.height;
    h.planes = {gp_Pln(middle.Translated(w * x), gp_Dir(x)), gp_Pln(middle.Translated(-w * x), gp_Dir(-x)),
                gp_Pln(middle.Translated(t * y), gp_Dir(y)), gp_Pln(middle.Translated(-t * y), gp_Dir(-y)), m.ends[0], m.ends[1]};
    for (const auto& more : m.more) {
        h.planes.insert(h.planes.end(), more.begin(), more.end());
    }
    const auto normal = [&h](size_t i) { return gp_Vec(h.planes[i].Axis().Direction()); };
    const auto height = [&](size_t i, const gp_Pnt& p) { return gp_Vec(h.planes[i].Location(), p).Dot(normal(i)); };
    for (size_t i = 0; i < h.planes.size(); ++i) {
        for (size_t j = i + 1; j < h.planes.size(); ++j) {
            const gp_Vec edge = normal(i).Crossed(normal(j));
            if (edge.Magnitude() < eps) {
                continue;
            }
            h.edges.push_back(edge.Normalized());
            for (size_t k = j + 1; k < h.planes.size(); ++k) {
                const double det = edge.Dot(normal(k));
                if (std::abs(det) < eps) {
                    continue;
                }
                const gp_Vec at = (height(i, gp_Pnt()) * normal(j).Crossed(normal(k)) + height(j, gp_Pnt()) * normal(k).Crossed(normal(i)) +
                                   height(k, gp_Pnt()) * edge) / -det;
                const gp_Pnt p(at.XYZ());
                bool within = true;
                for (size_t o = 0; o < h.planes.size() && within; ++o) {
                    within = height(o, p) < 1e-5;
                }
                if (within) {
                    h.corners.push_back(p);
                }
            }
        }
    }
    return h;
}

// Whether a plane fits between two convex bodies.
bool apart(const Hull& a, const Hull& b) {
    const auto between = [&](const gp_Vec& n) {
        double lowA = 1e300, highA = -1e300, lowB = 1e300, highB = -1e300;
        for (const gp_Pnt& p : a.corners) {
            const double at = n.Dot(gp_Vec(p.XYZ()));
            lowA = std::min(lowA, at);
            highA = std::max(highA, at);
        }
        for (const gp_Pnt& p : b.corners) {
            const double at = n.Dot(gp_Vec(p.XYZ()));
            lowB = std::min(lowB, at);
            highB = std::max(highB, at);
        }
        return highA < lowB + 1e-4 || highB < lowA + 1e-4;
    };
    for (const gp_Vec& axis : {gp_Vec(1, 0, 0), gp_Vec(0, 1, 0), gp_Vec(0, 0, 1)}) {
        if (between(axis)) {
            return true;
        }
    }
    for (const Hull* h : {&a, &b}) {
        for (const gp_Pln& plane : h->planes) {
            if (between(gp_Vec(plane.Axis().Direction()))) {
                return true;
            }
        }
    }
    for (const gp_Vec& u : a.edges) {
        for (const gp_Vec& v : b.edges) {
            const gp_Vec n = u.Crossed(v);
            if (n.Magnitude() > 1e-3 && between(n.Normalized())) {
                return true;
            }
        }
    }
    return false;
}
} // namespace

bool stockOverlaps(const Stock& a, const TopoDS_Shape& shapeA, const Stock& b, const TopoDS_Shape& shapeB) {
    const auto simple = [](const Stock& m) { return !m.sweep && m.section.shape != "sketch"; };
    if (simple(a) && simple(b)) {
        const Hull one = hullOf(a), two = hullOf(b);
        if (!one.corners.empty() && !two.corners.empty() && apart(one, two)) {
            return false;
        }
    } else {
        Bnd_Box one, two;
        BRepBndLib::Add(shapeA, one);
        BRepBndLib::Add(shapeB, two);
        if (one.IsOut(two)) {
            return false;
        }
    }
    const TopoDS_Shape both = BRepAlgoAPI_Common(shapeA, shapeB).Shape();
    if (both.IsNull() || !TopExp_Explorer(both, TopAbs_SOLID).More()) {
        return false;
    }
    GProp_GProps props;
    BRepGProp::VolumeProperties(both, props);
    return props.Mass() > 1e-3;
}

EndCuts endCuts(const Stock& stock) {
    using Relation = EndCuts::Relation;
    using Across = EndCuts::Across;
    const Slopes s = slopesOf(stock);
    const auto none = [](const gp_XY& p) { return p.Modulus() < 1e-6; };
    const auto same = [](const gp_XY& p, const gp_XY& q) { return (p - q).Modulus() < 1e-6 * (1.0 + p.Modulus()); };
    EndCuts cuts;
    if (none(s[0]) && none(s[1])) {
        return cuts;
    }
    cuts.relation = none(s[0]) || none(s[1]) ? Relation::One
                    : same(s[0], s[1])       ? Relation::Parallel
                    : same(s[0], -s[1])      ? Relation::Opposed
                                             : Relation::Turned;
    const bool width = std::abs(s[0].X()) > 1e-6 || std::abs(s[1].X()) > 1e-6, height = std::abs(s[0].Y()) > 1e-6 || std::abs(s[1].Y()) > 1e-6;
    cuts.across = width && height ? Across::Both : width ? Across::Width : Across::Height;
    const gp_XY longer = s[1] - s[0]; // the piece gets longer that way
    const bool angle = stock.section.shape == "angle";
    cuts.longBack = angle && !width ? longer.Y() < 0 : longer.X() < 0; // both have their back at the left, an angle also below
    return cuts;
}

bool sameEnds(const Stock& a, const Stock& b) {
    if (a.more[0].size() + a.more[1].size() != b.more[0].size() + b.more[1].size()) {
        return false;
    }
    const auto& kind = a.section.shape;
    const bool round = kind == "round" || kind == "pipe";
    const bool square = std::abs(a.section.width - a.section.height) < 1e-6;
    const Slopes one = slopesOf(a), two = slopesOf(b);
    const auto turned = [](const Slopes& s, double angle) {
        const double c = std::cos(angle), n = std::sin(angle);
        return Slopes{gp_XY(c * s[0].X() - n * s[0].Y(), n * s[0].X() + c * s[0].Y()), gp_XY(c * s[1].X() - n * s[1].Y(), n * s[1].X() + c * s[1].Y())};
    };
    const auto over = [](const Slopes& s) { // end over end, about the width
        return Slopes{gp_XY(-s[1].X(), s[1].Y()), gp_XY(-s[0].X(), s[0].Y())};
    };
    const auto fits = [&one](const Slopes& s) {
        return (one[0] - s[0]).Modulus() < 1e-5 * (1.0 + one[0].Modulus()) && (one[1] - s[1]).Modulus() < 1e-5 * (1.0 + one[1].Modulus());
    };
    if (round) { // any turn about the axis: the one that brings the first slope into place
        for (const Slopes& s : {two, over(two)}) {
            const int i = one[0].Modulus() > 1e-6 ? 0 : 1;
            const double by = one[i].Modulus() > 1e-6 && s[i].Modulus() > 1e-6
                                  ? std::atan2(one[i].Y(), one[i].X()) - std::atan2(s[i].Y(), s[i].X()) : 0.0;
            if (fits(turned(s, by))) {
                return true;
            }
        }
        return false;
    }
    if (fits(two)) {
        return true;
    }
    if (kind == "angle") { // equal legs: over about the line between them
        return square && fits({gp_XY(-two[1].Y(), -two[1].X()), gp_XY(-two[0].Y(), -two[0].X())});
    }
    if (kind == "channel") {
        return fits(over(two));
    }
    if (kind == "sketch") {
        return false; // nothing is known of it
    }
    const int turns = kind == "tube" && square ? 4 : 2;
    for (int i = 0; i < turns; ++i) {
        const Slopes s = turned(two, 2 * std::numbers::pi * i / turns);
        if (fits(s) || fits(over(s))) {
            return true;
        }
    }
    return false;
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
        for (double* size : {&s.width, &s.height, &s.wall, &s.flange, &s.corner, &s.root, &s.toe, &m.x, &m.y, &m.length}) {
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

namespace {

// A plate over a section that was drawn: its outline, `inset` from it, without the openings.
NamedShape drawnCap(const Stock& m, const gp_Pnt& p, const gp_Dir& normal, const gp_Dir& across, double thickness, double inset,
                    double chamfer, const std::string& key) {
    gp_Ax3 plane(p, m.frame.Direction(), across);
    if (!m.frame.Direct()) {
        plane.YReverse();
    }
    const TopoDS_Face section = profileOf(sectionSketch(m.section), plane).faces.front();
    const TopoDS_Wire outside = BRepTools::OuterWire(section);
    double wall = -1.0;
    for (TopExp_Explorer it(section, TopAbs_WIRE); it.More(); it.Next()) {
        if (!it.Current().IsSame(outside)) {
            const BRepExtrema_DistShapeShape between(outside, it.Current());
            wall = wall < 0.0 ? between.Value() : std::min(wall, between.Value());
        }
    }
    check(wall >= 0.0, "Select a hollow member for the cap: this section has no opening.");
    check(thickness > eps && inset >= 0 && inset < wall && chamfer >= 0, "Use a positive thickness and an inset smaller than the wall.");
    TopoDS_Face face = BRepBuilderAPI_MakeFace(gp_Pln(plane), outside, true).Face();
    if (inset > eps) {
        BRepOffsetAPI_MakeOffset smaller(face, GeomAbs_Intersection);
        smaller.Perform(-inset);
        TopExp_Explorer wires;
        if (smaller.IsDone()) {
            wires.Init(smaller.Shape(), TopAbs_WIRE);
        }
        check(wires.More(), "The cap cannot be made smaller by that inset.");
        const TopoDS_Wire wire = TopoDS::Wire(wires.Current());
        wires.Next();
        check(!wires.More(), "The cap cannot be made smaller by that inset.");
        face = BRepBuilderAPI_MakeFace(gp_Pln(plane), wire, true).Face();
    }
    if (chamfer > eps) {
        BRepFilletAPI_MakeFillet2d corners(face);
        NCollection_IndexedDataMap<TopoDS_Shape, NCollection_List<TopoDS_Shape>, TopTools_ShapeMapHasher> meeting;
        TopExp::MapShapesAndAncestors(face, TopAbs_VERTEX, TopAbs_EDGE, meeting);
        const auto line = [](const TopoDS_Shape& edge) { return BRepAdaptor_Curve(TopoDS::Edge(edge)).GetType() == GeomAbs_Line; };
        for (int i = 1; i <= meeting.Extent(); ++i) {
            if (meeting(i).Extent() == 2 && line(meeting(i).First()) && line(meeting(i).Last())) {
                corners.AddChamfer(TopoDS::Edge(meeting(i).First()), TopoDS::Edge(meeting(i).Last()), chamfer, chamfer);
                check(corners.Status() == ChFi2d_IsDone, "Use a chamfer that fits the corners.");
            }
        }
        check(corners.NbChamfer() > 0, "The section has no square corners to chamfer.");
        corners.Build();
        check(corners.IsDone(), "Use a chamfer that fits the corners.");
        face = TopoDS::Face(corners.Shape());
    }
    Profile profile;
    profile.faces.push_back(face);
    int id = 0;
    for (BRepTools_WireExplorer it(BRepTools::OuterWire(face), face); it.More(); it.Next()) {
        profile.edges.emplace_back(it.Current(), ++id);
    }
    auto shape = extrude(profile, normal, thickness, key, "Section");
    check(!shape.isNull(), "The cap could not be made.");
    return shape;
}

} // namespace

NamedShape endCap(const Stock& m, int end, double thickness, double inset, double chamfer,
                   const std::string& key) {
    const auto& s = m.section;
    const bool round = s.shape == "round" || s.shape == "pipe", drawn = s.shape == "sketch";
    check(round || drawn || s.shape == "tube", "Select a hollow member for the cap: a tube, a pipe or a drawn section with an opening.");
    check(m.angles[end] < eps && m.more[end].empty() && m.flat[end], "Cap an open end with a square cut.");
    const auto x = s.width/2 - inset, y = s.height/2 - inset;
    check(drawn || (thickness > eps && inset >= 0 && inset < s.wall && chamfer >= 0 && chamfer < std::min(x, y)),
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
    if (drawn) {
        return drawnCap(m, p, normal, frame.XDirection(), thickness, inset, chamfer, key);
    }
    Sketch sCap;
    if (round) {
        sCap.addCircle(0, 0, x);
    } else if (chamfer < eps && s.corner - inset > eps) { // the plate follows the tube
        roundedBox(sCap, x, y, s.corner - inset);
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
