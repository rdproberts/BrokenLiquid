#pragma once

#include "electrical/Project.h"
#include "electrical/WiringDiagram.h"

#include <algorithm>

namespace bl::bench {

// A hundred independent runs. Move the last wire of the first run to the
// second, joining the two runs and leaving one isolated pin.
inline electrical::Project wiringProject() {
    electrical::Project project;
    for (int row = 0; row < 100; ++row) {
        auto& device = project.devices.emplaceBack();
        device.tag = "J" + QString::number(row + 1);
        for (int pin = 0; pin <= 50; ++pin) {
            auto& terminal = device.pins.emplaceBack();
            terminal.number = QString::number(pin + 1);
            if (pin == 0) {
                terminal.signal = "Bus" + QString::number(row + 1);
            } else {
                auto& wire = project.wires.emplaceBack();
                wire.number = QString::number(project.wires.size());
                wire.from = device.pins[pin - 1].id;
                wire.to = terminal.id;
            }
        }
    }
    return project;
}

inline electrical::Connections joinRuns(const electrical::Project& project) {
    return electrical::signalsOf(electrical::moveEnd(project, project.wires[49].id, electrical::WireEnd::To,
                                                    project.devices[1].pins.front().id));
}

inline bool runsJoined(const electrical::Project& p, const electrical::Connections& result) {
    const auto* joined = result.of(p.wires[99].id);
    const auto* single = result.of(p.devices[0].pins.back().id);
    return result.groups.size() == 100 && joined && single && single->wires.empty() &&
           joined->wires.size() == 100 && joined->pins.size() == 101 && joined->name == "Bus1" &&
           joined == result.of(p.wires[0].id);
}

inline electrical::Project wiringRack(int pairs = 10, int pins = 20) {
    electrical::Project p;
    for (int i = 0; i < pairs; ++i) {
        electrical::Device a, b;
        a.tag = "J" + QString::number(2*i + 1);
        b.tag = "J" + QString::number(2*i + 2);
        for (int j = 1; j <= pins; ++j) {
            const auto number = QString::number(j);
            a.pins.append(electrical::DevicePin{.number=number, .name="Out"});
            b.pins.append(electrical::DevicePin{.number=number, .name="In"});
            auto& w = p.wires.emplaceBack();
            w.number = "W" + QString::number(p.wires.size());
            w.from = a.pins.last().id;
            w.to = b.pins.last().id;
            w.colour = j % 2 ? electrical::kGreenYellow : electrical::WireColour{electrical::Colour::White};
            w.size = electrical::WireSize{.value=0.75};
        }
        p.devices << a << b;
    }
    return p;
}

inline bool rackComplete(const electrical::WiringDiagram& diagram) {
    using electrical::DiagramKind;
    return diagram.pages.size() > 1 &&
           std::ranges::count(diagram.parts, DiagramKind::Wire, &electrical::DiagramPart::kind) == 200 &&
           std::ranges::count(diagram.parts, DiagramKind::Pin, &electrical::DiagramPart::kind) == 400;
}

} // namespace bl::bench
