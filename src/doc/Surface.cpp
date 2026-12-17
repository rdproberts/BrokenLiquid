#include "doc/Surface.h"

#include "doc/Rebuild.h"
#include "kernel/Surfaces.h"
#include "sketch/Operations.h"

#include <BRepTools.hxx>
#include <BRep_Builder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QCoreApplication>

#include <algorithm>
#include <stdexcept>

namespace bl::doc {
namespace {

QString tr(const char* s) { return QCoreApplication::translate("Surface", s); }

kernel::Section profile(const SketchFeature& sk, sketch::Id axis = 0) {
    auto copy = sk.sketch;
    if (auto* line = copy.curve(axis)) {
        line->construction = true;
    }
    std::vector<std::string> ids;
    for (const auto& c : copy.curves()) {
        if (!c.construction) {
            ids.push_back(namingKey(sk.id) + ":" + std::to_string(c.id));
        }
    }
    return kernel::surfaceSection(kernel::sketchEdges(copy, sk.plane), ids);
}

gp_Ax1 sketchAxis(const SketchFeature& sk, sketch::Id line) {
    const auto* c = sk.sketch.curve(line);
    if (!c || c->type != sketch::CurveType::Line) {
        throw std::runtime_error("Choose a revolution axis or draw a centreline.");
    }
    const auto point = [&](sketch::Id id) {
        const auto* p = sk.sketch.point(id);
        return sk.plane.Location().Translated(gp_Vec(sk.plane.XDirection()) * p->x +
                                              gp_Vec(sk.plane.YDirection()) * p->y);
    };
    return gp_Ax1(point(c->p1), gp_Vec(point(c->p1), point(c->p2)));
}

kernel::NamedShape group(const std::vector<kernel::NamedShape>& parts) {
    if (parts.empty()) {
        throw std::runtime_error("Choose the curves or faces for this surface.");
    }
    if (parts.size() == 1) {
        return parts.front();
    }
    BRep_Builder builder;
    TopoDS_Compound compound;
    builder.MakeCompound(compound);
    kernel::NamedShape result;
    for (const auto& part : parts) {
        builder.Add(compound, part.shape);
        result.faces.insert(result.faces.end(), part.faces.begin(), part.faces.end());
    }
    result.shape = compound;
    return result;
}

} // namespace

void buildSurface(const PartModel& model, Feature& f, BuildState& state, const TopoDS_Wire& curve) {
    const auto& p = f.surface;
    const auto key = namingKey(f.id);
    std::vector<const kernel::NamedShape*> shapes;
    for (const auto& b : state.bodies) {
        shapes.push_back(&b.shape);
    }
    bool repaired = false;
    std::vector<TopoDS_Edge> edges;
    std::vector<std::string> names;
    for (const auto& ref : p.edges) {
        const auto r = kernel::resolveEdge(shapes, ref);
        if (r.status == kernel::RefStatus::Missing) {
            throw std::runtime_error("A surface edge is missing. Pick it again.");
        }
        repaired |= r.status != kernel::RefStatus::Exact;
        edges.push_back(r.edge);
        names.push_back(ref.name().empty() ? "Pick" + std::to_string(edges.size()) : ref.name());
    }
    std::vector<TopoDS_Face> faces;
    for (const auto& ref : p.faces) {
        const auto r = kernel::resolve(shapes, ref);
        if (r.status == kernel::RefStatus::Missing) {
            throw std::runtime_error("A supporting face is missing. Pick it again.");
        }
        repaired |= r.status != kernel::RefStatus::Exact;
        faces.push_back(r.face);
    }
    const auto sketchAt = [&](size_t index) -> const SketchFeature& {
        const auto* sk = index < p.sketches.size() ? model.sketch(p.sketches[index]) : nullptr;
        if (!sk) {
            throw std::runtime_error("Choose a sketch for the surface.");
        }
        return *sk;
    };
    const auto axis = [&]() {
        QString why;
        const auto found = resolveAxis(p.axis.value_or(standardAxis(2)), state, &why);
        if (!found) {
            throw std::runtime_error(why.toStdString());
        }
        return *found;
    };
    const double sign = p.reverse ? -1 : 1;
    std::vector<kernel::NamedShape> parts;
    switch (p.kind) {
    case SurfaceKind::Planar: {
        if (!edges.empty()) {
            parts.push_back(kernel::planarSurface(kernel::surfaceSection(edges, names).wire, key + "/Plane"));
            break;
        }
        const auto& sk = sketchAt(0);
        const auto contours = sketch::findRegions(sk.sketch);
        const auto regions = kernel::defaultRegions(contours);
        if (regions.empty() || !contours.openEnds.empty()) {
            throw std::runtime_error("Choose a closed sketch region or a closed loop of edges.");
        }
        const auto flat = kernel::buildProfile(sk.sketch, sk.plane, contours, regions);
        for (const auto& face : flat.faces) {
            std::vector<int> ids;
            for (TopExp_Explorer it(BRepTools::OuterWire(face), TopAbs_EDGE); it.More(); it.Next()) {
                for (const auto& [edge, id] : flat.edges) {
                    if (edge.IsSame(it.Current())) {
                        ids.push_back(id);
                    }
                }
            }
            std::sort(ids.begin(), ids.end());
            std::string name = key + "/Plane(" + namingKey(sk.id);
            for (int id : ids) {
                name += ":" + std::to_string(id);
            }
            parts.push_back({face, {{face, name + ")"}}});
        }
        break;
    }
    case SurfaceKind::Extruded: {
        const auto& sk = sketchAt(0);
        auto dir = sk.plane.Direction();
        if (p.reverse) {
            dir.Reverse();
        }
        parts.push_back(kernel::extrudedSurface(profile(sk), dir, p.length, p.back,
                                                faces.empty() ? TopoDS_Face{} : faces.front(), key));
        break;
    }
    case SurfaceKind::Revolved: {
        const auto& sk = sketchAt(0);
        const auto line = p.axis ? 0 : revolveAxis(sk.sketch, p.line);
        auto turn = p.axis ? axis() : sketchAxis(sk, line);
        if (p.reverse) {
            turn.Reverse();
        }
        parts.push_back(kernel::revolvedSurface(profile(sk, line), turn, p.angle, key));
        break;
    }
    case SurfaceKind::Swept: {
        const auto& sk = sketchAt(0);
        TopoDS_Wire path = curve;
        if (path.IsNull()) {
            path = edges.empty() ? profile(sketchAt(1)).wire : kernel::surfaceSection(edges, names).wire;
        }
        std::optional<gp_Ax2> fixed;
        if (p.keepNormal) {
            fixed = sk.plane.Ax2();
        }
        parts.push_back(kernel::sweptSurface(profile(sk), path, fixed, key));
        break;
    }
    case SurfaceKind::Lofted: {
        std::vector<kernel::Section> sections;
        for (size_t i = 0; i < p.sketches.size(); ++i) {
            sections.push_back(profile(sketchAt(i)));
        }
        for (size_t i = 0; i < edges.size(); ++i) {
            sections.push_back(kernel::surfaceSection({edges[i]}, {names[i]}));
        }
        parts.push_back(kernel::loftedSurface(sections, p.ruled, key));
        break;
    }
    case SurfaceKind::Offset:
        for (size_t i = 0; i < faces.size(); ++i) {
            parts.push_back(kernel::offsetSurface(faces[i], sign * p.length,
                                                   key + "/Offset(" + p.faces[i].name + ")"));
        }
        break;
    case SurfaceKind::Ruled:
        for (size_t i = 0; i < edges.size(); ++i) {
            std::optional<gp_Dir> dir;
            TopoDS_Face support;
            if (p.ruling == Ruling::Direction) {
                dir = axis().Direction();
            } else {
                if (faces.empty()) {
                    throw std::runtime_error("Choose a face next to the selected edges.");
                }
                support = faces.front();
                TopExp_Explorer it(support, TopAbs_EDGE);
                for (; it.More() && !it.Current().IsSame(edges[i]); it.Next()) {
                }
                if (!it.More()) {
                    throw std::runtime_error("The selected edges must belong to the support face.");
                }
                edges[i] = TopoDS::Edge(it.Current());
            }
            if (!(p.length > 0)) {
                throw std::runtime_error("Enter a positive length.");
            }
            parts.push_back(kernel::ruledSurface(edges[i], support, p.ruling == Ruling::Tangent, dir,
                                                  sign * p.length, key + "/Rule(" + names[i] + ")"));
        }
        break;
    }
    auto body = group(parts);
    if (!kernel::isSurface(body.shape)) {
        throw std::runtime_error("The curves did not make a surface.");
    }
    if (f.body.isNull()) {
        f.body = QUuid::createUuid();
    }
    state.bodies.push_back({f.body, f.id, std::move(body)});
    if (repaired) {
        f.state = FeatureState::Warning;
        f.message = tr("A surface reference was matched by shape. Check the result.");
    }
}

} // namespace bl::doc
