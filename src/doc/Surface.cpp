#include "doc/Surface.h"

#include "doc/Rebuild.h"
#include "kernel/SplitScale.h"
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

// The only face of a sheet as it was before the last trim of the face `name`, looking back from feature `from`.
// A face untrimmed once goes back by the trim before the one that took back.
struct BeforeTrim {
    TopoDS_Face face;
    std::string name;
    int feature = 0;
};
std::optional<BeforeTrim> beforeTrim(const PartModel& model, const QUuid& body, const std::string& name, int from) {
    for (int i = from - 1; i > 0; --i) {
        const Feature& f = model.features[static_cast<size_t>(i)];
        if (f.type != FeatureType::Surface || f.suppressed) {
            continue;
        }
        if (f.surface.kind == SurfaceKind::Untrim && !f.surface.faces.empty() && name.starts_with(namingKey(f.id) + "/Restored")) {
            const auto same = f.surface.holesOnly ? std::nullopt : beforeTrim(model, body, f.surface.faces.front().name, i);
            return same ? beforeTrim(model, body, same->name, same->feature) : std::nullopt;
        }
        const auto& before = model.features[static_cast<size_t>(i - 1)].after;
        if (f.surface.kind != SurfaceKind::Trim || !before || !name.starts_with(namingKey(f.id) + "/Piece")) {
            continue;
        }
        for (const auto& old : before->bodies) {
            if (old.id == body && old.shape.faces.size() == 1) {
                return BeforeTrim{old.shape.faces.front().first, old.shape.faces.front().second, i};
            }
        }
        return std::nullopt;
    }
    return std::nullopt;
}

} // namespace

std::vector<kernel::NamedShape> surfaceTrimPieces(const PartModel& model, const BuildState& state,
                                                  const SurfaceParams& p, const QUuid& id, bool& repaired, kernel::PieceMarks& marks) {
    const auto body = [&](const QUuid& which) -> const BuiltBody* {
        for (const auto& b : state.bodies) {
            if (b.id == which) {
                return &b;
            }
        }
        return nullptr;
    };
    const auto* target = p.bodies.empty() ? nullptr : body(p.bodies.front());
    if (!target || !target->isSurface()) {
        throw std::runtime_error("Choose a surface body.");
    }
    kernel::SplitTool tool;
    tool.key = namingKey(id);
    if (!p.cutter.isNull()) {
        const auto* cutter = body(p.cutter);
        if (!cutter || cutter == target) {
            throw std::runtime_error("Choose another surface or solid to trim with.");
        }
        tool.cutter = cutter->shape.shape;
    } else if (!p.sketches.empty()) {
        const auto* sk = model.sketch(p.sketches.front());
        if (!sk) {
            throw std::runtime_error("Choose a cutting sketch.");
        }
        tool.plane = sk->plane;
        tool.edges = kernel::sketchEdges(sk->sketch, sk->plane);
        for (const auto& c : sk->sketch.curves()) {
            if (!c.construction) {
                tool.ids.push_back(c.id);
            }
        }
        if (tool.edges.empty() || tool.edges.size() != tool.ids.size()) {
            throw std::runtime_error("Choose a sketch with usable cutting curves.");
        }
    } else {
        kernel::RefStatus status = kernel::RefStatus::Exact;
        QString why;
        const auto plane = resolvePlane(p.plane, state, &why, &status);
        if (!plane) {
            throw std::runtime_error(why.toStdString());
        }
        tool.plane = *plane;
        repaired |= status != kernel::RefStatus::Exact;
    }
    return kernel::trimPieces(target->shape, tool, marks);
}

kernel::NamedShape buildSurface(const PartModel& model, Feature& f, BuildState& state,
                                const TopoDS_Wire& curve, const std::vector<TopoDS_Wire>& rails) {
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
    const auto findBody = [&](const QUuid& id) -> BuiltBody* {
        for (auto& b : state.bodies) {
            if (b.id == id) {
                return &b;
            }
        }
        return nullptr;
    };
    const auto sheet = [&](const QUuid& id) -> BuiltBody& {
        auto* b = findBody(id);
        if (!b || !b->isSurface()) {
            throw std::runtime_error("Choose a surface body.");
        }
        return *b;
    };
    bool edited = false;
    QString note; // worth knowing, though it is built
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
        parts.push_back(kernel::loftedSurface(sections, p.ruled, key, rails));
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
    case SurfaceKind::Boundary:
    case SurfaceKind::Patch: {
        std::vector<TopoDS_Edge> guides;
        std::vector<gp_Pnt> points;
        for (size_t i = 0; i < p.sketches.size(); ++i) {
            const auto& sk = sketchAt(i);
            auto curves = kernel::sketchEdges(sk.sketch, sk.plane);
            auto& list = p.kind == SurfaceKind::Boundary ? edges : guides;
            list.insert(list.end(), curves.begin(), curves.end());
        }
        for (const auto& point : p.points) {
            if (point.kind == PointKind::Coordinates) {
                points.emplace_back(point.x, point.y, point.z);
            } else {
                const auto at = resolvePoint(point.ref, state);
                if (!at) {
                    throw std::runtime_error("A patch point is missing. Choose another point.");
                }
                points.push_back(*at);
            }
        }
        std::optional<bool> opposite;
        if (p.kind == SurfaceKind::Boundary && edges.size() == 2) {
            const auto spans = kernel::railSpans(edges[0], edges[1]);
            if (p.ends != RailEnds::Nearest) {
                opposite = p.ends == RailEnds::Opposite;
            } else if (spans && std::abs((*spans)[0] - (*spans)[1]) < 1e-3 * std::max((*spans)[0], (*spans)[1])) {
                note = tr("The ends of the rails are as near to each other one way as the other: a small change can join "
                                   "them crosswise. Say which ends to join.");
            }
        }
        parts.push_back(kernel::fillSurface(edges, faces, points, guides, p.kind == SurfaceKind::Boundary,
                                            key + "/Fill", opposite));
        break;
    }
    case SurfaceKind::Knit: {
        for (const auto& id : p.bodies) {
            parts.push_back(sheet(id).shape);
        }
        auto sewn = kernel::knit(parts, p.tolerance, p.solid, true);
        sheet(p.bodies.front()).shape = std::move(sewn);
        std::erase_if(state.bodies, [&](const auto& body) {
            return std::find(p.bodies.begin() + 1, p.bodies.end(), body.id) != p.bodies.end();
        });
        return {};
    }
    case SurfaceKind::Trim: {
        auto& target = sheet(p.bodies.empty() ? QUuid{} : p.bodies.front());
        kernel::PieceMarks marks = p.marks;
        const auto pieces = surfaceTrimPieces(model, state, p, f.id, repaired, marks);
        const auto isThere = [&marks](int i) {
            return std::any_of(marks.begin(), marks.end(), [i](const kernel::PieceMark& mark) { return mark.number == i; });
        };
        if (p.pieces.empty() || !std::all_of(p.pieces.begin(), p.pieces.end(), isThere)) {
            QStringList numbers;
            for (const kernel::PieceMark& mark : marks) {
                numbers << QString::number(mark.number);
            }
            throw std::runtime_error(tr("Choose pieces that are there: %1.").arg(numbers.join(QStringLiteral(", "))).toStdString());
        }
        for (size_t i = 0; i < pieces.size(); ++i) {
            const bool selected = std::find(p.pieces.begin(), p.pieces.end(), marks[i].number) != p.pieces.end();
            if (selected != p.remove) {
                parts.push_back(pieces[i]);
            }
        }
        f.surface.marks = std::move(marks);
        if (parts.empty() || parts.size() == pieces.size()) {
            throw std::runtime_error("Keep at least one piece and remove at least one.");
        }
        target.shape = group(parts);
        edited = true;
        break;
    }
    case SurfaceKind::Untrim: {
        if (faces.size() != 1) {
            throw std::runtime_error("Choose one face to untrim.");
        }
        const auto& face = faces.front();
        auto restored = kernel::untrim(face, p.holesOnly, key + "/Restored");
        for (auto& body : state.bodies) {
            if (!body.isSurface() || body.shape.namesOf(face).empty()) {
                continue;
            }
            // A trim on an infinite plane has no finite natural ends. Recover
            // the face before the cut when the sheet came from a trim.
            if (!p.holesOnly && body.shape.faces.size() == 1) {
                if (const auto before = beforeTrim(model, body.id, p.faces.front().name, model.featureIndex(f.id))) {
                    restored = kernel::untrim(before->face, true, key + "/Restored");
                }
            }
            parts.push_back(restored);
            for (const auto& [other, name] : body.shape.faces) {
                if (!other.IsSame(face)) {
                    parts.push_back({other, {{other, name}}});
                }
            }
            body.shape = parts.size() == 1 ? restored : kernel::knit(parts, 1e-6, false);
            break;
        }
        if (parts.empty()) {
            parts.push_back(restored); // a solid face makes a new sheet
        } else {
            edited = true;
        }
        break;
    }
    case SurfaceKind::Extend: {
        if (edges.empty()) {
            throw std::runtime_error("Choose the sheet edges to extend.");
        }
        const auto it = std::find_if(state.bodies.begin(), state.bodies.end(), [&](const auto& body) {
            return body.isSurface() && !kernel::adjacentFaces(body.shape.shape, edges.front()).empty();
        });
        if (it == state.bodies.end()) {
            throw std::runtime_error("Choose free edges on a surface body.");
        }
        it->shape = kernel::extend(it->shape, edges, p.length, p.linear, key);
        edited = true;
        break;
    }
    case SurfaceKind::Thicken: {
        auto& body = sheet(p.bodies.empty() ? QUuid{} : p.bodies.front());
        if (!(p.length > 0)) {
            throw std::runtime_error("Enter a positive thickness.");
        }
        auto solid = kernel::thicken(body.shape, p.both ? p.length : sign * p.length, p.both, key);
        std::erase_if(state.bodies, [&](const auto& b) { return b.id == p.bodies.front(); });
        return solid;
    }
    }
    if (!edited) {
        auto body = group(parts);
        if (!kernel::isSurface(body.shape)) {
            throw std::runtime_error("The curves did not make a surface.");
        }
        if (f.body.isNull()) {
            f.body = QUuid::createUuid();
        }
        state.bodies.push_back({f.body, f.id, std::move(body)});
    }
    if (repaired) {
        note = tr("A surface reference was matched by shape. Check the result.") + (note.isEmpty() ? QString() : QLatin1Char(' ') + note);
    }
    if (!note.isEmpty()) {
        f.state = FeatureState::Warning;
        f.message = note;
    }
    return {};
}

} // namespace bl::doc
