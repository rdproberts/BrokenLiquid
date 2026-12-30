#pragma once

#include "assembly/AssemblyDocument.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "electrical/Harness.h"

#include <QTemporaryDir>

namespace bl::bench {
struct HarnessFixture {
    QTemporaryDir folder;
    assembly::PartCache cache;
    std::unique_ptr<assembly::AssemblyDocument> assembly;
    std::unique_ptr<electrical::WiringDocument> wiring;

    explicit HarnessFixture(int count = 200) {
        assembly::AssemblyModel model;
        electrical::Project p;
        p.assembly.id = model.fileId;
        for (int end = 0; end < 2; ++end) {
            doc::PartModel part;
            auto& f = part.features.emplace_back();
            f.type = doc::FeatureType::Connection;
            f.name = QStringLiteral("Contact");
            f.connection.out.along = {end ? -1. : 1., 0, 0};
            doc::rebuild(part);
            auto& c = model.components.emplace_back();
            c.name = end ? "J2" : "J1";
            c.fixed = true;
            c.file = folder.filePath(c.name + ".blpart");
            c.fileId = part.fileId;
            c.placement.position.SetX(end ? 160. : 0.);
            if (!doc::savePart(part, c.file))
                throw std::runtime_error("Cannot save test plug.");
            auto& d = p.devices.emplaceBack();
            d.tag = c.name;
            d.component = {c.id};
            d.pins.emplaceBack().number = "1";
        }
        for (int i = 0; i < count; ++i) {
            auto& wire = p.wires.emplaceBack();
            wire.number = QStringLiteral("W%1").arg(i + 1);
            wire.from = p.devices.first().pins.first().id;
            wire.to = p.devices.last().pins.first().id;
            wire.colour = electrical::WireColour{electrical::Colour::Red};
        }
        assembly = std::make_unique<bl::assembly::AssemblyDocument>("Fixture", model, cache);
        wiring = std::make_unique<electrical::WiringDocument>("Table", p);
    }

    void make(const QString& name, int first, int last) {
        QStringList numbers;
        for (int i = first; i <= last; ++i)
            numbers << QStringLiteral("W%1").arg(i);
        electrical::makeHarness(*wiring, *assembly, name, numbers, folder.filePath(name + ".blpart"), 1.);
    }
    electrical::HarnessView view() const {
        return electrical::harnessView(wiring->project(), assembly->model());
    }
    size_t highlight(const electrical::HarnessView& scene) const {
        size_t hits = 0;
        for (const auto& wire : wiring->project().wires)
            hits += scene.highlight({wire.id}).size();
        return hits;
    }
};
} // namespace bl::bench
