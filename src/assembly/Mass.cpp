#include "assembly/Mass.h"

#include "kernel/ShapeInfo.h"

#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

#include <map>

namespace bl::assembly {

gp_Mat tensorOf(const kernel::MassProperties& p) {
    gp_Mat t;
    for (int r = 0; r < 3; ++r) {
        for (int c = 0; c < 3; ++c) {
            t.SetValue(r + 1, c + 1, p.inertia[r][c]);
        }
    }
    return t;
}

gp_Mat inertiaOf(const std::vector<Weight>& weights, const gp_Pnt& centre) {
    gp_Mat sum;
    for (const Weight& w : weights) {
        const gp_XYZ d = w.centre.XYZ() - centre.XYZ();
        gp_Mat shift(d.X() * d.X(), d.X() * d.Y(), d.X() * d.Z(), d.Y() * d.X(), d.Y() * d.Y(), d.Y() * d.Z(), d.Z() * d.X(),
                     d.Z() * d.Y(), d.Z() * d.Z());
        gp_Mat all;
        all.SetIdentity();
        all.Multiply(d.SquareModulus());
        sum += w.inertia + (all - shift) * w.mass;
    }
    return sum;
}

MassSummary massOf(const Component& component, bool stock) {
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
        if (!stock) {
            const auto* maker = component.part->feature(b.feature);
            if (maker && maker->routed) continue;
        }
        if (b.visible && !b.shape.IsNull() && (stock || !b.stock)) {
            builder.Add(all, b.shape);
        }
    }
    const doc::Material& material = component.part->material;
    const kernel::MassProperties p = kernel::massProperties(all, material.isSet() ? material.density : 0.0);
    out.mass = p.mass;
    out.volume = p.volume;
    out.area = p.area;
    out.centreOfMass = out.centreOfVolume = p.centre; // the same: one material throughout
    out.inertia = tensorOf(p);
    if (!material.isSet()) {
        out.weightless << component.name;
    }
    return out;
}

MassSummary massOf(const AssemblyModel& model) {
    MassSummary out;
    std::map<const doc::PartModel*, MassSummary> parts; // each part worked out once
    gp_XYZ massMoment, volumeMoment;
    std::vector<Weight> weights;
    for (const Component& c : model.components) {
        if (!c.part || c.suppressed) {
            continue;
        }
        const auto [known, fresh] = parts.try_emplace(c.part.get());
        if (fresh) {
            known->second = massOf(c);
        }
        const MassSummary& p = known->second;
        ++out.components;
        out.hidden += c.hidden ? 1 : 0;
        const gp_Mat turn = c.placement.trsf().VectorialPart();
        weights.push_back({p.mass, p.centreOfMass.Transformed(c.placement.trsf()), turn * p.inertia * turn.Transposed()});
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
        out.inertia = inertiaOf(weights, out.centreOfMass);
    }
    if (out.volume > 0.0) {
        out.centreOfVolume = gp_Pnt(volumeMoment / out.volume);
    }
    return out;
}

} // namespace bl::assembly
