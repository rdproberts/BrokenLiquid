#pragma once

// Mass properties of assemblies (PLAN.md 6.9): the parts' own, where the components put them.

#include "assembly/AssemblyModel.h"
#include "kernel/ShapeInfo.h"

#include <gp_Mat.hxx>
#include <gp_Pnt.hxx>

#include <QStringList>

namespace bl::assembly {

// One body's share of the inertia of several.
struct Weight {
    double mass = 0.0; // g
    gp_Pnt centre;
    gp_Mat inertia;    // about its centre, g·mm²; the products are negated, so that it turns as a tensor
};
gp_Mat tensorOf(const kernel::MassProperties& properties);
// Of all of them about `centre`.
gp_Mat inertiaOf(const std::vector<Weight>& weights, const gp_Pnt& centre);

struct MassSummary {
    int components = 0;  // counted at the top level
    int hidden = 0;      // of them, hidden ones: they count, as in the parts list
    double mass = 0.0;   // g; parts without a material weigh nothing
    double volume = 0.0; // mm³
    double area = 0.0;   // mm²
    gp_Pnt centreOfMass; // only of what has a material
    gp_Pnt centreOfVolume;
    gp_Mat inertia; // about centreOfMass, g·mm²
    QStringList weightless; // the components that are, or have, a part without a material

    bool weighed() const { return weightless.isEmpty() && mass > 0.0; } // centreOfMass is everything's
};

// One component's part, in its own coordinates; for a sub-assembly, everything in it. A part's hidden bodies
// are left out: they are tools and leftovers. Hidden components are parts that are only not looked at.
// Without `stock`, members cut from stock are left out as well.
MassSummary massOf(const Component& component, bool stock = true);
// The assembly. Suppressed components are left out.
MassSummary massOf(const AssemblyModel& model);

} // namespace bl::assembly
