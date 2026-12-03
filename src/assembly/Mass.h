#pragma once

// Mass properties of assemblies (PLAN.md 6.9): the parts' own, where the components put them.

#include "assembly/AssemblyModel.h"

#include <gp_Pnt.hxx>

#include <QStringList>

namespace bl::assembly {

struct MassSummary {
    int components = 0;  // counted at the top level
    double mass = 0.0;   // g; parts without a material weigh nothing
    double volume = 0.0; // mm³
    double area = 0.0;   // mm²
    gp_Pnt centreOfMass; // only of what has a material
    gp_Pnt centreOfVolume;
    QStringList weightless; // the components that are, or have, a part without a material

    bool weighed() const { return weightless.isEmpty() && mass > 0.0; } // centreOfMass is everything's
};

// One component's part, in its own coordinates; for a sub-assembly, everything visible in it.
MassSummary massOf(const Component& component);
// The assembly. Suppressed components are left out, and what is hidden.
MassSummary massOf(const AssemblyModel& model);

} // namespace bl::assembly
