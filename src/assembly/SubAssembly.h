#pragma once

// Sub-assemblies (PLAN.md 6.8): an assembly file used as a component of another assembly. It is
// rigid there: to the assembly above, it is one part made of everything in it.

#include "assembly/AssemblyModel.h"

#include <QString>

#include <vector>

namespace bl::assembly {

bool isAssemblyFile(const QString& path); // by its extension

// The built assembly `model` as one part: every component's bodies where it puts them, their face
// names made unique by the component, so that mates and colours keep finding their faces. `shown`:
// where the exploded view shown moves them (a drawing of it), not where their placements are.
doc::PartModel asPart(const AssemblyModel& model, bool shown = false);

// The part each body of asPart(`model`) comes from, through assemblies inside it: "arm<1>/bolt<2>".
struct BodyOwner {
    QString id, name;
};
std::vector<BodyOwner> bodyOwners(const AssemblyModel& model);

} // namespace bl::assembly
