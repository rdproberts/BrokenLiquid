#include "kernel/SheetMetal.h"

#include "kernel/Features.h"
#include "kernel/ShapeInfo.h"

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>
#include <BRepBuilderAPI_MakeEdge.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakeWire.hxx>
#include <BRepAlgoAPI_Section.hxx>
#include <BRepBndLib.hxx>
#include <BRepCheck_Analyzer.hxx>
#include <BRep_Tool.hxx>
#include <Bnd_Box.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeCylinder.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRepTools_WireExplorer.hxx>
#include <GC_MakeArcOfCircle.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Cylinder.hxx>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <numbers>
#include <stdexcept>

namespace bl::kernel {
namespace {

constexpr double pi = std::numbers::pi;
constexpr double tol = 1e-6;

void require(bool ok, const char* message) {
    if (!ok) {
        throw std::runtime_error(message);
    }
}

void length(double n) {
    require(n > tol && n < kModelLimit, "Use a positive length below 1 km.");
}

NamedShape checked(NamedShape result, const std::string& error) {
    if (result.isNull()) {
        throw std::runtime_error(error.empty() ? "Check the bend radius and available space." : error);
    }
    return result;
}

NamedShape join(const NamedShape& a, const NamedShape& b) {
    std::string error;
    auto result = checked(fuse(a, b, &error), error);
    TopExp_Explorer solids(result.shape, TopAbs_SOLID);
    require(solids.More(), "The sheet has no solid material.");
    solids.Next();
    require(!solids.More(), "The new material must meet the sheet along the full bend.");
    return result;
}

double volumeOf(const NamedShape& solid) {
    GProp_GProps props;
    volumeProperties(solid.shape, props);
    return props.Mass();
}

// The same for material that is to lie beside the sheet: where the two share some, one of them would vanish
// into the other, and from the flat pattern.
NamedShape attach(const NamedShape& sheet, const NamedShape& more, const char* why) {
    NamedShape result = join(sheet, more);
    const double apart = volumeOf(sheet) + volumeOf(more);
    require(apart - volumeOf(result) < 1e-6 * apart + 1e-4, why);
    return result;
}

NamedShape trim(const NamedShape& body, const NamedShape& tool) {
    std::string error;
    return checked(cut(body, tool, &error), error);
}

struct Frame {
    gp_Pnt origin;
    gp_Dir x, y; // out of the sheet end, towards the picked skin
    double width;
    gp_Dir axis() const { return x.Crossed(y); }
    gp_Pnt at(double u, double v, double z = 0) const {
        return origin.Translated(u * gp_Vec(x) + v * gp_Vec(y) + z * gp_Vec(axis()));
    }
    double along(const gp_Pnt& point) const { return gp_Vec(origin, point).Dot(gp_Vec(axis())); }
};

NamedShape block(const Frame& frame, double x0, double x1, double y0, double y1,
                 double z0, double z1, const std::string& key) {
    const gp_Ax2 axes(frame.at(x0, y0, z0), frame.axis(), frame.x);
    BRepPrimAPI_MakeBox box(axes, x1 - x0, y1 - y0, z1 - z0);
    NamedShape shape{box.Shape()};
    shape.add(box.BackFace(), key + "/Back");
    shape.add(box.FrontFace(), key + "/Front");
    shape.add(box.LeftFace(), key + "/Left");
    shape.add(box.RightFace(), key + "/Right");
    shape.add(box.BottomFace(), key + "/Bottom");
    shape.add(box.TopFace(), key + "/Top");
    return shape;
}

bool inside(const NamedShape& body, const gp_Pnt& p) {
    return BRepClass3d_SolidClassifier(body.shape, p, 1e-8).State() == TopAbs_IN;
}

Frame endFrame(const NamedShape& body, const TopoDS_Edge& edge, double t, bool reverse) {
    auto faces = adjacentFaces(body.shape, edge);
    const auto line = edgeSignatureOf(edge);
    require(line.straight && faces.size() == 2, "Pick a straight edge at the end of the sheet.");
    const auto a = planeOfFace(faces[0]), b = planeOfFace(faces[1]);
    require(a && b && a->Axis().Direction().IsNormal(b->Axis().Direction(), tol),
            "Pick an edge between the sheet face and its square end.");
    auto x = a->Axis().Direction(), y = b->Axis().Direction();
    if (inside(body, line.middle.Translated(-1.01 * t * gp_Vec(y) - 0.5 * t * gp_Vec(x)))) {
        std::swap(x, y);
    }
    const auto centre = line.middle.Translated(-0.5 * t * gp_Vec(y));
    require(inside(body, centre.Translated(-0.01 * t * gp_Vec(x))) &&
                !inside(body, centre.Translated(-0.51 * t * gp_Vec(y) - 0.01 * t * gp_Vec(x))),
            "Choose a free edge on a flat sheet face.");
    Frame frame{centre, x, reverse ? y.Reversed() : y, line.length};
    frame.origin = frame.at(0, 0, -line.length / 2);
    return frame;
}

// The section follows the middle of the material. Straight runs and tangent
// arcs create two exact skins. Each swept edge gives its face a stable role.
class Strip {
public:
    Strip(const Frame& frame, double thickness, double start)
        : m_frame(frame), m_half(thickness / 2), m_x(start) {}

    double heading() const { return m_heading; }
    gp_Pnt point(double offset) const {
        return m_frame.at(m_x - offset * std::sin(m_heading), m_y + offset * std::cos(m_heading));
    }

    void run(double distance, const std::string& name) {
        length(distance);
        const auto a = point(m_half), b = point(-m_half);
        m_x += distance * std::cos(m_heading);
        m_y += distance * std::sin(m_heading);
        m_top.emplace_back(BRepBuilderAPI_MakeEdge(a, point(m_half)).Edge(), name + "/Top");
        m_bottom.emplace_back(BRepBuilderAPI_MakeEdge(b, point(-m_half)).Edge(), name + "/Bottom");
    }

    void turn(double angle, double radius, const std::string& name) {
        length(radius);
        require(std::abs(angle) > tol && std::abs(angle) < 2 * pi - tol, "Check the bend angle.");
        const double r = std::copysign(radius + m_half, angle);
        const auto advance = [&] {
            const double next = m_heading + angle / 2;
            m_x += r * (std::sin(next) - std::sin(m_heading));
            m_y += r * (std::cos(m_heading) - std::cos(next));
            m_heading = next;
        };
        const auto a = point(m_half), b = point(-m_half);
        advance();
        const auto c = point(m_half), d = point(-m_half);
        advance();
        const auto arc = [](gp_Pnt first, gp_Pnt mid, gp_Pnt last) {
            return BRepBuilderAPI_MakeEdge(GC_MakeArcOfCircle(first, mid, last).Value()).Edge();
        };
        m_top.emplace_back(arc(a, c, point(m_half)), name + (angle > 0 ? "/Inner" : "/Outer"));
        m_bottom.emplace_back(arc(b, d, point(-m_half)), name + (angle > 0 ? "/Outer" : "/Inner"));
    }

    NamedShape solid(double width, const std::string& key) {
        length(width);
        require(!m_top.empty(), "Choose a profile with at least one bend or straight run.");
        const auto close = [](const TopoDS_Edge& a, const TopoDS_Edge& b) {
            BRepAdaptor_Curve ca(a), cb(b);
            return BRepBuilderAPI_MakeEdge(ca.Value(ca.FirstParameter()), cb.Value(cb.FirstParameter())).Edge();
        };
        const auto root = close(m_top.front().first, m_bottom.front().first);
        m_top.emplace_back(BRepBuilderAPI_MakeEdge(point(m_half), point(-m_half)).Edge(), "Tip");
        for (auto it = m_bottom.rbegin(); it != m_bottom.rend(); ++it) {
            m_top.emplace_back(TopoDS::Edge(it->first.Reversed()), it->second);
        }
        m_top.emplace_back(root, "Root");
        BRepBuilderAPI_MakeWire wire;
        for (auto& [edge, name] : m_top) {
            wire.Add(edge);
            require(wire.IsDone(), "The sheet section does not close.");
            edge = wire.Edge();
        }
        const auto face = BRepBuilderAPI_MakeFace(wire.Wire(), true).Face();
        require(BRepCheck_Analyzer(face).IsValid(), "The profile crosses itself. Change the bend or length.");
        BRepPrimAPI_MakePrism prism(face, width * gp_Vec(m_frame.axis()));
        NamedShape result{prism.Shape()};
        result.add(TopoDS::Face(prism.FirstShape()), key + "/StartCap");
        result.add(TopoDS::Face(prism.LastShape()), key + "/EndCap");
        for (const auto& [edge, name] : m_top) {
            for (const auto& side : prism.Generated(edge)) {
                result.add(TopoDS::Face(side), key + "/" + name);
            }
        }
        orientAsInShape(result);
        return result;
    }

private:
    Frame m_frame;
    double m_half, m_x, m_y = 0, m_heading = 0;
    std::vector<std::pair<TopoDS_Edge, std::string>> m_top, m_bottom;
};

struct Leg {
    double turn, run;
    std::string name;
};

std::vector<Leg> legsOf(const TopoDS_Wire& wire, const gp_Ax3& plane, double radius) {
    require(!wire.IsNull() && !wire.Closed(), "Draw an open mitre profile in the sketch XY plane.");
    std::vector<Leg> legs;
    double last = 0;
    for (BRepTools_WireExplorer it(wire); it.More(); it.Next()) {
        const auto& edge = it.Current();
        const auto line = edgeSignatureOf(edge);
        require(line.straight, "Use straight legs for a mitre. The bend radius rounds each turn.");
        BRepAdaptor_Curve curve(edge);
        const auto d = gp_Vec(curve.Value(curve.FirstParameter()), curve.Value(curve.LastParameter())) *
                       (edge.Orientation() == TopAbs_REVERSED ? -1 : 1);
        const double heading = std::atan2(d.Dot(gp_Vec(plane.YDirection())), d.Dot(gp_Vec(plane.XDirection())));
        const double turn = std::remainder(heading - last, 2 * pi);
        require(std::abs(turn) < pi - tol, "The mitre profile doubles back on itself.");
        const double setback = radius * std::tan(std::abs(turn) / 2);
        if (!legs.empty()) {
            legs.back().run -= setback;
        }
        legs.push_back({turn, line.length - setback, "Leg" + std::to_string(legs.size() + 1)});
        last = heading;
    }
    require(!legs.empty(), "Draw a mitre profile.");
    for (const auto& leg : legs) {
        require(leg.run > tol, "A mitre leg is too short for this bend radius.");
    }
    return legs;
}

NamedShape relief(const NamedShape& body, const Frame& frame, const SheetRules& rules,
                  double root, double z, const std::string& key) {
    const double t = rules.thickness;
    const double width = rules.relief == SheetRelief::Tear ? 0.02 * t : rules.reliefWidth;
    const double end = root - rules.reliefDepth;
    const bool round = rules.relief == SheetRelief::Round;
    const double centre = round ? end + width / 2 : end;
    require(centre < 0, "Make the relief deeper or narrower.");
    auto cutout = block(frame, centre, 0, -t / 2, t / 2, z - width / 2, z + width / 2, key);
    if (round) {
        BRepPrimAPI_MakeCylinder cap(gp_Ax2(frame.at(centre, -t / 2, z), frame.y), width / 2, t);
        NamedShape cylinder{cap.Shape()};
        cylinder.add(TopoDS::Face(cap.Face()), key + "/RoundEnd");
        cutout = join(cutout, cylinder);
    }
    return trim(body, cutout);
}

double bendEnd(const NamedShape& body, const Frame& f) {
    // The cylinder axis lies at the same height as the start of the flat.
    // Its position is independent of which skin of the flange was picked.
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        BRepAdaptor_Surface s(TopoDS::Face(it.Current()));
        if (s.GetType() != GeomAbs_Cylinder || !s.Cylinder().Axis().Direction().IsParallel(f.x, tol)) {
            continue;
        }
        const double height = f.along(s.Cylinder().Location());
        if (std::abs(height) < tol) {
            return 0;
        }
        if (std::abs(height - f.width) < tol) {
            return f.width;
        }
    }
    throw std::runtime_error("Pick a straight end that runs from the bend to the rim.");
}

// A corner uses the two free vertical edges of the flanges. Trim or extend
// each wall to the other wall's near or far skin, measured in the sheet plane.
NamedShape corner(NamedShape body, const std::vector<Frame>& frames, const SheetRules& rules,
                  const SheetOptions& options, const std::string& key) {
    require(frames.size() == 2 && frames[0].axis().IsParallel(frames[1].axis(), tol),
            "Pick the two parallel free ends at a corner.");
    const double t = rules.thickness;
    for (size_t i = 0; i < 2; ++i) {
        const auto& f = frames[i];
        const auto& other = frames[1 - i];
        const double dot = f.x.Dot(other.y);
        require(std::abs(dot) > tol, "The walls must meet at an angle.");
        const double centre = gp_Vec(f.origin, other.origin).Dot(gp_Vec(other.y)) / dot;
        const double edge = t / (2 * std::abs(dot));
        const bool through = (options.corner == CornerType::ButtFirst && i == 0) ||
                             (options.corner == CornerType::ButtSecond && i == 1) ||
                             (options.corner == CornerType::Overlap && i == 0);
        const double reach = through ? edge + (options.corner == CornerType::Overlap ? t : 0)
                                     : -edge - options.gap / std::abs(dot);
        const double change = centre + reach;
        const auto name = key + (i == 0 ? "/First" : "/Second");
        if (change > tol) {
            body = join(body, block(f, 0, change, -t / 2, t / 2, 0, f.width, name));
        } else if (change < -tol) {
            body = trim(body, block(f, change, tol, -t / 2, t / 2, 0, f.width, name));
        }
        // The sheet end nearest its bend receives the corner relief.
        const double root = bendEnd(body, f);
        const double width = rules.relief == SheetRelief::Tear ? 0.02 * t : rules.reliefWidth;
        require(width < f.width, "Reduce the corner relief width.");
        Frame notch = f;
        notch.origin = f.at(change, 0);
        body = relief(body, notch, rules, 0, root == 0 ? width / 2 : root - width / 2, name + "/Relief");
    }
    return body;
}

} // namespace

void checkRules(const SheetRules& rules) {
    require(rules.relief >= SheetRelief::Rectangle && rules.relief <= SheetRelief::Tear,
            "Choose rectangular, round or tear relief.");
    length(rules.thickness);
    length(rules.radius);
    length(rules.reliefWidth);
    length(rules.reliefDepth);
    require(rules.kFactor >= 0 && rules.kFactor <= 1, "Enter a K-factor from 0 to 1.");
}

std::vector<SheetBend> sheetBends(const NamedShape& body, const SheetRules& rules) {
    struct Skin {
        TopoDS_Face face;
        gp_Cylinder cylinder;
        double first, sweep;
        gp_Pnt middle;
    };
    std::vector<Skin> skins;
    for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
        const auto face = TopoDS::Face(it.Current());
        BRepAdaptor_Surface s(face);
        if (s.GetType() != GeomAbs_Cylinder) {
            continue;
        }
        const auto u = s.FirstUParameter(), v = s.LastUParameter();
        if (v - u < 2 * pi - tol) {
            skins.push_back({face, s.Cylinder(), u, v - u,
                             s.Value((u + v) / 2, (s.FirstVParameter() + s.LastVParameter()) / 2)});
        }
    }
    std::vector<SheetBend> bends;
    for (const auto& a : skins) {
        const auto axis = a.cylinder.Axis();
        for (const auto& b : skins) {
            if (std::abs(b.cylinder.Radius() - a.cylinder.Radius() - rules.thickness) > tol ||
                !axis.IsParallel(b.cylinder.Axis(), tol) ||
                gp_Vec(axis.Location(), b.cylinder.Location()).Crossed(axis.Direction()).Magnitude() > tol ||
                std::abs(a.sweep - b.sweep) > tol) {
                continue;
            }
            const auto radial = [&](const gp_Pnt& p) {
                const gp_Vec v(axis.Location(), p), d(axis.Direction());
                return gp_Dir(v - d * v.Dot(d));
            };
            if (!radial(a.middle).IsEqual(radial(b.middle), tol)) {
                continue;
            }
            const auto s = BRepAdaptor_Surface(a.face);
            const auto start = radial(s.Value(a.first, s.FirstVParameter()));
            const auto sweepAxis = a.cylinder.Direct() ? axis : axis.Reversed();
            // A through slot can split both skins, but the two portions
            // still describe a single bend on the drawing and in the tree.
            const auto inner = referenceTo(body, a.face);
            const auto outer = referenceTo(body, b.face);
            if (std::none_of(bends.begin(), bends.end(), [&](const auto& bend) {
                    return !inner.name.empty() && bend.inner.name == inner.name &&
                           bend.outer.name == outer.name && bend.axis.IsParallel(sweepAxis, tol);
                })) {
                bends.push_back({inner, outer, sweepAxis, start, a.sweep, a.cylinder.Radius(),
                                 rules.thickness, rules.kFactor});
            }
            break;
        }
    }
    return bends;
}

NamedShape roundProfile(NamedShape plate, gp_Dir depth, const SheetRules& rules, const std::string& key) {
    // Round the re-entrant corners first. They provide material for the
    // larger outside fillet even when the inside radius exceeds the gauge.
    for (bool concave : {true, false}) {
        std::vector<TopoDS_Edge> edges;
        for (TopExp_Explorer it(plate.shape, TopAbs_EDGE); it.More(); it.Next()) {
            const auto edge = TopoDS::Edge(it.Current());
            const auto line = edgeSignatureOf(edge);
            if (!line.straight || !line.direction.IsParallel(depth, tol) || !sharpEdge(plate.shape, edge) ||
                std::any_of(edges.begin(), edges.end(), [&](const auto& e) { return e.IsSame(edge); })) {
                continue;
            }
            const auto faces = adjacentFaces(plate.shape, edge);
            const auto names = edgeName(plate, edge);
            if (faces.size() != 2 || names.find(":Finish)") != std::string::npos ||
                names.find(":Start)") != std::string::npos) {
                continue;
            }
            const auto normal = [&](const TopoDS_Face& face) {
                if (const auto plane = planeOfFace(face)) {
                    return gp_Vec(plane->Axis().Direction());
                }
                BRepAdaptor_Surface s(face);
                require(s.GetType() == GeomAbs_Cylinder, "Use lines and arcs in an open base flange.");
                const auto c = s.Cylinder();
                const gp_Vec axis(c.Axis().Direction()), v(c.Location(), line.middle);
                auto radial = (v - axis * v.Dot(axis)).Normalized();
                return c.Direct() != (face.Orientation() == TopAbs_REVERSED) ? radial : -radial;
            };
            const gp_Vec step = (normal(faces[0]) - normal(faces[1])) * (0.001 * rules.thickness);
            if (inside(plate, line.middle.Translated(step)) == concave) {
                edges.push_back(edge);
            }
        }
        if (!edges.empty()) {
            std::string error;
            plate = checked(fillet(plate, edges, rules.radius + (concave ? 0 : rules.thickness),
                                   key + (concave ? "/Inside" : "/Outside"), &error), error);
        }
    }
    return plate;
}

NamedShape sheetEdges(const NamedShape& body, const std::vector<TopoDS_Edge>& edges,
                      const TopoDS_Wire& profile, const gp_Ax3& plane, const SheetRules& rules,
                      const SheetOptions& p, const std::string& key) {
    checkRules(rules);
    require(!edges.empty(), "Pick one or more straight sheet edges.");
    require(p.start >= 0 && p.end >= 0 && p.gap >= 0, "Offsets and gaps cannot be negative.");
    require(p.position >= FlangePosition::Inside && p.position <= FlangePosition::BendOutside &&
                p.hem >= HemType::Closed && p.hem <= HemType::Rolled &&
                p.corner >= CornerType::Open && p.corner <= CornerType::Overlap,
            "Check the flange, hem and corner settings.");
    const double t = rules.thickness, r = p.radius == 0 ? rules.radius : p.radius;
    length(r);
    std::vector<Frame> frames;
    for (const auto& edge : edges) {
        require(std::count_if(edges.begin(), edges.end(), [&](const auto& e) { return edge.IsSame(e); }) == 1,
                "Pick each sheet edge once.");
        frames.push_back(endFrame(body, edge, t, p.reverse));
    }
    if (p.kind == SheetKind::Corner) {
        return corner(body, frames, rules, p, key);
    }
    const bool mitre = p.kind == SheetKind::Mitre, hem = p.kind == SheetKind::Hem;
    std::vector<Leg> legs;
    double span = 0;
    if (mitre) {
        require(!pathWire(edges).IsNull(), "Pick one connected chain of edges for the mitre.");
        legs = legsOf(profile, plane, r + t / 2);
        for (const auto& leg : legs) {
            span += leg.run + 2 * (r + t);
        }
    }
    const double angle = p.angle * pi / 180;
    if (!hem && !mitre) {
        require(angle > tol && angle < pi - tol, "Choose an angle between 0 and 180 degrees.");
    }
    double setback = 0;
    if (!hem && !mitre && p.position != FlangePosition::BendOutside) {
        setback = (r + (p.position == FlangePosition::Inside ? t : 0)) * std::tan(angle / 2);
        length(setback);
    }
    auto result = body;
    for (size_t i = 0; i < frames.size(); ++i) {
        const auto& f = frames[i];
        const auto name = key + "/Flange(" + edgeName(body, edges[i]) + ")";
        double start = p.start, end = p.end;
        bool clearStart = false, clearEnd = false; // the plate goes away up to the corner
        struct Bevel {
            gp_Pnt point;
            gp_Dir normal;
        };
        std::vector<Bevel> bevels;
        for (bool first : {true, false}) {
            const gp_Pnt point = f.at(0, 0, first ? 0 : f.width);
            for (const auto& neighbour : frames) {
                if (&neighbour == &f || (!neighbour.origin.IsEqual(point, tol) &&
                                         !neighbour.at(0, 0, neighbour.width).IsEqual(point, tol))) {
                    continue;
                }
                if (mitre) {
                    require(neighbour.y.IsEqual(f.y, tol) && !neighbour.x.IsParallel(f.x, tol),
                            "Choose adjoining edges on the same flat face.");
                    const gp_Dir normal(gp_Vec(neighbour.x) - gp_Vec(f.x));
                    bevels.push_back({point, normal});
                    (first ? start : end) = -span;
                } else {
                    // Where the two bend lines meet, measured along the edge: at a corner that sticks out.
                    const gp_Vec along = gp_Vec(point, f.at(0, 0, f.width / 2)).Normalized();
                    const bool out = along.Dot(gp_Vec(neighbour.x)) < -tol;
                    const double turn = f.x.Angle(neighbour.x);
                    const double meet = out && turn < pi - 0.01 ? setback * std::tan(turn / 2) : setback;
                    auto& side = first ? start : end;
                    const bool atStart = neighbour.origin.IsEqual(point, tol);
                    // Nothing is left to hold a piece of plate between two bends, unless they were asked to begin
                    // farther from the corner.
                    if (out && side <= meet + tol && (atStart ? p.start : p.end) <= meet + tol) {
                        (first ? clearStart : clearEnd) = true;
                    }
                    side = std::max(side, meet + p.gap / 2);
                }
            }
        }
        require(!mitre || frames.size() == 1 || !bevels.empty(), "Choose a connected chain for the mitre.");
        const double width = f.width - start - end;
        length(width);
        if (setback > tol) {
            // The bend starts this far in from the edge, and has to find the sheet there.
            const auto sheetAt = [&](double back) {
                for (int k = 1; k < 20; ++k) {
                    if (inside(result, f.at(-back - 0.01 * t, 0, start + width * k / 20.0))) {
                        return true;
                    }
                }
                return false;
            };
            if (!sheetAt(setback)) {
                // How far the sheet goes in, and the bend that ends there.
                double low = 0, high = setback;
                for (int k = 0; k < 40; ++k) {
                    (sheetAt((low + high) / 2) ? low : high) = (low + high) / 2;
                }
                const double most = 2 * std::atan(low / (setback / std::tan(angle / 2))) * 180 / pi;
                char text[240];
                std::snprintf(text, sizeof text, "The bend would start %.4g mm in from the edge, past the end of the sheet at %.4g mm. With this radius the angle can be at most %.3g degrees here. Reduce the angle or the radius, or put the bend outside.", setback, low, std::floor(most * 10) / 10);
                throw std::runtime_error(text);
            }
            result = trim(result, block(f, -setback, tol, -t / 2, t / 2, clearStart ? 0 : start, clearEnd ? f.width : f.width - end, name));
        }
        for (bool first : {true, false}) {
            const double offset = first ? p.start : p.end;
            if (offset > tol) {
                const double half = (rules.relief == SheetRelief::Tear ? 0.02 * t : rules.reliefWidth) / 2;
                result = relief(result, f, rules, -setback, first ? start - half : f.width - end + half,
                                name + (first ? "/StartRelief" : "/EndRelief"));
            }
        }
        Frame section = f;
        section.origin = f.at(0, 0, start);
        Strip strip(section, t, -setback);
        if (mitre) {
            for (const auto& leg : legs) {
                if (std::abs(leg.turn) > tol) {
                    strip.turn(leg.turn, r, leg.name + "/Bend");
                }
                strip.run(leg.run, leg.name);
            }
        } else if (hem) {
            double sweep = pi, radius = r;
            if (p.hem == HemType::Closed) {
                // Leave a forming clearance so the touching skins remain distinct.
                radius = std::max(t * 0.001, 1e-4);
            } else if (p.hem == HemType::Rolled) {
                sweep = angle;
                require(angle > pi && angle < 2 * pi - tol, "Roll the hem by more than 180 and less than 360 degrees.");
            } else if (p.hem == HemType::Teardrop) {
                // The return approaches the flat skin to within the requested gap.
                require(p.gap < 2 * r, "Use a gap smaller than the bend diameter.");
                double lo = 0, hi = pi / 2;
                require(p.length > r, "Lengthen the teardrop return.");
                for (int j = 0; j < 40; ++j) {
                    const double a = (lo + hi) / 2;
                    (r * (1 + std::cos(a)) - p.length * std::sin(a) > p.gap ? lo : hi) = a;
                }
                sweep += hi;
            }
            strip.turn(sweep, radius, "Hem");
            if (p.hem != HemType::Rolled) {
                strip.run(p.length, "Return");
            }
        } else {
            strip.turn(angle, r, "Bend");
            strip.run(p.length, "Wall");
        }
        auto lip = strip.solid(width, name);
        for (const auto& bevel : bevels) {
            const double size = 3 * (span + width);
            const Frame planeFrame{bevel.point, bevel.normal, f.y, size};
            lip = trim(lip, block(planeFrame, -p.gap / 2, size, -size, size, -size, size,
                                   name + (f.along(bevel.point) < tol ? "/StartMitre" : "/EndMitre")));
        }
        result = attach(result, lip, hem ? "The hem runs into the sheet or into another hem. Shorten it, start it further from the corner or roll it less."
                                         : "The flange runs into the sheet or into another flange. Shorten it or change its angle.");
    }
    require(BRepCheck_Analyzer(result.shape).IsValid(), "The flanges intersect. Increase the gap or shorten them.");
    return result;
}

NamedShape bendSheet(const NamedShape& body, const TopoDS_Wire& line, const gp_Ax3& plane,
                     const SheetRules& rules, const SheetOptions& p, const std::string& key) {
    checkRules(rules);
    require(!line.IsNull(), "Draw a line across the sheet for the bend.");
    BRepTools_WireExplorer it(line);
    require(it.More(), "Choose a bend line.");
    const auto edge = it.Current();
    it.Next();
    const auto sig = edgeSignatureOf(edge);
    require(!it.More() && sig.straight, "Use a sketch with just one straight bend line.");
    const double t = rules.thickness;
    const double r = p.radius == 0 ? rules.radius : p.radius;
    length(r);
    const double angle = p.angle * pi / 180;
    require(angle > tol && angle < pi - tol, "Choose an angle between 0 and 180 degrees.");
    const auto normal = plane.Direction();
    auto x = normal.Crossed(sig.direction);
    if (p.fixedOther) {
        x.Reverse();
    }
    const double side = inside(body, sig.middle.Translated(-0.5 * t * gp_Vec(normal))) ? -1 : 1;
    const auto mid = sig.middle.Translated(side * 0.5 * t * gp_Vec(normal));
    require(inside(body, mid), "Put the middle of the bend line on a flat face of the sheet.");
    Frame f{mid, x, p.reverse ? normal.Reversed() : normal, 0};

    // Use the full section of material under the line. The two end faces
    // must join a rectangular strip without filling a hole or a notch.
    BRepAlgoAPI_Section section(body.shape, gp_Pln(mid, x));
    require(section.IsDone(), "The bend line does not cross the sheet.");
    double lo = kModelLimit, hi = -kModelLimit;
    for (TopExp_Explorer v(section.Shape(), TopAbs_VERTEX); v.More(); v.Next()) {
        const auto point = BRep_Tool::Pnt(TopoDS::Vertex(v.Current()));
        const double h = gp_Vec(mid, point).Dot(gp_Vec(f.y));
        require(std::abs(std::abs(h) - t / 2) < tol, "Keep the bend line clear of existing bends.");
        lo = std::min(lo, f.along(point));
        hi = std::max(hi, f.along(point));
    }
    f.width = hi - lo;
    length(f.width);
    f.origin = f.at(0, 0, lo);
    Strip strip(f, t, 0);
    strip.turn(angle, r, "Bend");
    double take = angle * (r + rules.kFactor * t);
    if (p.kind == SheetKind::Jog) {
        const double straight = (p.height - (2 * r + t) * (1 - std::cos(angle))) / std::sin(angle);
        require(straight > tol, "Increase the jog height to make room for both bends.");
        strip.run(straight, "Web");
        strip.turn(-angle, r, "Return");
        take = 2 * take + straight;
    }
    Bnd_Box bounds;
    BRepBndLib::Add(body.shape, bounds);
    const double span = 2 * std::sqrt(bounds.SquareExtent());
    require(take < span, "The bend allowance exceeds the available sheet.");
    const auto fixed = trim(body, block(f, 0, span, -span, span, -span, span, key + "/Fixed"));
    const auto moving = trim(body, block(f, -span, take, -span, span, -span, span, key + "/Moving"));
    const double developed = take * t * f.width;
    const double removed = volumeOf(body) - volumeOf(fixed) - volumeOf(moving);
    require(std::abs(removed - developed) < tol * std::max(1.0, developed),
            "Keep a straight, unbroken strip across the bend allowance.");
    gp_Trsf rotation, translation;
    const auto pivot = f.at(take, 0);
    rotation.SetRotation(gp_Ax1(pivot, f.axis()), strip.heading());
    translation.SetTranslation(gp_Vec(pivot, strip.point(0)));
    std::string error;
    const auto turned = checked(transformed(moving, translation * rotation,
                                             [&](const std::string& name) { return key + "/Moving(" + name + ")"; },
                                             &error), error);
    return attach(join(fixed, strip.solid(f.width, key)), turned,
                  "The bent side runs into the rest of the sheet. Change the angle or the bend line.");
}

} // namespace bl::kernel
