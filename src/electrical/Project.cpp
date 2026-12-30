#include "electrical/Project.h"

#include <QSet>

#include <algorithm>
#include <limits>
#include <stdexcept>

namespace bl::electrical {
namespace {

void require(bool ok, const char* why) {
    if (!ok) throw std::runtime_error(why);
}

template <typename T>
T& item(QList<T>& items, const QUuid& id) {
    const auto found = std::ranges::find(items, id, &T::id);
    require(found != items.end(), "The item to change is missing from the wiring project.");
    return *found;
}

QString key(const QString& text) { return text.trimmed().toCaseFolded(); }

void unique(QSet<QString>& seen, const QString& name, const char* reason) {
    const auto k = key(name);
    require(!k.isEmpty() && !seen.contains(k), reason);
    seen.insert(k);
}

void remember(QMap<QString, int>& counters, const QString& name) {
    const QString value = key(name);
    auto i = value.size();
    while (i > 0 && value[i - 1].isDigit()) --i;
    // A prefix can itself end in digits. J123 counts towards both J and J1.
    for (; i < value.size(); ++i) {
        bool ok;
        const int n = QStringView(value).mid(i).toInt(&ok);
        if (!ok) continue;
        auto& count = counters[value.left(i).trimmed()];
        count = std::max(count, n);
    }
}

QString next(const QMap<QString, int>& counters, const QString& prefix) {
    const int n = counters.value(key(prefix));
    require(n != std::numeric_limits<int>::max(), "No numbers left for this prefix. Choose a new one.");
    return prefix.trimmed() + QString::number(n + 1);
}

void link(const FileLink& file) {
    require(!file.id.isNull() || file.path.isEmpty(), "A linked file has no id.");
}

void unlocked(const Wire& wire) {
    require(!wire.locked, "Unlock the wire before changing its connections.");
}

void checkCounters(const QMap<QString, int>& counters) {
    for (auto it = counters.cbegin(); it != counters.cend(); ++it) {
        require(it.key() == key(it.key()) && it.value() >= 0, "Invalid tag or wire number counter.");
    }
}

} // namespace

void checkProject(const Project& p) {
    QSet<QUuid> ids, locations, ends, wires, inCable, inHarness, named;
    QSet<QString> tags, numbers, places, harnesses, symbols, wireTypes, cableTypes;
    const auto claim = [&](const QUuid& id) {
        require(!id.isNull(), "An item in the wiring project has no id.");
        require(!ids.contains(id), "The same id occurs twice in the wiring project.");
        ids.insert(id);
    };
    const auto tag = [&](const QString& name) { unique(tags, name, "Give each device, splice and cable a unique tag."); };
    const auto location = [&](const QUuid& id) {
        require(id.isNull() || locations.contains(id), "A location is missing from the project.");
    };
    claim(p.id);
    link(p.assembly);
    checkCounters(p.tagCounters);
    checkCounters(p.numberCounters);
    for (const auto& symbol : p.symbols) {
        unique(symbols, symbol.name, "Give each symbol a unique name.");
        require(faultsOf(symbol).empty(), "Check the symbol copied into the project.");
    }
    for (const auto& type : p.types.wires) {
        unique(wireTypes, type.name, "Give each wire type a unique name.");
        require(faultsOf(type).empty(), "Check the wire type copied into the project.");
    }
    for (const auto& type : p.types.cables) {
        unique(cableTypes, type.name, "Give each cable type a unique name.");
        require(faultsOf(type).empty(), "Check the cable type copied into the project.");
    }
    for (const auto& l : p.locations) {
        claim(l.id);
        unique(places, l.name, "Give each location a unique name.");
        locations.insert(l.id);
    }
    for (const auto& device : p.devices) {
        claim(device.id);
        tag(device.tag);
        location(device.location);
        link(device.board);
        require(device.symbol.isEmpty() || std::ranges::find(p.symbols, device.symbol, &Symbol::name) != p.symbols.end(),
                "A device refers to a missing symbol.");
        for (const auto& id : device.component) require(!id.isNull(), "A component in the assembly path has no id.");
        QSet<QString> pins;
        for (const auto& pin : device.pins) {
            claim(pin.id);
            unique(pins, pin.number, "Give each pin on a device a unique number.");
            require(int(pin.kind) >= 0 && int(pin.kind) < kPinKinds, "Unknown pin kind.");
            ends.insert(pin.id);
        }
    }
    for (const auto& splice : p.splices) {
        claim(splice.id);
        tag(splice.tag);
        location(splice.location);
        ends.insert(splice.id);
    }
    for (const auto& wire : p.wires) {
        claim(wire.id);
        wires.insert(wire.id);
        unique(numbers, wire.number, "Give each wire a unique number.");
        for (const auto& end : {wire.from, wire.to}) {
            require(end.isNull() || ends.contains(end), "A wire refers to a missing pin or splice.");
        }
        require(wire.type.isEmpty() || p.types.wire(wire.type), "A wire refers to a missing wire type.");
        if (wire.size) {
            WireType type;
            type.name = wire.number;
            type.size = *wire.size;
            require(wire.type.isEmpty() && faultsOf(type).isEmpty(), "Check the wire size or use its type's size.");
        }
    }
    for (const auto& cable : p.cables) {
        claim(cable.id);
        tag(cable.tag);
        if (!cable.type.isEmpty()) {
            const auto* type = p.types.cable(cable.type);
            require(type, "A cable refers to a missing cable type.");
            require(type->cores.size() == cable.cores.size(), "The cable has the wrong number of cores for its type.");
        }
        for (const auto& core : cable.cores) {
            require(wires.contains(core), "A cable refers to a missing wire.");
            require(!inCable.contains(core), "One wire is used for two cable cores.");
            inCable.insert(core);
        }
    }
    for (const auto& h : p.harnesses) {
        claim(h.id);
        unique(harnesses, h.name, "Give each harness a unique name.");
        link(h.part);
        for (const auto& id : h.wires) {
            require(wires.contains(id), "A harness refers to a missing wire.");
            require(!inHarness.contains(id), "A wire is listed twice in one or more harnesses.");
            inHarness.insert(id);
        }
    }
    for (const auto& label : p.labels) {
        require(ends.contains(label.anchor) || wires.contains(label.anchor), "A signal name has lost its pin, splice or wire.");
        require(!named.contains(label.anchor) && !label.name.trimmed().isEmpty(), "Give an anchor one non-empty signal name.");
        named.insert(label.anchor);
    }
}

const Signal* Connections::of(const QUuid& id) const {
    const auto it = group.constFind(id);
    return it == group.cend() ? nullptr : &groups.at(it.value());
}

Connections signalsOf(const Project& p) {
    // Rebuild from the current ends, including isolated pins. Disconnecting
    // a wire can divide a large group anywhere along its length.
    Connections out;
    QList<int> parent;
    const auto put = [&](const QUuid& id) {
        require(!id.isNull() && !out.group.contains(id), "Missing or duplicate connection id.");
        const auto index = int(parent.size());
        out.group.insert(id, index);
        parent.push_back(index);
        return index;
    };
    const auto root = [&](int i) {
        require(i >= 0, "A wire refers to a missing pin or splice.");
        while (i != parent[i]) {
            parent[i] = parent[parent[i]];
            i = parent[i];
        }
        return i;
    };
    for (const auto& device : p.devices) {
        for (const auto& pin : device.pins) put(pin.id);
    }
    for (const auto& splice : p.splices) put(splice.id);
    const auto terminals = parent.size();
    for (const auto& wire : p.wires) {
        const int i = put(wire.id);
        for (const auto& end : {wire.from, wire.to}) {
            if (end.isNull()) continue;
            const auto index = out.group.value(end, -1);
            require(index >= 0 && index < terminals, "A wire refers to a missing pin or splice.");
            parent[root(index)] = i;
        }
    }
    QList<int> groupFor(parent.size(), -1);
    const auto join = [&](const QUuid& id) -> Signal& {
        int& i = out.group[id];
        int& group = groupFor[root(i)];
        if (group < 0) {
            group = int(out.groups.size());
            out.groups.emplaceBack().id = id;
        }
        i = group;
        return out.groups[group];
    };
    for (const auto& w : p.wires) join(w.id).wires.append(w.id);
    for (const auto& d : p.devices) {
        for (const auto& pin : d.pins) join(pin.id).pins.append(pin.id);
    }
    for (const auto& s : p.splices) join(s.id).splices.append(s.id);

    const auto offer = [&](const QUuid& anchor, const QString& name) {
        if (name.isEmpty()) return;
        const int i = out.group.value(anchor, -1);
        require(i >= 0, "A signal name has lost its anchor.");
        if (out.groups[i].name.isEmpty()) out.groups[i].name = name;
    };
    for (const auto& l : p.labels) offer(l.anchor, l.name);
    for (const auto& d : p.devices) {
        for (const auto& pin : d.pins) offer(pin.id, pin.signal);
    }
    for (const auto& d : p.devices) {
        for (const auto& pin : d.pins) offer(pin.id, pin.name);
    }
    for (const auto& w : p.wires) offer(w.id, w.number);
    for (const auto& d : p.devices) {
        for (const auto& pin : d.pins) offer(pin.id, d.tag + "." + pin.number);
    }
    for (const auto& s : p.splices) offer(s.id, s.tag);
    return out;
}

QString nextTag(const Project& p, const QString& prefix) {
    auto counters = p.tagCounters;
    for (const auto& d : p.devices) remember(counters, d.tag);
    for (const auto& c : p.cables) remember(counters, c.tag);
    for (const auto& s : p.splices) remember(counters, s.tag);
    return next(counters, prefix);
}

QString nextNumber(const Project& p, const QString& prefix) {
    auto counters = p.numberCounters;
    for (const auto& w : p.wires) remember(counters, w.number);
    return next(counters, prefix);
}

Project addDevice(Project p, Device d) {
    if (d.tag.isEmpty()) d.tag = nextTag(p, "D");
    remember(p.tagCounters, d.tag);
    p.devices.append(std::move(d));
    checkProject(p);
    return p;
}

Project addWire(Project p, Wire w) {
    if (w.number.isEmpty()) w.number = nextNumber(p);
    remember(p.numberCounters, w.number);
    p.wires.append(std::move(w));
    checkProject(p);
    return p;
}

Project renameDevice(Project p, const QUuid& id, const QString& tag) {
    auto& d = item(p.devices, id);
    remember(p.tagCounters, d.tag);
    d.tag = tag.trimmed();
    remember(p.tagCounters, d.tag);
    checkProject(p);
    return p;
}

Project moveEnd(Project p, const QUuid& wire, WireEnd end, const QUuid& terminal) {
    auto& w = item(p.wires, wire);
    unlocked(w);
    (end == WireEnd::From ? w.from : w.to) = terminal;
    checkProject(p);
    return p;
}

Project splitWire(Project p, const QUuid& id, Splice splice) {
    if (splice.tag.isEmpty()) splice.tag = nextTag(p, "S");
    remember(p.tagCounters, splice.tag);
    auto& first = item(p.wires, id);
    unlocked(first);
    Wire second = first;
    second.id = QUuid::createUuid();
    second.core.clear();
    QString prefix = first.number.trimmed(); // W12 is followed by the next W
    while (!prefix.isEmpty() && prefix.back().isDigit()) prefix.chop(1);
    second.number = nextNumber(p, prefix);
    first.to = second.from = splice.id;
    p.splices.append(splice);
    for (auto& h : p.harnesses) {
        const auto index = h.wires.indexOf(id);
        if (index >= 0) h.wires.insert(index + 1, second.id);
    }
    return addWire(std::move(p), std::move(second));
}

AfterDeletion deleteDevice(Project p, const QUuid& id) {
    const auto& device = item(p.devices, id);
    remember(p.tagCounters, device.tag);
    QSet<QUuid> pins;
    for (const auto& pin : device.pins) pins.insert(pin.id);
    QList<QUuid> opened;
    for (auto& w : p.wires) {
        if (!pins.contains(w.from) && !pins.contains(w.to)) continue;
        unlocked(w);
        if (pins.contains(w.from)) w.from = {};
        if (pins.contains(w.to)) w.to = {};
        opened.append(w.id);
    }
    p.labels.removeIf([&](const SignalName& label) { return pins.contains(label.anchor); });
    p.devices.removeIf([&](const Device& d) { return d.id == id; });
    checkProject(p);
    return {std::move(p), std::move(opened)};
}

Project deleteWires(Project p, const QSet<QUuid>& ids) {
    for (const auto& w : p.wires) {
        if (!ids.contains(w.id)) continue;
        unlocked(w);
        remember(p.numberCounters, w.number);
    }
    const auto gone = [&](const QUuid& id) { return ids.contains(id); };
    for (auto& cable : p.cables) cable.cores.removeIf(gone);
    for (auto& harness : p.harnesses) harness.wires.removeIf(gone);
    p.labels.removeIf([&](const SignalName& label) { return ids.contains(label.anchor); });
    p.wires.removeIf([&](const Wire& w) { return ids.contains(w.id); });
    checkProject(p);
    return p;
}

Project nameSignal(Project p, const QUuid& anchor, const QString& name) {
    const QString value = name.trimmed();
    const auto it = std::ranges::find(p.labels, anchor, &SignalName::anchor);
    if (it != p.labels.end()) {
        if (value.isEmpty()) p.labels.erase(it);
        else it->name = value;
    } else if (!value.isEmpty()) {
        p.labels.append(SignalName{anchor, value});
    }
    checkProject(p);
    return p;
}

} // namespace bl::electrical
