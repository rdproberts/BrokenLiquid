#include "assembly/SubAssembly.h"

#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/StandardParts.h"

#include <BRepBndLib.hxx>
#include <BRepBuilderAPI_MakeVertex.hxx>
#include <BRepExtrema_DistShapeShape.hxx>
#include <Bnd_Box.hxx>
#include <TopExp_Explorer.hxx>
#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>

#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <limits>

namespace bl::assembly {
namespace {

// The body where `at` puts it, its face names starting with `prefix`.
doc::Body placed(const doc::Body& body, const TopLoc_Location& at, const std::string& prefix) {
    doc::Body out;
    out.shape = body.shape.Moved(at);
    out.named.shape = body.named.shape.IsNull() ? body.named.shape : body.named.shape.Moved(at);
    out.named.faces.reserve(body.named.faces.size());
    for (const auto& [face, name] : body.named.faces) {
        out.named.add(TopoDS::Face(face.Moved(at)), prefix + name);
    }
    for (const auto& [ref, color] : body.faceColors) {
        if (ref.signature.surface < 0) { // found by name alone (an imported face)
            out.faceColors.emplace_back(kernel::FaceRef{prefix + ref.name, {}}, color);
            continue;
        }
        const kernel::Resolved r = kernel::resolve({&body.named}, ref);
        if (r.status != kernel::RefStatus::Missing && !r.face.IsNull()) {
            out.faceColors.emplace_back(kernel::referenceTo(out.named, TopoDS::Face(r.face.Moved(at))), color);
        }
    }
    return out;
}

void addOwners(const AssemblyModel& model, const QString& id, const QString& name, std::vector<BodyOwner>& out) {
    for (const Component& c : model.components) {
        if (c.suppressed || !c.part) {
            continue;
        }
        const BodyOwner owner{id + c.id.toString(QUuid::WithoutBraces), name + c.name, out.empty() ? 0 : out.back().order + 1};
        if (c.assembly) {
            addOwners(*c.assembly, owner.id + QLatin1Char('/'), owner.name + QLatin1Char('/'), out);
            continue;
        }
        for (const doc::Body& b : c.part->bodies) {
            if (!b.shape.IsNull()) {
                out.push_back(owner);
            }
        }
    }
}

} // namespace

std::vector<BodyOwner> bodyOwners(const AssemblyModel& model) {
    std::vector<BodyOwner> out;
    addOwners(model, {}, {}, out);
    return out;
}

bool isAssemblyFile(const QString& path) {
    return QFileInfo(path).suffix().compare(QLatin1String(kAssemblyExtension), Qt::CaseInsensitive) == 0;
}

static QUuid innerDatum(const QUuid& occurrence, const QUuid& file, const QUuid& feature) {
    return QUuid::createUuidV5(occurrence, file.toRfc4122() + feature.toRfc4122());
}

doc::DatumRef flatDatum(const MateRef& ref) {
    auto datum = ref.datum;
    for (auto it = ref.inside.rbegin(); it != ref.inside.rend(); ++it)
        datum.feature = innerDatum(it->component, it->file, datum.feature);
    return datum;
}

doc::PartModel asPart(const AssemblyModel& model, bool shown) {
    doc::PartModel out;
    out.fileId = model.fileId;
    out.units = model.units;
    out.properties = model.properties;
    for (const Component& c : model.components) {
        if (c.suppressed || !c.part) {
            continue;
        }
        const TopLoc_Location at(shown ? c.shown() : c.placement.trsf());
        const std::string prefix = c.id.toString(QUuid::WithoutBraces).toStdString() + "|";
        const doc::PartModel& part = shown ? *c.shownPart() : *c.part;
        auto key = [&](const QUuid& id) { return innerDatum(c.id, c.fileId, id); };
        for (const auto& p : part.points)
            out.points.push_back({key(p.id), p.point.Transformed(at.Transformation())});
        const auto frame = [&](const auto& f) {
            out.csystems.push_back({key(f.id), f.axes.Transformed(at.Transformation())});
        };
        for (const auto& f : part.csystems) frame(f);
        for (const auto& f : part.connections) frame(f);
        for (const doc::Body& b : part.bodies) {
            if (b.shape.IsNull()) {
                continue;
            }
            doc::Body body = placed(b, at, prefix);
            body.id = QUuid::createUuidV5(c.id, b.id.toString());
            body.name = c.part->bodies.size() > 1 ? c.name + QLatin1Char('/') + b.name : c.name;
            body.visible = b.visible && !c.hidden;
            body.color = b.color ? b.color : c.part->color;
            out.bodies.push_back(std::move(body));
        }
        if (!c.hidden) {
            for (doc::BuiltThread thread : knownThreads(part)) { // drawings show them
                thread.axis.Transform(at.Transformation());
                out.threads.push_back(std::move(thread));
            }
            for (const auto& [print, own] : part.prints) {
                out.prints.push_back({print, at.Transformation() * own});
            }
        }
    }
    return out;
}

namespace {

bool samePlace(const Placement& a, const Placement& b) {
    return a.position.IsEqual(b.position, 1e-9) && std::abs(std::abs(a.rotation.Dot(b.rotation)) - 1.0) < 1e-14;
}

} // namespace

bool floats(const AssemblyModel& model, const Component& inner) {
    if (inner.fixed || inner.isCopy() || inner.suppressed || !inner.part) {
        return false;
    }
    for (const Component& c : model.components) {
        if (c.fixed && !c.isCopy() && !c.suppressed && c.part) {
            return true;
        }
    }
    const auto first = std::ranges::find_if(model.components, [](const Component& c) { return !c.isCopy() && !c.suppressed && c.part; });
    return first == model.components.end() || first->id != inner.id;
}

void flex(Component& c) {
    if (!c.rigid || !c.opened) {
        return;
    }
    std::erase_if(c.inside, [&c](const auto& at) {
        const Component* inner = c.rigid->component(at.first);
        return !inner || !floats(*c.rigid, *inner);
    });
    const auto from = c.assembly ? c.assembly : c.rigid;
    bool moved = false;
    for (const Component& inner : from->components) {
        const auto at = c.inside.find(inner.id);
        moved = moved || (at != c.inside.end() && !samePlace(at->second, inner.placement));
    }
    if (!moved && c.assembly && c.part) {
        return;
    }
    const auto own = std::make_shared<AssemblyModel>(*from);
    for (Component& inner : own->components) {
        if (const auto at = c.inside.find(inner.id); at != c.inside.end()) {
            inner.placement = at->second;
        }
    }
    placeCopies(*own);
    c.part = std::make_shared<doc::PartModel>(asPart(*own));
    c.assembly = own;
}

const Component* innerOf(const Component& c, const MateRef& ref) {
    return c.flexible && c.assembly ? c.assembly->component(innerIdOf(ref)) : nullptr;
}

QUuid innerIdOf(const MateRef& ref) {
    if (!ref.inside.empty()) return ref.inside.front().component;
    if (ref.kind != MateRef::Kind::Face && ref.kind != MateRef::Kind::Edge) {
        return {};
    }
    const std::string& name = ref.kind == MateRef::Kind::Face ? ref.face.name : ref.edge.face1;
    const size_t bar = name.find('|');
    return bar == std::string::npos ? QUuid() : QUuid::fromString(QString::fromStdString(name.substr(0, bar)));
}

void pullApart(Component& c, const std::map<QUuid, gp_Vec>& ways) {
    if (!c.assembly || std::ranges::none_of(ways, [](const auto& w) { return w.second.SquareMagnitude() > 0.0; })) {
        c.apart.reset();
        return;
    }
    const gp_Trsf back = c.placement.trsf().Inverted();
    const auto wayOf = [&](const Component& inner) {
        const auto it = ways.find(inner.id);
        return it == ways.end() ? gp_Vec() : it->second.Transformed(back);
    };
    if (c.apart && c.apart->from == c.part &&
        std::ranges::all_of(c.apart->assembly->components, [&](const Component& inner) {
            return (wayOf(inner) - inner.exploded).SquareMagnitude() < 1e-18;
        })) {
        return; // shown so already
    }
    const auto own = std::make_shared<AssemblyModel>(*c.assembly);
    for (Component& inner : own->components) {
        inner.exploded = wayOf(inner);
        inner.apart.reset();
    }
    const auto apart = std::make_shared<Apart>();
    apart->from = c.part;
    apart->part = std::make_shared<doc::PartModel>(asPart(*own, true));
    apart->assembly = own;
    c.apart = apart;
}

QUuid innerAt(const Component& c, const gp_Pnt& at, bool shown) {
    if (!c.flexible || !c.assembly) {
        return {};
    }
    const TopoDS_Shape point = BRepBuilderAPI_MakeVertex(at).Shape();
    double best = std::numeric_limits<double>::max();
    const Component* found = nullptr;
    const bool moved = shown && c.apart;
    for (const Component& inner : (moved ? c.apart->assembly : c.assembly)->components) {
        if (inner.suppressed || inner.hidden || !inner.part) {
            continue;
        }
        const TopLoc_Location placed(moved ? inner.shown() : inner.placement.trsf());
        for (const doc::Body& b : inner.part->bodies) {
            if (b.shape.IsNull() || !b.visible) {
                continue;
            }
            const TopoDS_Shape shape = b.shape.Moved(placed);
            Bnd_Box box, spot;
            BRepBndLib::Add(shape, box);
            spot.Add(at);
            if (box.IsVoid() || box.Distance(spot) >= best) {
                continue;
            }
            // From its skin: a point inside one part can be on the face of another.
            for (TopExp_Explorer face(shape, TopAbs_FACE); face.More(); face.Next()) {
                if (const BRepExtrema_DistShapeShape d(point, face.Current()); d.IsDone() && d.Value() < best) {
                    best = d.Value();
                    found = &inner;
                }
            }
        }
    }
    return found && floats(*c.assembly, *found) ? found->id : QUuid();
}

bool onOnePart(const AssemblyModel& model, const MateRef& first, const MateRef& second) {
    if (first.component != second.component) {
        return false;
    }
    const Component* c = model.component(first.component);
    if (!c || !c->flexible || !c->assembly) {
        return true;
    }
    const auto moving = [c](const MateRef& ref) {
        const Component* inner = innerOf(*c, ref);
        return inner && floats(*c->assembly, *inner) ? inner->id : QUuid();
    };
    return moving(first) == moving(second);
}

SidePlace placeOf(const AssemblyModel& model, const MateRef& ref) {
    const Component* c = model.component(ref.component);
    if (!c) {
        return {};
    }
    SidePlace out{c->part, c->placement.trsf()};
    if (c->flexible && c->rigid && c->opened) {
        out.part = c->opened;
        if (const Component* now = innerOf(*c, ref)) {
            if (const Component* then = c->rigid->component(now->id)) {
                out.at = out.at * now->placement.trsf() * then->placement.trsf().Inverted();
            }
        }
    }
    return out;
}

} // namespace bl::assembly
