#include "assembly/Context.h"
#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/MateGeometry.h"
#include "doc/PartFile.h"

#include "doc/EdgeProjection.h"
#include "doc/Rebuild.h"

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

// Test files as well as occurrences. Another instance of this part cannot be its own source.
bool dependsOn(const AssemblyModel& a, const Component& source, const QUuid& target, QSet<QUuid>& seen) {
    if (source.fileId == target) {
        return true;
    }
    if (!source.part || seen.contains(source.id)) {
        return false;
    }
    seen.insert(source.id);
    for (const auto& r : source.part->external) {
        if (!r.frozen && r.assembly == a.fileId) {
            if (const auto* c = a.component(r.source); c && dependsOn(a, *c, target, seen)) {
                return true;
            }
        }
    }
    return false;
}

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

QString resolve(const AssemblyModel& a, const Component& owner, doc::PartModel& part, Link& r) {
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
    for (const auto& b : source->part->bodies) {
        if (prefix.empty() || (!b.named.faces.empty() && b.named.faces.front().second.starts_with(prefix))) {
            shapes.push_back(&b.named);
        }
    }
    r.status = QObject::tr("Up to date");
    const auto note = [&](kernel::RefStatus status) {
        if (status != kernel::RefStatus::Exact) {
            r.status = QObject::tr("Check this reference. The geometry was matched by shape.");
        }
    };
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
    if (!sketch && part.feature(r.feature)) {
        return QObject::tr("Choose a sketch for the reference.");
    }
    if (!sketch) {
        auto& entry = part.features.emplace_back();
        entry.type = doc::FeatureType::Sketch;
        r.feature = entry.id;
        sketch = &part.sketches.emplace_back();
        sketch->id = entry.id;
        sketch->name = QStringLiteral("Sketch%1").arg(++part.sketchCount);
    }
    sketch->face.reset();
    sketch->onPlane = {};
    sketch->planeName = r.component;
    sketch->plane = plane;
    return {};
}
} // namespace

QString addReference(const AssemblyModel& a, const Component& owner, doc::PartModel& part, Link& r) {
    const auto* source = a.component(r.source);
    if (!source || !source->part || owner.isCopy() || owner.assembly) {
        return QObject::tr("Choose a part to edit and another component to refer to.");
    }
    QSet<QUuid> seen;
    if (source->id == owner.id || dependsOn(a, *source, part.fileId, seen)) {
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
    const auto error = resolve(a, owner, part, r);
    if (!error.isEmpty()) {
        return error;
    }
    if (r.kind != Link::Kind::Projection) {
        std::erase_if(part.external, [&](const Link& old) { return old.feature == r.feature && old.kind == r.kind; });
    }
    part.external.push_back(r);
    return {};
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

QString changeReference(doc::PartModel& part, const QUuid& id, bool freeze, bool remove, const AssemblyModel* a) {
    bool found = false;
    for (auto& r : part.external) {
        if (id.isNull() || r.id == id) {
            found = true;
            if (!remove && !freeze && a && a->fileId == r.assembly) {
                QSet<QUuid> seen;
                if (const auto* c = a->component(r.source); c && dependsOn(*a, *c, part.fileId, seen)) {
                    return loopMessage();
                }
            }
            r.frozen = freeze;
            r.status.clear();
        }
    }
    if (remove) {
        std::erase_if(part.external, [&](const Link& r) { return id.isNull() || id == r.id; });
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
// Refresh a source before evaluating any of its consumers.
bool refreshReferences(AssemblyModel& a) {
    QSet<QUuid> visited;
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
    const std::function<void(Component&)> visit = [&](Component& c) {
        if (!c.part || c.part->external.empty() || visited.contains(c.id)) {
            return;
        }
        visited.insert(c.id);
        const auto original = c.part;
        std::shared_ptr<doc::PartModel> next;
        for (const auto& ref : original->external) {
            if (ref.assembly == a.fileId && ref.owner == c.id && !ref.frozen) {
                if (auto* source = a.component(ref.source)) {
                    visit(*source);
                }
                if (!next) {
                    next = std::make_shared<doc::PartModel>(*original);
                }
            }
        }
        if (!next) {
            return;
        }
        // Nothing it is made from has changed or moved since it was last made.
        ContextBuild made{original, {}, {}};
        for (const auto& ref : original->external) {
            if (ref.assembly == a.fileId && ref.owner == c.id && !ref.frozen) {
                const auto* source = a.component(ref.source);
                made.sources.push_back({ref.source, matchesFile(source, ref.sourceFile) ? source->part : nullptr,
                                        source ? Placement::of(relativePlacement(c, *source)) : Placement(),
                                        source ? source->name : QString()});
                for (const auto& step : ref.inside) {
                    source = source && source->assembly ? source->assembly->component(step.component) : nullptr;
                    made.sources.push_back({step.component, matchesFile(source, step.file) ? source->part : nullptr,
                                            source ? source->placement : Placement(), source ? source->name : QString()});
                }
            }
        }
        const auto use = [&](const std::shared_ptr<const doc::PartModel>& part) {
            for (auto& instance : a.components) { // the others of the file, in this configuration, are the same part
                if (instance.part == original ||
                    (instance.part && samePath(instance.file, c.file) && instance.configuration == c.configuration)) {
                    instance.part = part;
                }
            }
            changed = true;
        };
        if (const auto known = a.contextBuilds.find(c.id); known != a.contextBuilds.end() && known->second->made &&
                                                           (known->second->from == original || known->second->made == original) &&
                                                           known->second->sources == made.sources) {
            if (known->second->made != original) {
                use(known->second->made);
            }
            for (const auto& ref : known->second->made->external) {
                if (ref.assembly == a.fileId && ref.owner == c.id && !ref.frozen && ref.failed) {
                    c.message = ref.status;
                }
            }
            return;
        }
        for (auto& ref : next->external) {
            if (ref.assembly != a.fileId || ref.owner != c.id || ref.frozen) {
                continue;
            }
            QSet<QUuid> seen;
            const auto* source = a.component(ref.source);
            const auto error = source && dependsOn(a, *source, c.fileId, seen) ? loopMessage()
                                                                               : resolve(a, c, *next, ref);
            ref.failed = !error.isEmpty();
            if (ref.failed) {
                ref.status = error;
                c.message = error;
            }
        }
        doc::rebuild(*next, original.get());
        use(next);
        made.made = std::move(next);
        a.contextBuilds[c.id] = std::make_shared<const ContextBuild>(std::move(made));
    };
    for (auto& component : a.components) {
        visit(component);
    }
    return changed;
}

} // namespace bl::assembly
