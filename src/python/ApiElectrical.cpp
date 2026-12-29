#include "python/Api.h"

#include "assembly/AssemblyRebuild.h"
#include "electrical/WiringDocument.h"

#include <algorithm>

namespace bl::python {
namespace {
using namespace electrical;
using namespace py::literals;

struct PyElectrical : PyDocument {
    WiringDocument& wiring() const { return static_cast<WiringDocument&>(get()); }
    const Project& project() const { return wiring().project(); }

    void edit(const QString& label, const std::function<void(Project&)>& change) const {
        try {
            wiring().transact(label, [&](Project& p) {
                change(p);
                return true;
            });
        } catch (const std::runtime_error& e) {
            throw Error(e.what());
        }
    }
};

std::string key(const QUuid& id) {
    return id.isNull() ? std::string{} : u8(id.toString(QUuid::WithoutBraces));
}

QUuid uuid(const std::string& text) {
    const auto id = QUuid::fromString(q(text));
    if (id.isNull()) throw Error("Use an item id from this wiring project.");
    return id;
}

std::vector<std::string> keys(const QList<QUuid>& ids) {
    std::vector<std::string> result;
    for (const auto& id : ids) result.push_back(key(id));
    return result;
}

FileLink linkTo(const py::object& value) {
    if (value.is_none()) return {};
    const auto* d = py::isinstance<PyAssembly>(value) ? &value.cast<const PyAssembly&>().get() : nullptr;
    const auto file = d ? d->filePath() : pathOf(value);
    const auto id = file.endsWith(QLatin1String(".blasm"), Qt::CaseInsensitive) ? assembly::partFileId(file) : QUuid{};
    if (id.isNull() || (d && d->fileId() != id)) throw Error("Save the assembly as a .blasm file before linking it.");
    return {id, file};
}

void linkProject(const PyElectrical& d, const FileLink& link) {
    d.edit(QStringLiteral("Link Assembly"), [&](Project& p) { p.assembly = link; });
}

} // namespace

void defineElectrical(py::module_& m) {
    py::class_<PyElectrical, PyDocument> cls(m, "Electrical", "A wiring project. Lists are snapshots with stable string ids.");
    registerWrapper(kElectricalType, [](doc::DocumentBase* d) { return py::cast(PyElectrical{{d}}); });
    m.def("new_electrical", [](const py::object& assembly) {
        const auto link = linkTo(assembly);
        QString why;
        auto* d = host().create(kElectricalType, std::nullopt, &why);
        if (!d) fail(why);
        const PyElectrical result{{d}};
        if (!link.id.isNull()) linkProject(result, link);
        return result;
    }, "assembly"_a = py::none(), "A new wiring project, optionally linked to a saved assembly or its file path.");

    cls.def_property_readonly("assembly_path", [](const PyElectrical& d) { return u8(d.project().assembly.path); },
                              "The linked assembly path, empty for a standalone project.")
        .def_property_readonly("assembly_problem", [](const PyElectrical& d) { return u8(d.wiring().assemblyProblem()); },
                               "Why the assembly could not be found, empty if all is well.")
        .def("link_assembly", [](const PyElectrical& d, const py::object& assembly) { linkProject(d, linkTo(assembly)); },
             "assembly"_a, "Link a saved assembly or its path. Pass None to unlink.")
        .def_property_readonly("devices", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& item : d.project().devices) {
                rows.append(py::dict("id"_a=key(item.id), "tag"_a=u8(item.tag), "part_number"_a=u8(item.partNumber)));
            }
            return rows;
        }, "Devices as dictionaries of id, tag and part_number.")
        .def_property_readonly("pins", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& device : d.project().devices) {
                for (const auto& pin : device.pins) {
                    rows.append(py::dict("id"_a=key(pin.id), "device"_a=key(device.id), "number"_a=u8(pin.number),
                                         "name"_a=u8(pin.name), "kind"_a=keyOf(pin.kind)));
                }
            }
            return rows;
        }, "Pins as dictionaries of id, device id, number, name and kind.")
        .def_property_readonly("wires", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& w : d.project().wires) {
                rows.append(py::dict("id"_a=key(w.id), "number"_a=u8(w.number), "from"_a=key(w.from),
                                     "to"_a=key(w.to), "type"_a=u8(w.type), "note"_a=u8(w.note)));
            }
            return rows;
        }, "Wires with number, from and to terminal ids (empty for an open end), type and note.")
        .def_property_readonly("splices", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& s : d.project().splices) rows.append(py::dict("id"_a=key(s.id), "tag"_a=u8(s.tag)));
            return rows;
        }, "Splices as dictionaries of id and tag.")
        .def_property_readonly("cables", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& c : d.project().cables) {
                rows.append(py::dict("id"_a=key(c.id), "tag"_a=u8(c.tag), "type"_a=u8(c.type), "cores"_a=keys(c.cores)));
            }
            return rows;
        }, "Cables with tag, type and the ids of their wires in core order.")
        .def_property_readonly("harnesses", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& h : d.project().harnesses) {
                rows.append(py::dict("id"_a=key(h.id), "name"_a=u8(h.name), "wires"_a=keys(h.wires)));
            }
            return rows;
        }, "Harnesses with name and the ids of their wires.")
        .def_property_readonly("signals", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& s : d.wiring().connections().groups) {
                rows.append(py::dict("id"_a=key(s.id), "name"_a=u8(s.name), "pins"_a=keys(s.pins),
                                     "wires"_a=keys(s.wires), "splices"_a=keys(s.splices)));
            }
            return rows;
        }, "Connected groups with name and lists of pin, wire and splice ids, worked out from the wiring.")
        .def("add_device", [](const PyElectrical& d, const std::string& tag, const std::string& part) {
            Device device;
            device.tag = q(tag);
            device.partNumber = q(part);
            d.edit(QStringLiteral("Add Device"), [&](Project& p) { p = addDevice(std::move(p), device); });
            return key(device.id);
        }, "tag"_a="", "part_number"_a="", "Add a device and return its id. An empty tag takes the next free D number.")
        .def("add_pin", [](const PyElectrical& d, const std::string& device, const std::string& number,
                           const std::string& name, const std::string& kind) {
            DevicePin pin;
            pin.number = q(number);
            pin.name = q(name);
            const auto k = pinKind(kind);
            if (!k) throw Error("Unknown pin kind. Use a kind such as 'passive', 'input' or 'ground'.");
            pin.kind = *k;
            d.edit(QStringLiteral("Add Pin"), [&](Project& p) {
                const auto it = std::ranges::find(p.devices, uuid(device), &Device::id);
                if (it == p.devices.end()) throw Error("That device is not in this project.");
                it->pins.append(pin);
            });
            return key(pin.id);
        }, "device"_a, "number"_a, "name"_a="", "kind"_a="unspecified", "Add a pin to a device by id and return the pin id.")
        .def("add_wire", [](const PyElectrical& d, const std::string& start, const std::string& end,
                            const std::string& number, const std::string& note) {
            Wire w;
            if (!start.empty()) w.from = uuid(start);
            if (!end.empty()) w.to = uuid(end);
            w.number = q(number);
            w.note = q(note);
            d.edit(QStringLiteral("Add Wire"), [&](Project& p) { p = addWire(std::move(p), w); });
            return key(w.id);
        }, "start"_a, "end"_a, "number"_a="", "note"_a="",
           "Join two pin or splice ids and return the wire id. An empty string leaves that end open.")
        .def("name_signal", [](const PyElectrical& d, const std::string& anchor, const std::string& name) {
            d.edit(QStringLiteral("Name Signal"), [&](Project& p) { p = nameSignal(std::move(p), uuid(anchor), q(name)); });
        }, "anchor"_a, "name"_a, "Name a signal at a pin or splice id. An empty name clears the label.")
        .def("add_splice", [](const PyElectrical& d, const std::string& tag) {
            Splice s;
            s.tag = q(tag);
            d.edit(QStringLiteral("Add Splice"), [&](Project& p) { p.splices.append(s); });
            return key(s.id);
        }, "tag"_a, "Add a splice and return its terminal id.")
        .def("add_cable", [](const PyElectrical& d, const std::string& tag, const std::vector<std::string>& cores) {
            Cable c;
            c.tag = q(tag);
            for (const auto& id : cores) c.cores.append(uuid(id));
            d.edit(QStringLiteral("Add Cable"), [&](Project& p) { p.cables.append(c); });
            return key(c.id);
        }, "tag"_a, "cores"_a, "Group wire ids in core order and return the cable id.")
        .def("add_harness", [](const PyElectrical& d, const std::string& name, const std::vector<std::string>& wires) {
            Harness h;
            h.name = q(name);
            for (const auto& id : wires) h.wires.append(uuid(id));
            d.edit(QStringLiteral("Add Harness"), [&](Project& p) { p.harnesses.append(h); });
            return key(h.id);
        }, "name"_a, "wires"_a, "Group wire ids in a harness and return its id.");
}

} // namespace bl::python
