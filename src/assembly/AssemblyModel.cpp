#include "assembly/AssemblyModel.h"

#include <QFileInfo>

#include <set>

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

QString componentName(const AssemblyModel& model, const QString& file) {
    const QString base = QFileInfo(file).completeBaseName();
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
