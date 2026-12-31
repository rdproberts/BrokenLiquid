#include "assembly/AssemblyModel.h"

#include <QFileInfo>

#include <set>
#include <vector>

namespace bl::assembly {

gp_Trsf Placement::trsf() const {
    gp_Trsf t;
    t.SetRotation(rotation);
    t.SetTranslationPart(gp_Vec(position));
    return t;
}

Placement Placement::of(const gp_Trsf& trsf) {
    Placement p;
    p.rotation = trsf.GetRotation();
    p.position = trsf.TranslationPart();
    return p;
}

bool Placement::operator==(const Placement& o) const {
    return position.X() == o.position.X() && position.Y() == o.position.Y() && position.Z() == o.position.Z() &&
           rotation.X() == o.rotation.X() && rotation.Y() == o.rotation.Y() && rotation.Z() == o.rotation.Z() &&
           rotation.W() == o.rotation.W();
}

bool ContextBuild::Source::operator==(const Source& o) const {
    return component == o.component && part == o.part && name == o.name &&
           (placement.position - o.placement.position).Modulus() < 1e-6 &&
           std::abs(placement.rotation.Dot(o.placement.rotation)) > 1.0 - 1e-15;
}

const char* mateStateName(MateState state) {
    switch (state) {
    case MateState::Ok: return "ok";
    case MateState::Redundant: return "redundant";
    case MateState::Conflicting: return "conflicting";
    case MateState::Unsupported: return "unsupported";
    case MateState::Broken: return "broken";
    case MateState::Suppressed: return "suppressed";
    }
    return "ok";
}

const Component* AssemblyModel::component(const QUuid& id) const {
    for (const Component& c : components) {
        if (c.id == id) {
            return &c;
        }
    }
    return nullptr;
}
Component* AssemblyModel::component(const QUuid& id) {
    return const_cast<Component*>(std::as_const(*this).component(id));
}

const Mate* AssemblyModel::mate(const QUuid& id) const {
    for (const Mate& m : mates) {
        if (m.id == id) {
            return &m;
        }
    }
    return nullptr;
}
Mate* AssemblyModel::mate(const QUuid& id) { return const_cast<Mate*>(std::as_const(*this).mate(id)); }

const ComponentPattern* AssemblyModel::pattern(const QUuid& id) const {
    for (const ComponentPattern& p : patterns) {
        if (p.id == id) {
            return &p;
        }
    }
    return nullptr;
}
ComponentPattern* AssemblyModel::pattern(const QUuid& id) {
    return const_cast<ComponentPattern*>(std::as_const(*this).pattern(id));
}

bool ComponentPattern::skips(const QUuid& seed, int copy) const {
    return std::ranges::any_of(skip, [&](const Skip& s) { return s.copy == copy && (s.seed.isNull() || s.seed == seed); });
}

void ComponentPattern::leaveOut(const QUuid& seed, int copy) {
    if (skips(seed, copy)) {
        return;
    }
    skip.push_back({copy, seed});
    if (std::ranges::all_of(seeds, [&](const QUuid& s) { return skips(s, copy); })) {
        std::erase_if(skip, [copy](const Skip& s) { return s.copy == copy; });
        skip.push_back({copy, {}});
    }
    std::ranges::stable_sort(skip, {}, &Skip::copy);
}

bool ComponentPattern::hides(const Component& seed, int copy) const {
    const auto it = std::ranges::find_if(looks, [&](const Look& l) { return l.copy == copy && l.seed == seed.id; });
    return it != looks.end() ? it->hidden : seed.hidden;
}

void setHidden(AssemblyModel& model, const std::map<QUuid, bool>& hidden) {
    for (Component& c : model.components) {
        if (const auto it = hidden.find(c.id); it != hidden.end() && !c.isCopy()) {
            c.hidden = it->second;
        }
    }
    for (Component& c : model.components) {
        ComponentPattern* p = c.isCopy() ? model.pattern(c.pattern) : nullptr;
        const Component* seed = p ? model.component(c.seed) : nullptr;
        if (!seed) {
            continue;
        }
        if (const auto it = hidden.find(c.id); it != hidden.end()) {
            std::erase_if(p->looks, [&c](const ComponentPattern::Look& l) { return l.copy == c.copy && l.seed == c.seed; });
            if (it->second != seed->hidden) {
                p->looks.push_back({c.copy, c.seed, it->second});
            }
        }
        c.hidden = p->hides(*seed, c.copy);
    }
}

const ExplodedView* AssemblyModel::explodedView(const QUuid& id) const {
    for (const ExplodedView& v : explodedViews) {
        if (v.id == id) {
            return &v;
        }
    }
    return nullptr;
}
ExplodedView* AssemblyModel::explodedView(const QUuid& id) {
    return const_cast<ExplodedView*>(std::as_const(*this).explodedView(id));
}

bool sameInput(const AssemblyModel& a, const AssemblyModel& b) {
    if (a.scene != b.scene) {
        return false;
    }
    // The copies patterns make are not input.
    const auto own = [](const AssemblyModel& m) {
        std::vector<const Component*> out;
        for (const Component& c : m.components) {
            if (!c.isCopy()) {
                out.push_back(&c);
            }
        }
        return out;
    };
    const std::vector<const Component*> ownA = own(a), ownB = own(b);
    if (a.fileId != b.fileId || a.units != b.units || a.properties != b.properties || a.addonData != b.addonData ||
        a.supplies != b.supplies || a.ignoredFits != b.ignoredFits ||
        ownA.size() != ownB.size() || a.mates.size() != b.mates.size() || a.patterns.size() != b.patterns.size() ||
        a.explodedViews.size() != b.explodedViews.size() || a.exploded != b.exploded || a.studies != b.studies) {
        return false;
    }
    for (size_t i = 0; i < a.explodedViews.size(); ++i) {
        if (!a.explodedViews[i].sameInput(b.explodedViews[i])) {
            return false;
        }
    }
    for (size_t i = 0; i < a.patterns.size(); ++i) {
        if (!a.patterns[i].sameInput(b.patterns[i])) {
            return false;
        }
    }
    for (size_t i = 0; i < ownA.size(); ++i) {
        const Component& x = *ownA[i];
        const Component& y = *ownB[i];
        if (x.id != y.id || x.name != y.name || x.file != y.file || x.fileId != y.fileId ||
            !(x.placement == y.placement) || x.fixed != y.fixed || x.hidden != y.hidden || x.suppressed != y.suppressed ||
            x.transparent != y.transparent || x.configuration != y.configuration || x.flexible != y.flexible || x.inside != y.inside) {
            return false;
        }
    }
    for (size_t i = 0; i < a.mates.size(); ++i) {
        const Mate& x = a.mates[i];
        const Mate& y = b.mates[i];
        if (x.id != y.id || x.name != y.name || x.type != y.type || x.refs != y.refs || x.alignment != y.alignment ||
            x.contacts != y.contacts || x.flip != y.flip || x.value != y.value || x.value2 != y.value2 || x.limited != y.limited ||
            x.minimum != y.minimum || x.maximum != y.maximum || !(x.lock == y.lock) || x.suppressed != y.suppressed) {
            return false;
        }
    }
    return true;
}

QString componentName(const AssemblyModel& model, const QString& file) {
    return numberedName(model, QFileInfo(file).completeBaseName());
}

QString numberedName(const AssemblyModel& model, const QString& base) {
    std::set<QString> used;
    for (const Component& c : model.components) {
        used.insert(c.name);
    }
    for (int n = 1;; ++n) {
        const QString name = QStringLiteral("%1<%2>").arg(base).arg(n);
        if (!used.contains(name)) {
            return name;
        }
    }
}

bool nameTaken(const AssemblyModel& model, const QString& name, const QUuid& own) {
    return std::ranges::any_of(model.components, [&](const Component& c) { return c.id != own && c.name == name; });
}

QString explodedViewName(const AssemblyModel& model) {
    std::set<QString> used;
    for (const ExplodedView& v : model.explodedViews) {
        used.insert(v.name);
    }
    for (int n = 1;; ++n) {
        const QString name = QStringLiteral("Exploded View%1").arg(n);
        if (!used.contains(name)) {
            return name;
        }
    }
}

QString patternName(const AssemblyModel& model) {
    std::set<QString> used;
    for (const ComponentPattern& p : model.patterns) {
        used.insert(p.name);
    }
    for (int n = 1;; ++n) {
        const QString name = QStringLiteral("ComponentPattern%1").arg(n);
        if (!used.contains(name)) {
            return name;
        }
    }
}

namespace {

int dropComponents(AssemblyModel& model, const std::set<QUuid>& gone) {
    std::erase_if(model.components, [&gone](const Component& c) { return gone.contains(c.id); });
    std::erase_if(model.ignoredFits, [&gone](const auto& entry) {
        return gone.contains(entry.first.first.first) || gone.contains(entry.first.second.first);
    });
    for (ExplodedView& v : model.explodedViews) {
        for (ExplodeStep& s : v.steps) {
            std::erase_if(s.components, [&gone](const QUuid& id) { return gone.contains(id); });
            std::erase_if(s.inside, [&gone](const auto& part) { return gone.contains(part.first); });
        }
        std::erase_if(v.steps, [](const ExplodeStep& s) { return s.empty(); });
    }
    const auto mates = std::erase_if(model.mates, [&gone](const Mate& m) {
        return gone.contains(m.refs[0].component) || gone.contains(m.refs[1].component);
    });
    dropLostMotors(model);
    return static_cast<int>(mates);
}

} // namespace

bool isMated(const AssemblyModel& model, const QUuid& component) {
    if (const Component* c = model.component(component); c && c->flexible) {
        return true; // to what is in it
    }
    return std::ranges::any_of(model.mates, [&component](const Mate& m) {
        return (m.state == MateState::Ok || m.state == MateState::Redundant) &&
               (m.refs[0].component == component || m.refs[1].component == component);
    });
}

void dropLostMotors(AssemblyModel& model) {
    for (MotionStudy& study : model.studies) {
        if (std::erase_if(study.motors, [&model](const Motor& m) { return !model.mate(m.mate); }) > 0) {
            study.result.reset();
        }
    }
}

void deleteMates(AssemblyModel& model, const std::vector<QUuid>& ids) {
    std::erase_if(model.mates, [&ids](const Mate& m) { return std::ranges::find(ids, m.id) != ids.end(); });
    dropLostMotors(model);
}

int deleteComponents(AssemblyModel& model, const std::vector<QUuid>& ids) {
    std::set<QUuid> gone, thinned;
    for (const QUuid& id : ids) {
        const Component* c = model.component(id);
        if (!c) {
            continue;
        }
        gone.insert(id);
        if (ComponentPattern* p = c->isCopy() ? model.pattern(c->pattern) : nullptr) {
            p->leaveOut(c->seed, c->copy);
            thinned.insert(p->id);
        }
    }
    std::set<QUuid> emptied;
    for (ComponentPattern& p : model.patterns) {
        std::erase_if(p.seeds, [&gone](const QUuid& s) { return gone.contains(s); });
        // Nothing to copy any more, or its last copy (a mirror's only one) left out.
        const bool lastGone = thinned.contains(p.id) && std::ranges::none_of(model.components, [&](const Component& c) {
            return c.pattern == p.id && !gone.contains(c.id);
        });
        if (p.seeds.empty() || lastGone) {
            emptied.insert(p.id);
        }
    }
    std::erase_if(model.patterns, [&emptied](const ComponentPattern& p) { return emptied.contains(p.id); });
    for (const Component& c : model.components) {
        if (c.isCopy() && (gone.contains(c.seed) || emptied.contains(c.pattern))) {
            gone.insert(c.id);
        }
    }
    return dropComponents(model, gone);
}

int deletePattern(AssemblyModel& model, const QUuid& id) {
    std::erase_if(model.patterns, [&id](const ComponentPattern& p) { return p.id == id; });
    std::set<QUuid> gone;
    for (const Component& c : model.components) {
        if (c.pattern == id) {
            gone.insert(c.id);
        }
    }
    return dropComponents(model, gone);
}

QString mateName(const AssemblyModel& model, MateType type) {
    const QString base = QString::fromLatin1(mateTypeName(type));
    std::set<QString> used;
    for (const Mate& m : model.mates) {
        used.insert(m.name);
    }
    for (int n = 1;; ++n) {
        const QString name = base + QString::number(n);
        if (!used.contains(name)) {
            return name;
        }
    }
}

} // namespace bl::assembly
