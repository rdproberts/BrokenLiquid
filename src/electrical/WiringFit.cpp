#include "electrical/WiringFit.h"

#include "assembly/AssemblyDocument.h"
#include "assembly/AssemblyRebuild.h"
#include "electrical/Harness.h"
#include "route/Bundle.h"

#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <map>

namespace bl::electrical {
namespace {

using assembly::AssemblyModel;
using assembly::Component;
using Path = QList<QUuid>; // of occurrences, from the assembly down

const AssemblyModel* assemblyOf(const Project& p, assembly::PartCache& parts, const std::vector<doc::DocumentBase*>& open) {
    if (p.assembly.id.isNull()) {
        return nullptr;
    }
    for (doc::DocumentBase* d : open) {
        if (const auto* a = qobject_cast<const assembly::AssemblyDocument*>(d); a && a->fileId() == p.assembly.id) {
            return &a->model();
        }
    }
    const AssemblyModel* model = parts.get(p.assembly.path).assembly.get(); // the cache keeps it
    return model && model->fileId == p.assembly.id ? model : nullptr;
}

struct Everything { // in the assembly, by where it is
    QHash<Path, const Component*> at;
    QHash<QUuid, const Component*> byFile;

    void collect(const AssemblyModel& model, const Path& above) {
        for (const Component& c : model.components) {
            if (c.suppressed) {
                continue;
            }
            const Path path = above + Path{c.id};
            at.insert(path, &c);
            if (!byFile.contains(c.fileId)) {
                byFile.insert(c.fileId, &c);
            }
            if (c.assembly) {
                collect(*c.assembly, path);
            }
        }
    }
};

const doc::PartModel* partOf(const Harness& h, const Everything& all, assembly::PartCache& parts, const std::vector<doc::DocumentBase*>& open) {
    for (doc::DocumentBase* d : open) {
        if (const auto* part = qobject_cast<const doc::Document*>(d); part && part->fileId() == h.part.id) {
            return &part->model();
        }
    }
    if (const Component* c = all.byFile.value(h.part.id); c && c->part) {
        return c->part.get();
    }
    const doc::PartModel* part = parts.get(h.part.path).part.get();
    return part && part->fileId == h.part.id ? part : nullptr;
}

QString clipName(const doc::PartModel& part, const doc::BuiltConnection& clip, const Component* in) {
    const QString own = part.datumName(clip.id);
    return in ? in->name + QLatin1Char('/') + own : own;
}

// Every bundle that is too thick for a clip it runs through. Two runs through one clip fill it together.
void lookAtClips(WiringFit& fit, const Harness& h, const doc::PartModel& part, const doc::RouteGraph& graph, const Everything& all) {
    struct Through {
        const doc::BuiltConnection* clip = nullptr;
        QString name;
        QList<QUuid> wires;
    };
    std::map<std::pair<Path, QUuid>, Through> clips;
    for (const doc::RouteNode& node : graph.nodes) {
        if (node.kind != doc::RouteNode::Kind::Clip) {
            continue;
        }
        Path path;
        const doc::PartModel* owner = &part;
        const Component* in = nullptr;
        if (!node.link.isNull()) {
            const auto link = std::ranges::find(part.external, node.link, &doc::ExternalReference::id);
            if (link == part.external.end()) {
                continue;
            }
            path << link->source;
            for (const auto& step : link->inside) {
                path << step.component;
            }
            in = all.at.value(path);
            owner = in ? in->part.get() : nullptr;
        }
        const auto clip = owner ? std::ranges::find(owner->connections, node.connection, &doc::BuiltConnection::id) : decltype(owner->connections.begin()){};
        if (!owner || clip == owner->connections.end() || !(clip->largest > 0)) {
            continue;
        }
        Through& through = clips[{path, node.connection}];
        through.clip = &*clip;
        through.name = clipName(*owner, *clip, in);
        for (const doc::RouteSegment& s : graph.segments) {
            if (std::ranges::find(s.nodes, node.id) != s.nodes.end()) {
                for (const QUuid& wire : s.wires) {
                    if (!through.wires.contains(wire)) {
                        through.wires << wire;
                    }
                }
            }
        }
    }
    QHash<QUuid, double> diameters;
    for (const doc::RouteWire& w : graph.wires) {
        diameters.insert(w.id, w.diameter);
    }
    for (const auto& [key, through] : clips) {
        std::vector<double> each;
        for (const QUuid& wire : through.wires) {
            each.push_back(diameters.value(wire));
        }
        if (const double thick = each.empty() ? 0 : route::bundleDiameter(each); thick > through.clip->largest * 1.001) {
            fit.bundles << WiringFit::Bundle{h.id, through.name, thick, through.clip->largest, through.wires};
        }
    }
}

} // namespace

std::optional<CopperRange> copperRange(const QStringList& sizes) {
    static const QRegularExpression between(QStringLiteral("\\s*(?:\\bto\\b|\\.\\.+|…|–|—|(?<=[0-9²2mG])\\s*-\\s*(?=[0-9A]))\\s*"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression awg(QStringLiteral("awg"), QRegularExpression::CaseInsensitiveOption), plain(QStringLiteral("^[0-9]+([.,/][0-9]+)?$"));
    std::optional<CopperRange> range;
    for (const QString& text : sizes) {
        const bool gauge = text.contains(awg);
        for (QString end : text.split(between, Qt::SkipEmptyParts)) {
            end = end.trimmed();
            if (gauge && plain.match(end).hasMatch()) { // AWG 22-26
                end += QStringLiteral(" AWG");
            }
            if (const auto size = wireSize(end)) {
                const double mm2 = size->mm2();
                range = range ? CopperRange{std::min(range->least, mm2), std::max(range->most, mm2)} : CopperRange{mm2, mm2};
            }
        }
    }
    return range;
}

WiringFit fitOf(const Project& p, assembly::PartCache& parts, const std::vector<doc::DocumentBase*>& open) {
    WiringFit fit;
    Everything all;
    if (const AssemblyModel* model = assemblyOf(p, parts, open)) {
        fit.assembly = true;
        all.collect(*model, {});
        for (const Device& d : p.devices) {
            if (d.component.isEmpty()) {
                continue;
            }
            WiringFit::Place place;
            const Component* c = all.at.value(d.component);
            if (!c) {
                place.found = false;
            } else if (c->part) {
                const doc::ElectricalSpec& spec = c->part->electrical.spec;
                place.connector = spec.kind == QLatin1String("plug") || spec.kind == QLatin1String("socket") || spec.kind == QLatin1String("terminal");
                place.wiresPerPin = spec.wiresPerPin;
                place.copper = copperRange(spec.wireSizes);
                place.sizes = spec.wireSizes.join(QStringLiteral(", "));
            }
            fit.devices.insert(d.id, std::move(place));
        }
    }
    QList<const Harness*> made;
    std::vector<const doc::PartModel*> models;
    for (const Harness& h : p.harnesses) {
        if (h.part.id.isNull()) {
            continue;
        }
        const doc::PartModel* part = partOf(h, all, parts, open);
        const doc::Feature* f = part ? harnessFeature(*part) : nullptr;
        if (!f || !f->route || f->route->snapshot->harness != h.id) {
            fit.missing.insert(h.id, part ? QObject::tr("%1 is not the part of this harness").arg(QFileInfo(h.part.path).fileName())
                                          : QObject::tr("%1 cannot be read").arg(QFileInfo(h.part.path).fileName()));
            continue;
        }
        made << &h;
        models.push_back(part);
        if (!f->routed) {
            continue;
        }
        QHash<QUuid, WiringFit::Bend> tightest;
        for (const doc::TightBend& bend : f->routed->bends) {
            WiringFit::Bend& b = tightest[bend.segment];
            if (b.required == 0 || bend.radius / bend.required < b.radius / b.required) {
                b = {h.id, bend.radius, bend.required, {}};
            }
        }
        for (const doc::RouteSegment& s : f->route->segments) {
            if (const auto bend = tightest.constFind(s.id); bend != tightest.cend()) {
                fit.bends << *bend;
                fit.bends.last().wires = QList<QUuid>(s.wires.begin(), s.wires.end());
            }
        }
        lookAtClips(fit, h, *part, *f->route, all);
    }
    const std::vector<bool> old = harnessesStale(p, models);
    for (std::size_t i = 0; i < old.size(); ++i) {
        if (old[i]) {
            fit.old.insert(made[static_cast<qsizetype>(i)]->id);
        }
    }
    return fit;
}

} // namespace bl::electrical
