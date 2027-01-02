#pragma once

// A wiring project without a fault, of any size, and the mistakes people make in one: for the check of wiring, its benchmark and
// its picture. Two boards and two are joined with a cable of ten wires, a supply and a switch are wired to each pair.

#include "electrical/WiringCheck.h"
#include "electrical/WiringDocument.h"

#include <QRandomGenerator>

#include <functional>

namespace bl::bench {

using electrical::Device;
using electrical::DevicePin;
using electrical::PinKind;
using electrical::Project;
using electrical::Wire;
using electrical::WiringFault;

inline const QStringList& cableSignals() { // of the plug on the first board; on the second TX and RX are the other way round
    static const QStringList names{"5V", "GND", "SDA", "SCL", "TX", "RX", "3V3", "INT", "EN", "RESET"};
    return names;
}

// `pairs` of boards: 14 wires with each.
inline Project rightProject(int pairs = 1) {
    Project p;
    auto& harness = p.harnesses.emplaceBack();
    harness.name = QStringLiteral("Main");
    const auto device = [&](const QString& tag, const QList<DevicePin>& pins) -> const Device& {
        p.devices.append(Device{.tag = tag, .pins = pins});
        return p.devices.constLast();
    };
    const auto wire = [&](const Device& a, int from, const Device& b, int to) {
        p.wires.append(Wire{.number = QStringLiteral("W%1").arg(p.wires.size() + 1), .from = a.pins.at(from).id, .to = b.pins.at(to).id, .size = electrical::WireSize{.value = 0.25}});
        harness.wires << p.wires.last().id;
    };
    p.devices.reserve(4 * pairs); // they are pointed at
    for (int i = 0; i < pairs; ++i) {
        QList<DevicePin> one, other;
        for (int k = 0; k < cableSignals().size(); ++k) {
            const QString number = QStringLiteral("J1.%1").arg(k + 1), &name = cableSignals().at(k);
            one << DevicePin{.number = number, .signal = name, .source = number};
            other << DevicePin{.number = number, .signal = name == "TX" ? "RX" : name == "RX" ? "TX" : name, .source = number};
        }
        for (QList<DevicePin>* pins : {&one, &other}) {
            *pins << DevicePin{.number = "J2.1", .signal = "+24V", .source = "J2.1"} << DevicePin{.number = "J2.2", .signal = "GND", .source = "J2.2"}
                  << DevicePin{.number = "J2.3", .signal = "INPUT", .source = "J2.3"};
        }
        const Device& a = device(QStringLiteral("A%1").arg(2 * i + 1), one);
        const Device& b = device(QStringLiteral("A%1").arg(2 * i + 2), other);
        const Device& supply = device(QStringLiteral("G%1").arg(i + 1), {DevicePin{.number = "+", .name = "+24V", .kind = PinKind::PowerOutput}, DevicePin{.number = "-", .name = "0V", .kind = PinKind::Ground}});
        const Device& sensor = device(QStringLiteral("B%1").arg(i + 1), {DevicePin{.number = "1", .name = "OUT", .kind = PinKind::OpenCollector}, DevicePin{.number = "2", .name = "NC", .kind = PinKind::NotConnected}});
        for (int k = 0; k < cableSignals().size(); ++k) {
            wire(a, k, b, k);
        }
        wire(supply, 0, a, 10), wire(supply, 1, a, 11);
        wire(sensor, 0, a, 12), wire(sensor, 0, b, 12);
    }
    return p;
}

// Something wrong in such a project, and what the check has to say of it. `make` returns the wire, pin or device it is about.
struct WiringMistake {
    WiringFault fault;
    const char* what;
    std::function<QUuid(Project&, QRandomGenerator&)> make;
};

inline std::vector<WiringMistake> wiringMistakes() {
    // The devices of a pair, and wire `k` of its cable.
    const auto pairOf = [](const Project& p, QRandomGenerator& r) { return r.bounded(static_cast<int>(p.devices.size() / 4)); };
    const auto cable = [](Project& p, int pair, int k) -> Wire& { return p.wires[14 * pair + k]; };
    const auto board = [](Project& p, int pair, int which) -> Device& { return p.devices[4 * pair + which]; };
    std::vector<WiringMistake> all;
    all.push_back({WiringFault::SupplyToGround, "supply and ground changed on one side", [=](Project& p, QRandomGenerator& r) {
        const int pair = pairOf(p, r);
        std::swap(cable(p, pair, 0).to, cable(p, pair, 1).to);
        return cable(p, pair, r.bounded(2)).id;
    }});
    all.push_back({WiringFault::SuppliesMeet, "5 V on 3.3 V", [=](Project& p, QRandomGenerator& r) {
        const int pair = pairOf(p, r);
        std::swap(cable(p, pair, 0).to, cable(p, pair, 6).to);
        return cable(p, pair, r.bounded(2) * 6).id;
    }});
    all.push_back({WiringFault::SuppliesMeet, "two that give power", [=](Project& p, QRandomGenerator& r) {
        Device& b = board(p, pairOf(p, r), 1);
        b.pins[10].kind = PinKind::PowerOutput;
        const Device& supply = *(&b + 1);
        p.wires.append(Wire{.number = "X1", .from = supply.pins[0].id, .to = b.pins[10].id});
        p.harnesses.front().wires << p.wires.last().id;
        return p.wires.last().id;
    }});
    all.push_back({WiringFault::PinsClash, "two outputs", [=](Project& p, QRandomGenerator& r) {
        const int pair = pairOf(p, r), k = 2 + r.bounded(2);
        board(p, pair, 0).pins[k].kind = board(p, pair, 1).pins[k].kind = PinKind::Output;
        return cable(p, pair, k).id;
    }});
    all.push_back({WiringFault::PlugTurned, "a plug counted from the other end", [=](Project& p, QRandomGenerator& r) {
        const int pair = pairOf(p, r);
        for (int k = 0; k < 5; ++k) {
            std::swap(cable(p, pair, k).to, cable(p, pair, 9 - k).to);
        }
        return cable(p, pair, r.bounded(10)).id;
    }});
    all.push_back({WiringFault::NamesCrossed, "SDA and SCL", [=](Project& p, QRandomGenerator& r) {
        const int pair = pairOf(p, r);
        std::swap(cable(p, pair, 2).to, cable(p, pair, 3).to);
        return cable(p, pair, 2 + r.bounded(2)).id;
    }});
    all.push_back({WiringFault::SameDirection, "TX to TX", [=](Project& p, QRandomGenerator& r) {
        const int pair = pairOf(p, r);
        std::swap(cable(p, pair, 4).to, cable(p, pair, 5).to);
        return cable(p, pair, 4 + r.bounded(2)).id;
    }});
    all.push_back({WiringFault::PinOpen, "an input without a wire", [=](Project& p, QRandomGenerator& r) {
        Device& a = board(p, pairOf(p, r), r.bounded(2));
        a.pins.append(DevicePin{.number = "J9.1", .name = "START", .kind = PinKind::Input});
        return a.pins.last().id;
    }});
    all.push_back({WiringFault::PinOpen, "signals without a ground", [=](Project& p, QRandomGenerator& r) {
        Device d{.tag = "Z9", .pins = {DevicePin{.number = "1", .name = "DATA"}, DevicePin{.number = "2", .name = "GND"}}};
        p.wires.append(Wire{.number = "X2", .from = d.pins[0].id, .to = board(p, pairOf(p, r), 0).pins[12].id});
        p.harnesses.front().wires << p.wires.last().id;
        p.devices << d;
        return d.pins[1].id;
    }});
    all.push_back({WiringFault::PinOpen, "a device without a wire", [](Project& p, QRandomGenerator&) {
        p.devices << Device{.tag = "Z8", .pins = {DevicePin{.number = "1"}}};
        return p.devices.last().id;
    }});
    all.push_back({WiringFault::PinInUse, "a wire on a pin that must stay open", [=](Project& p, QRandomGenerator& r) {
        const int pair = pairOf(p, r);
        cable(p, pair, 12).from = board(p, pair, 3).pins[1].id;
        return cable(p, pair, 12).id;
    }});
    all.push_back({WiringFault::WireOpen, "one end", [](Project& p, QRandomGenerator& r) {
        Wire& w = p.wires[r.bounded(static_cast<int>(p.wires.size()))];
        (r.bounded(2) ? w.from : w.to) = {};
        return w.id;
    }});
    all.push_back({WiringFault::WireOpen, "back to where it began", [](Project& p, QRandomGenerator& r) {
        Wire& w = p.wires[r.bounded(static_cast<int>(p.wires.size()))];
        w.to = w.from;
        return w.id;
    }});
    all.push_back({WiringFault::PinFull, "two in one pin of a plug", [=](Project& p, QRandomGenerator& r) {
        const int pair = pairOf(p, r);
        p.wires.append(Wire{.number = "X3", .from = board(p, pair, 0).pins[7].id, .to = board(p, pair, 1).pins[7].id});
        p.harnesses.front().wires << p.wires.last().id;
        return p.wires.last().id;
    }});
    all.push_back({WiringFault::Alike, "W1 and W01", [](Project& p, QRandomGenerator& r) {
        Wire& w = p.wires[r.bounded(static_cast<int>(p.wires.size()))];
        const Wire& other = p.wires.at(w.id == p.wires.front().id ? 1 : 0);
        w.number = QStringLiteral("w-0") + other.number.mid(1);
        return w.id;
    }});
    all.push_back({WiringFault::Alike, "two devices of nearly one name", [=](Project& p, QRandomGenerator& r) {
        Device& d = board(p, pairOf(p, r), 2);
        d.tag = QStringLiteral("B 1");
        return d.id;
    }});
    all.push_back({WiringFault::NoHarness, "left out", [](Project& p, QRandomGenerator& r) {
        auto& wires = p.harnesses.front().wires;
        return wires.takeAt(r.bounded(static_cast<int>(wires.size())));
    }});
    return all;
}

inline bool speaksOf(const Project& p, const electrical::WiringFinding& f, const QUuid& id) {
    return f.item == id || f.wires.contains(id) || f.pins.contains(id) || f.key.contains(id.toString(QUuid::WithoutBraces)) || std::ranges::any_of(p.devices, [&](const Device& d) {
        return d.id == id && std::ranges::any_of(d.pins, [&](const DevicePin& pin) { return f.pins.contains(pin.id); });
    });
}

} // namespace bl::bench
