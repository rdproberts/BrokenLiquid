#include "assembly/Context.h"
#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/MateGeometry.h"
#include "doc/PartFile.h"

#include "doc/EdgeProjection.h"
#include "doc/Rebuild.h"
#include "doc/BoardFit.h"
#include "doc/Route.h"

#include <BRep_Tool.hxx>
#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <TopoDS.hxx>

#include <QObject>
#include <QFileInfo>
#include <QSet>

#include <algorithm>
#include <functional>
#include <map>

namespace bl::assembly {
using Link = doc::ExternalReference;

gp_Trsf relativePlacement(const Component& owner, const Component& source) {
    return owner.placement.trsf().Inverted() * source.placement.trsf();
}

QString referenceState(const Link& link) {
    if (link.frozen) {
        return QObject::tr("Frozen");
    }
    return link.status.isEmpty() ? QObject::tr("Out of context") : link.status;
}

QString geometryName(const Link& link) {
    if (link.kind == Link::Kind::BoardFit) return QObject::tr("Places on %1").arg(link.datumName);
    if (link.kind == Link::Kind::Route) return QObject::tr("Route through %1").arg(link.datumName);
    if (!link.datum.feature.isNull()) {
        const auto element = QString::fromStdString(link.datum.element).toUpper();
        return element.size() == 2   ? QObject::tr("Sketch on the %1 plane of %2").arg(element, link.datumName)
               : element.size() == 1 ? QObject::tr("Sketch across the %1 axis of %2").arg(element, link.datumName)
                                     : QObject::tr("Sketch on %1").arg(link.datumName);
    }
    if (link.kind == Link::Kind::Projection && !link.face.isNull()) {
        return (link.offset ? QObject::tr("Offset %1 mm").arg(link.offset) : QObject::tr("Projection")) +
               QStringLiteral(" — ") + QObject::tr("all edges of %1").arg(QString::fromStdString(link.face.name));
    }
    if (link.kind == Link::Kind::Projection) {
        QStringList names;
        for (const auto& e : link.edges) {
            names << QString::fromStdString(e.name());
        }
        return (link.offset ? QObject::tr("Offset %1 mm").arg(link.offset) : QObject::tr("Projection")) +
               QStringLiteral(" — ") + names.join(QStringLiteral(", "));
    }
    if (link.face.isNull()) {
        return link.standard >= 0 ? QObject::tr("Standard plane %1").arg(link.standard + 1)
                                  : QObject::tr("Plane %1").arg(link.plane.toString());
    }
    const auto name = QString::fromStdString(link.face.name);
    return link.kind == Link::Kind::Support ? QObject::tr("Sketch on %1").arg(name)
                                            : QObject::tr("Extrude up to %1").arg(name);
}

namespace {
QString loopMessage() {
    return QObject::tr("This would make a circular reference. Pick a part that does not depend on this one.");
}

// The history through the last named input. An edge needs both faces. For a whole
// face the remembered list of projected edges is an output, not another input.
int maker(const doc::PartModel& part, const Link& r) {
    if (!r.datum.feature.isNull() || !r.plane.isNull()) {
        return part.featureIndex(r.datum.feature.isNull() ? r.plane : r.datum.feature);
    }
    const auto origin = [&](const std::string& name) {
        for (size_t i = 0; i < part.features.size(); ++i) {
            if (name.starts_with(doc::namingKey(part.features[i].id) + "/")) {
                return static_cast<int>(i);
            }
        }
        return -1;
    };
    if (!r.face.isNull()) {
        return origin(r.face.name);
    }
    int last = -1;
    for (const auto& edge : r.edges) {
        const int first = origin(edge.face1), second = origin(edge.face2);
        if ((!edge.face1.empty() && first < 0) || (!edge.face2.empty() && second < 0) ||
            (first < 0 && second < 0)) {
            return -1;
        }
        last = std::max({first, second, last});
    }
    return last;
}

// One run starts at each feature with external inputs. Its predecessors supply
// those inputs and the history before it. See decision 0022.
struct Run {
    struct Input {
        size_t link;
        int maker;
        Run* source;
        bool built = true; // false: a standard plane, which is there before any feature
    };
    const Component* owner = nullptr;
    const doc::PartModel* part = nullptr;
    int first = 0, end = 0;
    Run* previous = nullptr;
    std::vector<Input> inputs;
    bool needed = false;
    bool visited = false;
    qsizetype pathStart = -1;
    QString circle;

    QString label(int index) const {
        return owner->name + QLatin1Char('/') + part->featureName(part->features[static_cast<size_t>(index)]);
    }
};

struct Order {
    std::map<QUuid, std::map<int, Run>> histories;
    std::vector<Run*> steps;

    explicit Order(const AssemblyModel& a, const doc::PartModel* edit = nullptr) {
        std::map<std::pair<QUuid, QString>, QUuid> owners;
        for (const auto& c : a.components) {
            if (!c.part || c.suppressed || c.isCopy()) {
                continue;
            }
            const auto& part = edit && c.fileId == edit->fileId ? *edit : *c.part;
            for (size_t i = 0; i < part.external.size(); ++i) {
                const auto& r = part.external[i];
                if (r.frozen || r.owner != c.id || r.assembly != a.fileId) {
                    continue;
                }
                const int at = part.featureIndex(r.feature);
                if (at < 0) {
                    continue;
                }
                auto& run = histories[c.id][at];
                run.owner = &c;
                run.part = &part;
                run.first = at;
                run.inputs.push_back({i, -1, nullptr});
                owners[{c.fileId, c.configuration}] = c.id;
            }
        }
        // Other occurrences of the file see the result in their own configuration.
        for (const auto& c : a.components) {
            if (const auto it = owners.find({c.fileId, c.configuration}); it != owners.end()) {
                suppliers[c.id] = it->second;
            }
        }
        for (auto& [id, history] : histories) {
            Run* previous = nullptr;
            for (auto& [at, run] : history) {
                run.previous = previous;
                if (previous) {
                    previous->end = at;
                }
                previous = &run;
                run.end = static_cast<int>(run.part->features.size());
                for (auto& input : run.inputs) {
                    const auto& link = run.part->external[input.link];
                    const auto* c = a.component(link.source);
                    if (!c || !c->part || c->fileId != link.sourceFile || c->assembly) {
                        continue;
                    }
                    input.built = link.kind == Link::Kind::Projection || link.standard < 0 || !link.face.isNull() ||
                                  !link.datum.feature.isNull();
                    if (!input.built) {
                        continue;
                    }
                    const auto* part = edit && c->fileId == edit->fileId ? edit : c->part.get();
                    input.maker = maker(*part, link);
                    if (auto* source = supplier(link)) {
                        auto it = input.maker < 0 ? source->end() : source->upper_bound(input.maker);
                        if (it != source->begin()) {
                            input.source = &std::prev(it)->second;
                        }
                    }
                }
            }
            previous->needed = true;
        }

        // Retain later details (holes in a projected face, for example) wherever
        // the finished source does not need this run. Choose in stable id order.
        for (auto& [id, history] : histories) {
            for (auto& [at, run] : history) {
                for (auto& input : run.inputs) {
                    if (auto* source = input.built ? supplier(run.part->external[input.link]) : nullptr) {
                        auto& last = source->rbegin()->second;
                        if (&last != input.source && !needs(last, run)) {
                            input.source = &last;
                        }
                        if (input.source) {
                            input.source->needed = true;
                        }
                    }
                }
            }
        }
        for (auto& [id, history] : histories) {
            visit(history.rbegin()->second);
        }
    }

    // The circle features of this file are in, named. Empty if they are in none.
    QString circleOf(const QUuid& file) const {
        for (const auto& [id, history] : histories) {
            for (const auto& [at, run] : history) {
                if (run.part->fileId == file && !run.circle.isEmpty()) {
                    return run.circle;
                }
            }
        }
        return {};
    }

    // A source before its first link already has a built prefix.
    int limit(const Run::Input& input, const Link& link) {
        if (input.source) {
            return input.source->end;
        }
        const auto* history = supplier(link);
        return history ? history->begin()->first : -1;
    }

private:
    std::map<QUuid, QUuid> suppliers;
    QStringList path;
    std::vector<Run*> stack;

    std::map<int, Run>* supplier(const Link& link) {
        auto it = suppliers.find(link.source);
        return it == suppliers.end() ? nullptr : &histories.at(it->second);
    }

    static bool needs(Run& start, Run& target) {
        QSet<Run*> seen;
        const std::function<bool(Run*)> walk = [&](Run* r) {
            if (!r || seen.contains(r)) {
                return false;
            }
            seen.insert(r);
            return r == &target || walk(r->previous) ||
                   std::ranges::any_of(r->inputs, [&](auto input) { return walk(input.source); });
        };
        return walk(&start);
    }

    void visit(Run& run) {
        if (run.visited) {
            return;
        }
        path << run.label(run.first);
        if (run.pathStart >= 0) {
            const auto why = QObject::tr("These features make a circular reference: %1. Pick an earlier feature or freeze a link.")
                                 .arg(path.mid(run.pathStart).join(QStringLiteral(" → ")));
            for (auto it = stack.rbegin(); it != stack.rend(); ++it) {
                (*it)->circle = why;
                if (*it == &run) {
                    break;
                }
            }
            path.removeLast();
            return;
        }
        stack.push_back(&run);
        run.pathStart = path.size() - 1;
        if (run.previous) {
            visit(*run.previous);
        }
        for (auto input : run.inputs) {
            if (input.source) {
                const bool show = input.maker >= 0 && input.maker != input.source->first;
                if (show) {
                    path << input.source->label(input.maker);
                }
                visit(*input.source);
                if (show) {
                    path.removeLast();
                }
            }
        }
        path.removeLast();
        stack.pop_back();
        run.pathStart = -1;
        run.visited = true;
        steps.push_back(&run);
    }
};

// A component can still have the saved id after a different file was put at the same path.
bool matchesFile(const Component* c, const QUuid& expected) {
    return c && !c->suppressed && c->part && c->fileId == expected && c->part->fileId == expected;
}

// asPart prefixes every face name by its occurrence ids. Record the files too, so a
// replacement cannot inherit the reference just because it has similar faces.
QString recordPath(const Component& source, Link& link) {
    if (!source.assembly || (!link.inside.empty() && !link.datum.feature.isNull())) {
        return {};
    }
    const auto missing = QObject::tr("Pick geometry of one part inside the sub-assembly.");
    std::vector<Link::Step> path;
    const auto follow = [&](const std::string& name) {
        std::vector<Link::Step> steps;
        const Component* c = &source;
        size_t start = 0;
        while (c->assembly) {
            const auto bar = name.find('|', start);
            if (bar == std::string::npos) {
                return false;
            }
            const auto id = QUuid::fromString(QString::fromStdString(name.substr(start, bar - start)));
            c = c->assembly->component(id);
            if (!c || c->fileId.isNull() || !matchesFile(c, c->fileId)) {
                return false;
            }
            steps.push_back({id, c->fileId});
            start = bar + 1;
        }
        if (!path.empty() && path != steps) {
            return false;
        }
        path = std::move(steps);
        return true;
    };
    if (!link.face.isNull() && !follow(link.face.name)) {
        return missing;
    }
    for (const auto& edge : link.edges) {
        if (!follow(edge.face1.empty() ? edge.face2 : edge.face1)) {
            return missing;
        }
    }
    link.inside = std::move(path);
    return {};
}

// A replacement may renumber its pins. Keep the occurrence path, and require an
// unambiguous connection and pin before changing either end of the saved link.
QString routeGuide(const AssemblyModel& a, const Component& owner, Link& link, doc::RouteNode& node) {
    const bool clip = node.kind == doc::RouteNode::Kind::Clip;
    const auto missing = [&] {
        return clip ? QObject::tr("Cannot find clip %1 on %2. Restore it or edit the route.")
                          .arg(link.datumName, link.component)
                    : QObject::tr("Cannot find pin %1 of %2 on %3. Restore it or edit the route.")
                          .arg(node.pin, link.datumName, link.component);
    };
    const auto* c = a.component(link.source);
    if (!c || !matchesFile(c, c->fileId)) return missing();
    auto placement = relativePlacement(owner, *c);
    auto name = c->name;
    bool replaced = c->fileId != link.sourceFile;
    auto path = link.inside;
    for (auto& step : path) {
        c = c->assembly ? c->assembly->component(step.component) : nullptr;
        if (!c || !matchesFile(c, c->fileId)) return missing();
        replaced |= step.file != c->fileId;
        step.file = c->fileId;
        placement = placement * c->placement.trsf();
        name += QLatin1Char('/') + c->name;
    }
    const auto& part = *c->part;
    const auto* feature = part.feature(node.connection);
    auto number = node.pin;
    if (replaced) {
        const doc::BuiltConnection* candidate = nullptr;
        int best = 0;
        for (const auto& connection : part.connections) {
            if ((connection.kind == doc::ConnectionKind::Clip) != clip) continue;
            const auto* f = part.feature(connection.id);
            if (!f) continue;
            int score = connection.id == node.connection ? 3 : part.featureName(*f) == link.datumName ? 2 : 1;
            if (score >= best) {
                candidate = score == best ? nullptr : &connection;
                best = score;
            }
        }
        if (!candidate) return missing();
        feature = part.feature(candidate->id);
        if (!clip && std::ranges::find(candidate->pins, number, &doc::BuiltPin::number) == candidate->pins.end()) {
            if (node.pinName.isEmpty() ||
                std::ranges::count(candidate->pins, node.pinName, &doc::BuiltPin::name) != 1) return missing();
            number = std::ranges::find(candidate->pins, node.pinName, &doc::BuiltPin::name)->number;
        }
    }
    if (!feature || feature->suppressed || feature->state == doc::FeatureState::Error ||
        feature->state == doc::FeatureState::RolledBack) return missing();
    auto updated = node;
    updated.connection = feature->id;
    updated.pin = number;
    const auto& connections = feature->after ? feature->after->connections : part.connections;
    if (!doc::locateRouteNode(updated, connections, placement).isEmpty()) return missing();
    if (replaced && !clip) {
        link.status = number == node.pin ? QObject::tr("Matched pin %1 by number.").arg(number)
                                        : QObject::tr("Matched pin %1 to %2 by name (%3).")
                                              .arg(node.pin, number, node.pinName);
    } else if (link.failed || link.status.isEmpty()) {
        link.status = QObject::tr("Up to date");
    }
    link.component = name;
    link.sourceFile = a.component(link.source)->fileId;
    link.inside = std::move(path);
    link.datumName = part.featureName(*feature);
    link.datum.feature = feature->id;
    node = std::move(updated);
    return {};
}

QString resolveRoute(const AssemblyModel& a, const Component& owner, doc::PartModel& part, Link& r,
                     std::shared_ptr<doc::RouteGraph>& edit) {
    auto* feature = part.feature(r.feature);
    if (!feature || !feature->route) return QObject::tr("The route is missing.");
    const auto& nodes = feature->route->nodes;
    auto it = std::ranges::find(nodes, r.id, &doc::RouteNode::link);
    if (it == nodes.end()) return QObject::tr("The guide is missing from the route.");
    auto updated = *it;
    if (auto why = routeGuide(a, owner, r, updated); !why.isEmpty()) return why;
    if (!it->at.IsEqual(updated.at, 1e-9) || !it->direction ||
        !it->direction->IsEqual(*updated.direction, 1e-10) || it->straight != updated.straight ||
        it->allowance != updated.allowance ||
        it->connection != updated.connection || it->pin != updated.pin || it->pinName != updated.pinName) {
        if (!edit) edit = std::make_shared<doc::RouteGraph>(*feature->route);
        edit->nodes[it - nodes.begin()] = updated;
        feature->route = edit;
    }
    return {};
}

QString resolve(const AssemblyModel& a, const Component& owner, doc::PartModel& part, Link& r,
                int limit = -1) {
    if (r.kind == Link::Kind::Route) {
        std::shared_ptr<doc::RouteGraph> edit;
        return resolveRoute(a, owner, part, r, edit);
    }
    const auto* source = a.component(r.source);
    if (!matchesFile(source, r.sourceFile)) {
        return QObject::tr("The source component is missing, suppressed or replaced.");
    }
    auto transform = relativePlacement(owner, *source);
    r.component = source->name;
    const Component* leaf = source;
    std::string prefix;
    for (const auto& step : r.inside) {
        leaf = leaf->assembly ? leaf->assembly->component(step.component) : nullptr;
        if (!matchesFile(leaf, step.file)) {
            return QObject::tr("A component inside %1 is missing, suppressed or replaced. Pick it again.")
                .arg(r.component);
        }
        prefix += step.component.toString(QUuid::WithoutBraces).toStdString() + "|";
        r.component += QLatin1Char('/') + leaf->name;
        if (!r.datum.feature.isNull()) {
            transform = transform * leaf->placement.trsf();
        }
    }
    // The flattened bodies already include all the inner placements. Keep shape searches
    // within that occurrence even if another copy of the same part is closer.
    std::vector<const kernel::NamedShape*> shapes;
    const auto& history = source->part->features;
    if (!source->assembly) {
        const int index = maker(*source->part, r);
        if (index >= 0) {
            const auto& f = history[static_cast<size_t>(index)];
            if (f.suppressed || f.state == doc::FeatureState::RolledBack || f.state == doc::FeatureState::Error) {
                return QObject::tr("%1 cannot supply this reference. Restore %2 or pick another feature.")
                    .arg(source->name, source->part->featureName(f));
            }
        }
    }
    if (limit >= 0 && limit < static_cast<int>(history.size())) {
        if (limit > 0 && history[static_cast<size_t>(limit - 1)].after) {
            for (const auto& b : history[static_cast<size_t>(limit - 1)].after->bodies) {
                shapes.push_back(&b.shape);
            }
        }
    } else {
        for (const auto& b : source->part->bodies) {
            if (prefix.empty() || (!b.named.faces.empty() && b.named.faces.front().second.starts_with(prefix))) {
                shapes.push_back(&b.named);
            }
        }
    }
    r.status = QObject::tr("Up to date");
    const auto note = [&](kernel::RefStatus status) {
        if (status != kernel::RefStatus::Exact) {
            r.status = QObject::tr("Check this reference. The geometry was matched by shape.");
        }
    };
    if (r.kind == Link::Kind::BoardFit) {
        auto* f = part.feature(r.feature);
        const auto* board = leaf->part->feature(r.datum.feature);
        if (!f || !board || !board->board) return QObject::tr("Choose the board again.");
        r.datumName = leaf->part->featureName(*board);
        return doc::updateBoardFit(*f, *board, transform, part);
    }
    auto* sketch = part.sketch(r.feature);
    if (r.kind == Link::Kind::Projection) {
        if (!sketch) {
            return QObject::tr("Choose a sketch for the projected edges.");
        }
        std::vector<TopoDS_Edge> edges;
        std::vector<kernel::EdgeRef> refs = r.edges;
        if (!r.face.isNull()) { // all the edges the face has now
            const auto match = kernel::resolve(shapes, r.face);
            if (match.status == kernel::RefStatus::Missing) {
                return QObject::tr("The projected face is gone. Pick the face again.");
            }
            note(match.status);
            refs.clear();
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> rim;
            TopExp::MapShapes(match.face, TopAbs_EDGE, rim);
            const auto body = std::ranges::find_if(shapes, [&match](const kernel::NamedShape* s) {
                return std::ranges::any_of(s->faces, [&match](const auto& f) { return f.first.IsSame(match.face); });
            });
            if (body == shapes.end()) {
                return QObject::tr("The projected face is gone. Pick the face again.");
            }
            for (const TopoDS_Shape& shape : rim) {
                const TopoDS_Edge edge = TopoDS::Edge(shape);
                if (BRep_Tool::Degenerated(edge)) {
                    continue;
                }
                refs.push_back(kernel::edgeReferenceTo(**body, edge));
                edges.push_back(TopoDS::Edge(edge.Moved(TopLoc_Location(transform))));
            }
        } else {
            for (const auto& ref : r.edges) {
                const auto match = kernel::resolveEdge(shapes, ref);
                if (match.status == kernel::RefStatus::Missing) {
                    edges.emplace_back();
                    continue;
                }
                note(match.status);
                edges.push_back(TopoDS::Edge(match.edge.Moved(TopLoc_Location(transform))));
            }
        }
        return doc::projectEdges(*sketch, r, edges, refs);
    }
    gp_Ax3 plane;
    if (!r.face.isNull()) {
        const auto match = kernel::resolve(shapes, r.face);
        if (match.status == kernel::RefStatus::Missing) {
            return QObject::tr("The referenced face is gone. Pick the face again.");
        }
        note(match.status);
        const auto face = TopoDS::Face(match.face.Moved(TopLoc_Location(transform)));
        if (r.kind == Link::Kind::Limit) {
            auto* feature = part.feature(r.feature);
            if (!feature || feature->type != doc::FeatureType::Extrude) {
                return QObject::tr("Choose an extrusion to limit.");
            }
            auto& p = feature->extrude;
            p.end = doc::EndCondition::UpToSurface;
            p.upToFace.reset();
            p.limitSurface = face;
            return {};
        }
        const auto flat = kernel::planeOfFace(kernel::Resolved{face, match.status, match.turned});
        if (!flat) {
            return QObject::tr("Choose a flat face for the sketch.");
        }
        plane = kernel::sketchAxesOnFace(*flat);
    } else if (!r.datum.feature.isNull()) {
        const auto axes = datumAxes(*leaf->part, r.datum);
        if (!axes) {
            return QObject::tr("The point or coordinate system is gone. Pick another reference.");
        }
        plane = axes->Transformed(transform);
        if (const auto* feature = leaf->part->feature(r.datum.feature)) {
            r.datumName = leaf->part->featureName(*feature);
        }
    } else if (r.standard >= 0 && r.standard < 3) {
        plane = doc::standardPlane(r.standard).Transformed(transform);
    } else {
        const auto& planes = source->part->planes;
        const auto p = std::find_if(planes.begin(), planes.end(), [&](const auto& x) { return x.id == r.plane; });
        if (p == planes.end()) {
            return QObject::tr("The reference plane is gone. Choose another plane.");
        }
        plane = p->axes.Transformed(transform);
    }
    if (!sketch) {
        return QObject::tr("Choose a sketch for the reference.");
    }
    sketch->face.reset();
    sketch->onPlane = {};
    sketch->planeName = r.component;
    sketch->plane = plane;
    return {};
}
} // namespace

static bool followsRoute(const AssemblyModel& a, const Component& c) {
    return c.part && !c.suppressed && std::ranges::any_of(c.part->external, [&](const Link& r) {
        return r.kind == Link::Kind::Route && r.owner == c.id && r.assembly == a.fileId && !r.frozen;
    });
}

QString moveGuides(const AssemblyModel& model, const Component& owner, doc::RouteGraph& graph) {
    for (auto& node : graph.nodes) {
        if (node.link.isNull()) continue;
        auto it = std::ranges::find(owner.part->external, node.link, &Link::id);
        if (it == owner.part->external.end()) return QObject::tr("Restore the missing cable guide.");
        if (it->frozen || it->owner != owner.id || it->assembly != model.fileId) continue;
        auto link = *it;
        if (auto why = routeGuide(model, owner, link, node); !why.isEmpty()) return why;
    }
    return {};
}

void refreshMovingRoutes(AssemblyModel& model) {
    if (std::ranges::any_of(model.components, [&](const auto& c) { return followsRoute(model, c); }))
        refreshReferences(model);
}

// For dragging only. Replace the affected tubes in a display copy by straight
// lines through their guides. No path fitting or solid sweeps between frames.
void previewRoutes(AssemblyModel& display) {
    for (auto& c : display.components) {
        if (c.hidden || !followsRoute(display, c)) continue;
        auto part = std::make_shared<doc::PartModel>(*c.part);
        std::map<QUuid, std::shared_ptr<doc::RouteGraph>> edits;
        QSet<QUuid> missing;
        for (auto& ref : part->external) {
            if (ref.kind != Link::Kind::Route || ref.frozen || ref.owner != c.id ||
                ref.assembly != display.fileId) continue;
            if (!resolveRoute(display, c, *part, ref, edits[ref.feature]).isEmpty()) missing.insert(ref.feature);
        }
        for (const auto& [id, graph] : edits) {
            if (!graph || missing.contains(id)) continue;
            const auto* f = part->feature(id);
            if (!f->routed) continue;
            const auto at = c.shown();
            auto nodes = f->routed->nodes;
            for (const auto& n : f->route->nodes)
                if (!n.link.isNull()) nodes[n.id] = n;
            for (const auto& segment : f->route->segments) {
                for (size_t i = 1; i < segment.nodes.size(); ++i) {
                    display.explodeLines.push_back({nodes.value(segment.nodes[i - 1]).at.Transformed(at),
                                                    nodes.value(segment.nodes[i]).at.Transformed(at), c.id});
                }
            }
            std::erase_if(part->bodies, [&](const auto& b) { return f->routed->finishes.contains(b.id); });
        }
        if (part->bodies.size() != c.part->bodies.size()) c.part = std::move(part);
    }
}

QString checkHistory(const AssemblyModel& assembly, const doc::PartModel& candidate) {
    const auto why = Order(assembly, &candidate).circleOf(candidate.fileId);
    // Files edited apart can bring a circle with them. An edit may be what mends it.
    return why.isEmpty() || !Order(assembly).circleOf(candidate.fileId).isEmpty() ? QString() : why;
}

QString addReference(const AssemblyModel& a, const Component& owner, doc::PartModel& part, Link& r) {
    const auto* source = a.component(r.source);
    if (!source || !source->part || owner.isCopy() || owner.assembly) {
        return QObject::tr("Choose a part to edit and another component to refer to.");
    }
    if (source->id == owner.id || source->fileId == part.fileId) {
        return loopMessage();
    }
    r.assembly = a.fileId;
    r.owner = owner.id;
    r.sourceFile = source->fileId;
    if (const auto why = recordPath(*source, r); !why.isEmpty()) {
        return why;
    }
    if (!r.inside.empty() && r.inside.back().file == part.fileId) {
        return loopMessage();
    }
    auto next = part;
    if (r.kind != Link::Kind::Projection && r.kind != Link::Kind::Route) {
        std::erase_if(next.external, [&](const Link& old) { return old.feature == r.feature && old.kind == r.kind; });
    }
    if (r.kind == Link::Kind::Support && !next.feature(r.feature)) {
        auto& entry = next.features.emplace_back();
        entry.type = doc::FeatureType::Sketch;
        r.feature = entry.id;
        auto& sketch = next.sketches.emplace_back();
        sketch.id = entry.id;
        sketch.name = QStringLiteral("Sketch%1").arg(++next.sketchCount);
    }
    next.external.push_back(r);
    Order order(a, &next);
    if (auto why = order.circleOf(part.fileId); !why.isEmpty()) {
        return why;
    }
    int limit = -1;
    for (const auto* run : order.steps) {
        if (run->owner->id == owner.id && run->first == next.featureIndex(r.feature)) {
            limit = order.limit(run->inputs.back(), r);
        }
    }
    const auto error = resolve(a, owner, next, r, limit);
    if (error.isEmpty()) {
        next.external.back() = r;
        part = std::move(next);
    }
    return error;
}

void watchContext(doc::DocumentBase* opened, doc::DocumentBase* other) {
    auto* a = qobject_cast<AssemblyDocument*>(opened);
    auto* part = qobject_cast<doc::Document*>(a ? other : opened);
    if (!a) {
        a = qobject_cast<AssemblyDocument*>(other);
    }
    if (!a || !part || part->filePath().isEmpty()) {
        return;
    }
    const auto& components = a->model().components;
    if (std::any_of(components.begin(), components.end(), [&](const Component& c) {
            return c.part && std::any_of(c.part->external.begin(), c.part->external.end(), [&](const Link& r) {
                return r.assembly == a->model().fileId && (r.owner == c.id || r.sourceFile == part->model().fileId);
            });
        })) {
        a->watchPart(*part);
    }
}

QString newContextPart(AssemblyDocument& a, const QString& path, Link support, QUuid& component) {
    if (QFileInfo::exists(path) || !path.endsWith(".blpart", Qt::CaseInsensitive)) {
        return QObject::tr("Choose a new part file ending in .blpart.");
    }
    Component c;
    c.file = QFileInfo(path).absoluteFilePath();
    c.name = componentName(a.model(), c.file);
    c.fixed = true;
    doc::PartModel part;
    part.units = a.units();
    c.fileId = part.fileId;
    auto why = addReference(a.model(), c, part, support);
    if (!why.isEmpty()) {
        return why;
    }
    doc::rebuild(part);
    if (!doc::savePart(part, c.file, &why)) {
        return why;
    }
    a.transact(QObject::tr("New Part in Assembly"), [&](AssemblyModel& model) {
        model.components.push_back(c);
        return true;
    });
    component = c.id;
    return {};
}

QString replaceConnector(AssemblyDocument& document, const QUuid& component, const QString& file,
                         QStringList& matches) {
    const auto* old = document.model().component(component);
    if (!old || old->isCopy() || old->assembly || old->suppressed || !old->part || old->part->connections.empty())
        return QObject::tr("Choose a connector in this assembly.");
    const auto& entry = document.cache().get(file);
    if (entry.assembly || !entry.part || entry.part->connections.empty())
        return QObject::tr("Choose a part with a connection point or clip.");
    const auto id = entry.part->fileId;
    const auto changed = document.transact(QObject::tr("Replace Connector"), [&](AssemblyModel& a) {
        auto* c = a.component(component);
        c->file = file;
        c->fileId = id;
        c->instead.clear();
        c->configuration.clear();
        return true;
    });
    if (!changed) return QObject::tr("Choose a different connector file.");
    for (const auto& c : document.model().components) {
        if (!c.part) continue;
        for (const auto& r : c.part->external) {
            if (r.assembly != document.model().fileId || r.owner != c.id ||
                r.kind != Link::Kind::Route || r.source != component) continue;
            const auto* f = c.part->feature(r.feature);
            matches << QObject::tr("%1 / %2 — %3").arg(c.name, f ? c.part->featureName(*f) : r.datumName,
                                                       referenceState(r));
        }
    }
    return {};
}

QString changeReference(doc::PartModel& part, const QUuid& id, bool freeze, bool remove, const AssemblyModel* a) {
    auto before = part.external;
    bool found = false;
    for (auto& r : part.external) {
        if (id.isNull() || r.id == id) {
            found = true;
            r.frozen = freeze;
            r.failed = false;
            r.status.clear();
        }
    }
    if (remove) {
        std::erase_if(part.external, [&](const Link& r) { return id.isNull() || id == r.id; });
    } else if (!freeze && a) {
        if (const auto why = checkHistory(*a, part); !why.isEmpty()) {
            part.external = std::move(before);
            return why;
        }
    }
    return found || id.isNull() ? QString() : QObject::tr("This reference no longer exists.");
}

QString heldInPlace(const AssemblyModel& model, const Component& component) {
    if (!component.part || component.part->features.empty()) {
        return {};
    }
    const QUuid& first = component.part->features.front().id;
    for (const Link& r : component.part->external) {
        const Component* source = r.kind == Link::Kind::Support && r.feature == first && !r.frozen && r.assembly == model.fileId &&
                                          r.owner == component.id
                                      ? model.component(r.source)
                                      : nullptr;
        if (source) {
            return QObject::tr("%1 was made in place on %2 and stays on it. Freeze its references to move it.")
                .arg(component.name, source->name);
        }
    }
    return {};
}

static bool orphaned(const Link& r, const AssemblyModel& a) {
    return r.assembly == a.fileId && !r.frozen && !a.component(r.owner);
}

bool markOrphans(doc::PartModel& part, const AssemblyModel& model) {
    bool any = false;
    for (Link& r : part.external) {
        if (orphaned(r, model)) {
            r.status = QObject::tr("The component it was made for is gone.");
            r.failed = any = true;
        }
    }
    return any;
}

// Each file has one design context, even if it is used more than once.
bool refreshReferences(AssemblyModel& a) {
    bool changed = false;
    // Links of a component that is gone hold nothing.
    std::map<std::shared_ptr<const doc::PartModel>, std::shared_ptr<const doc::PartModel>> orphans;
    for (Component& c : a.components) {
        if (!c.part || std::none_of(c.part->external.begin(), c.part->external.end(),
                                    [&a](const Link& r) { return orphaned(r, a); })) {
            continue;
        }
        auto [now, fresh] = orphans.try_emplace(c.part);
        if (fresh) {
            auto next = std::make_shared<doc::PartModel>(*c.part);
            markOrphans(*next, a);
            now->second = std::move(next);
        }
        c.part = now->second;
    }
    Order order(a);
    struct Work {
        Component* owner;
        std::shared_ptr<const doc::PartModel> original;
        std::shared_ptr<doc::PartModel> next;
        bool dirty;
        QString circle;
    };
    std::map<QUuid, Work> parts;
    const auto use = [&](Component& c, const std::shared_ptr<const doc::PartModel>& part) {
        const auto original = c.part;
        for (auto& instance : a.components) {
            if (instance.part == original || (instance.part && instance.fileId == c.fileId &&
                                              instance.configuration == c.configuration && samePath(instance.file, c.file))) {
                instance.part = part;
            }
        }
    };
    // A reload can start from the file or the last result in the open document.
    // Compare all the cached results together before following links in either direction.
    for (const auto& [id, history] : order.histories) {
        auto& c = *a.component(id);
        const auto known = a.contextBuilds.find(id);
        const bool reuse = known != a.contextBuilds.end() && known->second->made &&
                           (known->second->from == c.part || known->second->made == c.part);
        QString circle;
        for (const auto& [at, run] : history) {
            if (!run.circle.isEmpty()) {
                circle = run.circle;
                break;
            }
        }
        parts.emplace(id, Work{&c, c.part, {}, !reuse, circle});
        if (reuse) {
            use(c, known->second->made);
        }
    }
    const auto sources = [&](const Component& c) {
        std::vector<ContextBuild::Source> inputs;
        for (const auto& ref : c.part->external) {
            if (ref.assembly == a.fileId && ref.owner == c.id && !ref.frozen) {
                const auto* source = a.component(ref.source);
                // A replacement with a missing pin can be repaired without moving it.
                const auto inputPart = [&](const QUuid& expected) {
                    return matchesFile(source, source && ref.kind == Link::Kind::Route ? source->fileId : expected)
                               ? source->part : nullptr;
                };
                inputs.push_back({ref.source, inputPart(ref.sourceFile),
                                  source ? Placement::of(relativePlacement(c, *source)) : Placement(),
                                  source ? source->name : QString()});
                for (const auto& step : ref.inside) {
                    source = source && source->assembly ? source->assembly->component(step.component) : nullptr;
                    inputs.push_back({step.component, inputPart(step.file),
                                      source ? source->placement : Placement(), source ? source->name : QString()});
                }
            }
        }
        return inputs;
    };
    // Follow changed inputs once in each direction, even when a file occurs several times.
    std::map<const doc::PartModel*, std::vector<Work*>> consumers;
    std::vector<Work*> changedParts;
    for (auto& [id, work] : parts) {
        if (!work.dirty) {
            const auto& inputs = a.contextBuilds.at(id)->sources;
            work.dirty = inputs != sources(*work.owner);
            for (const auto& input : inputs) {
                consumers[input.part.get()].push_back(&work);
            }
        }
        if (work.dirty) {
            changedParts.push_back(&work);
        }
    }
    while (!changedParts.empty()) {
        auto* source = changedParts.back();
        changedParts.pop_back();
        for (auto* consumer : consumers[source->owner->part.get()]) {
            if (!consumer->dirty) {
                consumer->dirty = true;
                changedParts.push_back(consumer);
            }
        }
    }

    // Parts edited apart can form a circle on reopening. Keep their saved
    // geometry intact. Other parts can still follow their own inputs.
    for (auto& [id, work] : parts) {
        if (work.dirty && !work.circle.isEmpty()) {
            auto saved = std::make_shared<doc::PartModel>(*work.original);
            for (auto& ref : saved->external) {
                if (ref.assembly == a.fileId && ref.owner == id && !ref.frozen) {
                    ref.failed = true;
                    ref.status = work.circle;
                }
            }
            use(*work.owner, saved);
        }
    }
    for (auto* run : order.steps) {
        auto& work = parts.at(run->owner->id);
        if (!work.dirty || !work.circle.isEmpty()) {
            continue;
        }
        auto& c = *work.owner;
        if (!work.next) {
            work.next = std::make_shared<doc::PartModel>(*c.part);
        }
        auto& next = *work.next;
        std::shared_ptr<doc::RouteGraph> edit;
        for (const auto& input : run->inputs) {
            auto& ref = next.external[input.link];
            const auto error = ref.kind == Link::Kind::Route ? resolveRoute(a, c, next, ref, edit)
                                                             : resolve(a, c, next, ref, order.limit(input, ref));
            ref.failed = !error.isEmpty();
            if (ref.failed) {
                ref.status = error;
            }
        }
        // All the guides of one route belong to the same run. If one is gone,
        // keep the whole previous path, including its original pin identities.
        auto& feature = next.features[run->first];
        if (feature.route && std::ranges::any_of(run->inputs, [&](const auto& input) {
                return next.external[input.link].failed;
            })) {
            feature.route = c.part->features[run->first].route;
            for (const auto& input : run->inputs) {
                auto& ref = next.external[input.link];
                if (!ref.failed) ref = c.part->external[input.link];
            }
        }
        if (run->needed) {
            const int rollback = work.original->rollback;
            next.rollback = run->end < static_cast<int>(next.features.size()) && (rollback < 0 || rollback > run->end)
                                ? run->end : rollback;
            if (next.afterLinks) {
                auto updated = next.afterLinks(next);
                use(c, updated);
                work.next.reset();
                continue;
            }
            doc::rebuild(next, c.part.get());
            for (const auto& ref : next.external) {
                if (ref.kind != Link::Kind::Route || ref.frozen) continue;
                auto* f = next.feature(ref.feature);
                if (!f || !f->routed) continue;
                if (ref.failed) {
                    f->state = doc::FeatureState::Warning;
                    f->message = ref.status;
                } else if (const auto* old = c.part->feature(ref.feature);
                           old && old->state == doc::FeatureState::Warning && f->message == old->message &&
                           std::ranges::any_of(c.part->external, [&](const Link& prev) {
                               return prev.id == ref.id && prev.failed && prev.status == f->message;
                           })) {
                    f->state = doc::FeatureState::Ok;
                    f->message.clear();
                }
            }
            use(c, work.next);
            work.next.reset();
        }
    }
    for (const auto& [id, work] : parts) {
        auto& c = *work.owner;
        if (work.dirty) {
            a.contextBuilds[id] = std::make_shared<ContextBuild>(ContextBuild{work.original, c.part, sources(c)});
        }
        changed |= work.original != c.part;
        if (c.part->afterLinks && c.message.isEmpty()) { // what it says about following: something left outside, for one
            for (const auto& f : c.part->features) {
                if (f.state == doc::FeatureState::Warning) {
                    c.message = f.message;
                    break;
                }
            }
        }
        for (const auto& ref : c.part->external) {
            if (ref.assembly == a.fileId && ref.owner == c.id && !ref.frozen && ref.failed) {
                c.message = ref.status;
            }
        }
    }
    return changed;
}

} // namespace bl::assembly
