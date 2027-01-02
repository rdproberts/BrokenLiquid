#pragma once

// What the parts around the wires have to say to the check of a wiring project: the terminals of its devices, the clips, the
// bends and whether a harness is up to date. It is read from the linked assembly and the parts of the harnesses. What is not
// known is left out: then the check says nothing of it.

#include "electrical/Project.h"

#include <QSet>

#include <vector>

namespace bl {
namespace assembly {
class PartCache;
}
namespace doc {
class DocumentBase;
}
} // namespace bl

namespace bl::electrical {

struct CopperRange { // mm², for what sizes a terminal is made
    double least = 0, most = 0;
    bool operator==(const CopperRange&) const = default;
};
// "22 AWG", "AWG 22-26", "0.5 - 1.5 mm²", "0.5 mm² to 1 mm²": the range of them all. Null: none can be read.
std::optional<CopperRange> copperRange(const QStringList& sizes);

struct WiringFit {
    struct Place { // of a device
        bool found = true; // its component in the assembly
        bool connector = false;
        int wiresPerPin = 0; // 0: not known
        std::optional<CopperRange> copper;
        QString sizes; // that, as the part has it
        bool operator==(const Place&) const = default;
    };
    struct Bundle {
        QUuid harness;
        QString clip;
        double diameter = 0, holds = 0; // mm
        QList<QUuid> wires;
        bool operator==(const Bundle&) const = default;
    };
    struct Bend {
        QUuid harness;
        double radius = 0, required = 0; // mm
        QList<QUuid> wires;
        bool operator==(const Bend&) const = default;
    };
    bool assembly = false;       // it is open, or can be read
    QHash<QUuid, Place> devices; // those with a component, if so
    QList<Bundle> bundles;       // that are too thick
    QList<Bend> bends;           // that are too tight, the tightest of each run
    QSet<QUuid> old;             // harnesses whose part is not as the table has it
    QHash<QUuid, QString> missing; // harness to the reason why its part cannot be read
    bool operator==(const WiringFit&) const = default;
};

// Documents that are open are taken as they are now, the others from their files.
WiringFit fitOf(const Project& project, assembly::PartCache& parts, const std::vector<doc::DocumentBase*>& open);

} // namespace bl::electrical
