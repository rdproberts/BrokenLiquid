#include "doc/ThinProfile.h"

#include "sketch/Geometry.h"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <Bnd_Box.hxx>
#include <ElSLib.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>

#include <QCoreApplication>

#include <algorithm>
#include <cmath>
#include <deque>
#include <numbers>
#include <set>

namespace bl::doc {
namespace {

using sketch::Id;
using sketch::P2;

bool refuse(QString* error, const char* text) {
    if (error) {
        *error = QCoreApplication::translate("ThinProfile", text);
    }
    return false;
}

struct Step {
    Id id;
    bool reverse;
};

using Chain = std::deque<Step>;

P2 endOf(const sketch::Sketch& s, Step step, bool last) {
    const auto& c = *s.curve(step.id);
    return sketch::pointOf(s, last != step.reverse ? c.p2 : c.p1);
}

// Walk from both ends of the first curve so a chain can be drawn in any order.
// This gives us the source IDs in the order in which offset returns its copies.
Chain takeChain(const sketch::Sketch& s, std::vector<Id>& left, double tol, bool& closed) {
    Chain chain{{left.front(), false}};
    left.erase(left.begin());
    if (!sketch::hasEnds(*s.curve(chain.front().id))) {
        closed = true;
        return chain;
    }
    for (bool last : {true, false}) {
        while (true) {
            const P2 pt = endOf(s, last ? chain.back() : chain.front(), last);
            if (length(pt - endOf(s, last ? chain.front() : chain.back(), !last)) < tol) {
                closed = true;
                return chain;
            }
            auto next = left.end();
            bool reverse = false;
            for (auto it = left.begin(); it != left.end(); ++it) {
                if (!sketch::hasEnds(*s.curve(*it))) {
                    continue;
                }
                const bool atStart = length(pt - endOf(s, {*it, false}, false)) < tol;
                if (atStart || length(pt - endOf(s, {*it, false}, true)) < tol) {
                    if (next != left.end()) {
                        return {}; // branch
                    }
                    next = it;
                    reverse = last != atStart;
                }
            }
            if (next == left.end()) {
                break;
            }
            if (last) {
                chain.push_back({*next, reverse});
            } else {
                chain.push_front({*next, reverse});
            }
            left.erase(next);
        }
    }
    closed = false;
    return chain;
}

bool clockwise(const sketch::Sketch& s, const Chain& chain) {
    double area = 0;
    for (auto step : chain) {
        const auto points = sketch::tessellate(s, *s.curve(step.id));
        for (size_t i = 1; i < points.size(); ++i) {
            const double a = sketch::cross(points[i - 1], points[i]);
            area += step.reverse ? -a : a;
        }
    }
    return area < 0;
}

} // namespace

bool ThinProfile::prepare(const sketch::Sketch& source, const ThinParams& thin, Id axis, QString* error) {
    if (!thin.enabled) {
        contours = sketch::findRegions(source);
        regions = kernel::defaultRegions(contours);
        return true;
    }
    m_thickness = thin.thickness;
    if (!(m_thickness > 1e-6 && m_thickness <= kernel::kModelLimit)) {
        return refuse(error, "Enter a positive wall thickness up to 1 km.");
    }
    drawing = source;
    std::vector<Id> left;
    for (auto& c : drawing.curves()) {
        if (!c.construction && c.id != axis) {
            left.push_back(c.id);
        }
        c.construction = true;
    }
    if (left.empty()) {
        return refuse(error, "Choose a sketch with at least one profile curve.");
    }
    double extent = 1;
    for (const auto& p : source.points()) {
        extent = std::max(extent, std::hypot(p.x, p.y));
    }
    const double tol = extent * 1e-7;
    size_t chains = 0;
    while (!left.empty()) {
        bool closed = false;
        const auto chain = takeChain(source, left, tol, closed);
        if (chain.empty()) {
            return refuse(error, "Separate the branches into simple open or closed chains.");
        }
        if (!closed && thin.capEnds) {
            return refuse(error, "Only closed contours can have solid ends. Clear Cap ends or close the sketch.");
        }
        ++chains;
        std::vector<Id> ids;
        for (const auto& step : chain) {
            ids.push_back(step.id);
        }
        const bool flip = closed && chain.size() > 1 && clockwise(source, chain);
        const double first = thin.side == ThinSide::Both ? m_thickness / 2
                             : thin.side == ThinSide::First ? m_thickness : 0;
        const auto wall = [&](double distance, const char* role) {
            auto made = distance == 0 ? ids : sketch::offset(drawing, ids, distance, false);
            if (made.size() != ids.size()) {
                return std::vector<Id>{};
            }
            if (flip && distance != 0) {
                std::reverse(made.begin(), made.end());
            }
            for (size_t i = 0; i < ids.size(); ++i) {
                drawing.curve(made[i])->construction = false;
                m_roles[made[i]] = std::to_string(ids[i]) + ":" + role;
            }
            return made;
        };
        const auto outer = wall(first, "Outer");
        const auto inner = wall(first - m_thickness, "Inner");
        if (outer.empty() || inner.empty()) {
            return refuse(error, "A curve collapses at this thickness. Reduce it or change the side.");
        }
        if (!closed) {
            for (bool last : {false, true}) {
                const auto step = last ? chain.back() : chain.front();
                const auto endpoint = [&](Id id) {
                    // Offset lines and splines follow the walk. Arcs remain counter-clockwise.
                    const bool reversed = step.reverse &&
                                          (id == step.id || drawing.curve(id)->type == sketch::CurveType::Arc);
                    return endOf(drawing, {id, reversed}, last);
                };
                const auto a = endpoint(last ? outer.back() : outer.front());
                const auto b = endpoint(last ? inner.back() : inner.front());
                const Id join = drawing.addLine(a.x, a.y, b.x, b.y);
                m_roles[join] = std::to_string(step.id) + (last ? ":Finish" : ":Start");
            }
        }
    }

    contours = sketch::findRegions(drawing);
    regions = kernel::defaultRegions(contours);
    // Every boundary curve should be used once. Crossings split curves, gaps leave
    // pieces unused, and either could otherwise silently lose part of a wall.
    std::set<Id> used;
    size_t count = 0;
    const auto visit = [&](const sketch::Loop& loop) {
        for (const auto& piece : loop.pieces) {
            ++count;
            used.insert(piece.curve);
        }
    };
    for (int index : regions) {
        const auto& region = contours.regions[static_cast<size_t>(index)];
        visit(region.outer);
        for (const auto& hole : region.holes) {
            visit(hole);
        }
    }
    if (!contours.openEnds.empty() || regions.size() != chains || count != m_roles.size() || used.size() != count) {
        return refuse(error, "The wall overlaps or does not close. Reduce the thickness or check the sketch.");
    }
    if (thin.capEnds) {
        for (size_t i = 0; i < contours.regions.size(); ++i) {
            if (std::find(regions.begin(), regions.end(), static_cast<int>(i)) == regions.end()) {
                m_cores.push_back(static_cast<int>(i));
            }
        }
        if (m_cores.size() != chains) {
            return refuse(error, "The closed walls must each leave room inside for the end caps.");
        }
    }
    return true;
}

void ThinProfile::nameFaces(kernel::NamedShape& tool, const std::string& key, const std::string& sketchKey) const {
    const std::string prefix = key + "/Side(" + sketchKey + ":";
    std::map<std::string, std::string> names;
    for (const auto& [id, role] : m_roles) {
        names.emplace(prefix + std::to_string(id) + ")", prefix + role + ")");
    }
    for (auto& [face, name] : tool.faces) {
        if (const auto it = names.find(name); it != names.end()) {
            name = it->second;
        }
    }
}

namespace {

// Keep the usual start and end names on the outside after joining the plug.
// Its other face bounds the cavity and must not share the same name.
bool joinCap(kernel::NamedShape& wall, kernel::NamedShape plug, const std::string& key, bool last,
             QString* error) {
    if (!plug.isNull()) {
        for (auto& [face, name] : plug.faces) {
            if (name == key + "/StartCap") {
                name = key + (last ? "/EndCap" : "/StartCap");
            } else if (name == key + "/EndCap") {
                name = key + (last ? "/InsideEnd" : "/InsideStart");
            }
        }
        wall = kernel::fuse(wall, plug);
        if (!wall.isNull()) {
            return true;
        }
    }
    return refuse(error, "There is no room for both caps. Reduce the thickness or clear Cap ends.");
}

} // namespace

bool ThinProfile::capExtrude(kernel::NamedShape& tool, const gp_Ax3& plane, const gp_Dir& normal,
                             double length, const TopoDS_Face& limit, const std::string& key, QString* error) const {
    if (length <= 2 * m_thickness + 1e-7) {
        return refuse(error, "The depth must be greater than twice the cap thickness.");
    }
    const auto core = kernel::buildProfile(drawing, plane, contours, m_cores);
    auto start = kernel::extrude(core, normal, m_thickness, key, "Cap");
    if (!joinCap(tool, start, key, false, error)) {
        return false;
    }
    kernel::NamedShape end;
    if (limit.IsNull()) {
        auto far = plane;
        far.Translate(gp_Vec(normal) * length);
        const auto other = kernel::buildProfile(drawing, far, contours, m_cores);
        end = kernel::extrude(other, normal.Reversed(), m_thickness, key, "Cap");
    } else {
        // For an Up To Surface end, the far cap lies between two copies of the
        // limiting surface one thickness apart along the extrusion direction.
        gp_Trsf move;
        move.SetTranslation(gp_Vec(normal) * -m_thickness);
        const auto inside = TopoDS::Face(limit.Moved(TopLoc_Location(move)));
        const auto full = kernel::extrude(core, normal, length, key, "Cap");
        if (!full.isNull()) {
            auto outer = kernel::trimByFace(full, limit, key);
            auto inner = kernel::trimByFace(full, inside, key);
            const auto ends = inner.find(key + "/EndCap");
            if (!outer.isNull() && !ends.empty() &&
                std::none_of(ends.begin(), ends.end(), [&](const auto& face) {
                    return kernel::touches(start.shape, face);
                })) {
                for (auto& [face, name] : outer.faces) {
                    if (name == key + "/EndCap") {
                        name = key + "/StartCap";
                    }
                }
                end = kernel::cut(outer, inner);
            }
        }
    }
    return joinCap(tool, end, key, true, error);
}

bool ThinProfile::capRevolve(kernel::NamedShape& tool, const gp_Ax3& plane, const gp_Ax1& axis,
                             double angle, const std::string& key, QString* error) const {
    if (std::abs(angle) >= 2 * std::numbers::pi - 1e-9) {
        return true; // a full turn has no open ends
    }
    // Trim a short turn of the core by a plane parallel to each end. A fixed
    // angular setback would make the cap thinner towards the axis.
    for (bool last : {false, true}) {
        gp_Ax3 base = plane;
        if (last) {
            base.Rotate(axis, angle);
        }
        const auto core = kernel::buildProfile(drawing, base, contours, m_cores);
        if (core.empty()) {
            return refuse(error, "Check the inside of the closed wall.");
        }
        const double turn = std::copysign(std::min(std::abs(angle) / 2, std::numbers::pi / 2),
                                          last ? -angle : angle);
        const auto wedge = kernel::revolve(core, axis, turn, key, "Cap");
        if (wedge.isNull()) {
            return refuse(error, "The cap cannot turn about this axis.");
        }
        const auto centre = kernel::signatureOf(core.faces.front()).centroid;
        const auto tangent = gp_Vec(axis.Direction()).Crossed(gp_Vec(axis.Location(), centre));
        auto into = base.Direction();
        if (tangent.Dot(gp_Vec(into)) * turn < 0) {
            into.Reverse();
        }
        const gp_Pln section(base.Location().Translated(gp_Vec(into) * m_thickness), into);
        // A face round the wedge, not the whole plane: the trim sizes its cutter from the face.
        Bnd_Box box;
        BRepBndLib::Add(wedge.shape, box);
        double u = 0.0, v = 0.0;
        ElSLib::Parameters(section, box.CornerMin().XYZ() * 0.5 + box.CornerMax().XYZ() * 0.5, u, v);
        const double reach = std::sqrt(box.SquareExtent()) + 1.0;
        const auto face = BRepBuilderAPI_MakeFace(section, u - reach, u + reach, v - reach, v + reach).Face();
        const auto plug = kernel::trimByFace(wedge, face, key);
        if (!joinCap(tool, plug, key, last, error)) {
            return false;
        }
    }
    return true;
}

} // namespace bl::doc
