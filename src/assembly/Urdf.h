#pragma once

// Assemblies for robot simulators (PLAN.md 12.1): a URDF file with a link for each visible component
// and a joint for each pair the mates join, and the links' meshes beside it.

#include "assembly/AssemblyModel.h"
#include "kernel/Export.h"

#include <QString>
#include <QStringList>

namespace bl::assembly {

struct UrdfResult {
    bool ok = false;
    QString error;
    int links = 0;  // the components, and base_link
    int joints = 0; // of which moving: revolute, prismatic, planar or floating
    int moving = 0;
    QStringList notes; // what the file could not say as the assembly has it
};

// Writes `path` (.urdf) and, in the folder "<its name>_meshes" beside it, an STL of each part.
// The tree starts at "base_link", the assembly itself: fixed components are fixed to it, and from
// there each component hangs from the first one its mates join it to. Between two components the
// joint is what their mates leave free when the parent holds still: nothing (fixed), a turn about
// a concentric axis (continuous), a slide (prismatic), sliding on a plane (planar) or anything
// (floating, for components no mate holds). Mates that would close a loop are left out, as a
// tree cannot have them. Lengths in metres, masses in kilograms from the parts' materials (1 g/cm³
// where a part has none). The model must be rebuilt.
UrdfResult exportUrdf(const AssemblyModel& model, const QString& name, const QString& path,
                      kernel::MeshQuality quality = kernel::MeshQuality::Normal);

} // namespace bl::assembly
