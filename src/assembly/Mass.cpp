#include "assembly/Mass.h"

#include "kernel/ShapeInfo.h"

#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

#include <map>

namespace bl::assembly {

MassSummary massOf(const Component& component) {
    if (component.assembly) {
        return massOf(*component.assembly);
    }
    MassSummary out;
    out.components = 1;
    if (!component.part) {
        return out;
    }
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    for (const doc::Body& b : component.part->bodies) {
        if (b.visible && !b.shape.IsNull()) {
            builder.Add(all, b.shape);
        }
    }
    const doc::Material& material = component.part->material;
    const kernel::MassProperties p = kernel::massProperties(all, material.isSet() ? material.density : 0.0);
    out.mass = p.mass;
    out.volume = p.volume;
    out.area = p.area;
    out.centreOfMass = out.centreOfVolume = p.centre; // the same: one material throughout
    if (!material.isSet()) {
        out.weightless << component.name;
    }
    return out;
}

MassSummary massOf(const AssemblyModel& model) {
    MassSummary out;
    std::map<const doc::PartModel*, MassSummary> parts; // each part worked out once
    gp_XYZ massMoment, volumeMoment;
    for (const Component& c : model.components) {
        if (!c.part || c.suppressed || c.hidden) {
            continue;
        }
        const auto [known, fresh] = parts.try_emplace(c.part.get());
        if (fresh) {
            known->second = massOf(c);
        }
        const MassSummary& p = known->second;
        ++out.components;
        out.mass += p.mass;
        out.volume += p.volume;
        out.area += p.area;
        massMoment += p.centreOfMass.Transformed(c.placement.trsf()).XYZ() * p.mass;
        volumeMoment += p.centreOfVolume.Transformed(c.placement.trsf()).XYZ() * p.volume;
        if (!p.weightless.isEmpty()) {
            out.weightless << c.name;
        }
    }
    if (out.mass > 0.0) {
        out.centreOfMass = gp_Pnt(massMoment / out.mass);
    }
    if (out.volume > 0.0) {
        out.centreOfVolume = gp_Pnt(volumeMoment / out.volume);
    }
    return out;
}

} // namespace bl::assembly
