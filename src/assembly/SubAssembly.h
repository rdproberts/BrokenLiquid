#pragma once

// Sub-assemblies (PLAN.md 6.8): an assembly file used as a component of another assembly. It is
// rigid there: to the assembly above, it is one part made of everything in it. A flexible one lets its
// parts move: the solver then has each of them, with the mates between them, and its placement places
// what is fixed in it. A flexible sub-assembly inside it is as its own file has it.

#include "assembly/AssemblyModel.h"

#include <QString>

#include <map>
#include <vector>

namespace bl::assembly {

bool isAssemblyFile(const QString& path); // by its extension

// The built assembly `model` as one part: every component's bodies where it puts them, their face
// names made unique by the component, so that mates and colours keep finding their faces. `shown`:
// where the exploded view shown moves them (a drawing of it), not where their placements are.
doc::PartModel asPart(const AssemblyModel& model, bool shown = false);

// The same occurrence key as the point or frame in asPart.
doc::DatumRef flatDatum(const MateRef& ref);

// The part each body of asPart(`model`) comes from, through assemblies inside it: "arm<1>/bolt<2>".
struct BodyOwner {
    QString id, name;
    int order = 0; // among the parts, in the tree's order
};
std::vector<BodyOwner> bodyOwners(const AssemblyModel& model);

// Whether `inner`, a component of the flexible sub-assembly `model`, moves on its own: not the fixed ones and
// the copies of patterns, nor, where nothing is fixed, the first.
bool floats(const AssemblyModel& model, const Component& inner);
// Makes the assembly and the part of a flexible component from `rigid`, with its parts where `inside` has them;
// both stay the same if they are so already.
void flex(Component& c);
// The component of a flexible `c` a mate's side is on (in `c.assembly`); null: the sub-assembly itself.
const Component* innerOf(const Component& c, const MateRef& ref);
// Whether both sides are on what moves as one: a component, or one part of a flexible sub-assembly.
bool onOnePart(const AssemblyModel& model, const MateRef& first, const MateRef& second);
// The component of a sub-assembly a face or edge of it belongs to; null: none.
QUuid innerIdOf(const MateRef& ref);
// Moves components of the sub-assembly `c` by these ways (the assembly's axes) in what is shown (Component::apart);
// none: back together.
void pullApart(Component& c, const std::map<QUuid, gp_Vec>& ways);
// The one with the material nearest to `at` (coordinates of `c`) that can move; null for none.
// `shown`: where the exploded view shown has them.
QUuid innerAt(const Component& c, const gp_Pnt& at, bool shown = false);

// The part a mate's side is looked up in and where that is: a flexible sub-assembly as its file has it, brought
// to where the component the side is on is now.
struct SidePlace {
    std::shared_ptr<const doc::PartModel> part; // null: the assembly's own planes
    gp_Trsf at;
};
SidePlace placeOf(const AssemblyModel& model, const MateRef& ref);

} // namespace bl::assembly
