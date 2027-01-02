#include "python/Api.h"

#include "doc/Connection.h"
#include "doc/FindPins.h"
#include "doc/PointFile.h"
#include "doc/Rebuild.h"

#include <nlohmann/json.hpp>

#include <BRepAdaptor_Curve.hxx>
#include <BRepAdaptor_Surface.hxx>

#include <algorithm>

namespace bl::python {
namespace {

// A connection point as it was built, for reading.
struct PyConnection {
    std::string name;
    doc::BuiltConnection built;
};

// What a new feature starts from.
const doc::BuildState& stateFor(const doc::PartModel& m) {
    static const doc::BuildState empty;
    const size_t index = m.rollback >= 0 ? static_cast<size_t>(m.rollback) : m.features.size();
    return index > 0 && index <= m.features.size() && m.features[index - 1].after ? *m.features[index - 1].after : empty;
}

void beside(const PyPart& part, doc::ConnectionParams& p) {
    const auto& state = stateFor(part.part().model());
    p.beside = part.part().filePath();
    if (!doc::pointSource(p.beside)) throw Error("Open a saved part or a STEP file to store points separately.");
    if (!doc::fix(p.at, state) || !doc::fix(p.corner, state) || !doc::fix(p.out, state) || !doc::fix(p.up, state))
        throw Error("The positions or directions could not be found.");
    p.onEnds = doc::onPinEnds(p, state);
}

template <class T>
T ofPart(const PyPart& part, const py::handle& value) {
    T item = value.cast<T>();
    if (!(static_cast<const PyDocument&>(part) == item.document)) {
        throw Error("That belongs to another document.");
    }
    return item;
}

// Follows what was given, but numbers on a body that was read from a file (docs/adr/0019-connection-points.md).
doc::PointParams placeOf(const PyPart& part, const py::handle& value, const std::optional<bool>& follow, doc::PointRef* picked = nullptr) {
    const doc::PartModel& m = part.part().model();
    doc::PointParams place;
    if (py::isinstance<PyFace>(value)) {
        place.ref.face = ofPart<PyFace>(part, value).ref;
    } else if (py::isinstance<PyEdge>(value)) {
        const auto edge = ofPart<PyEdge>(part, value);
        const auto type = BRepAdaptor_Curve(edge.shape).GetType();
        place.ref.edge = edge.ref();
        place.ref.at = type == GeomAbs_Circle || type == GeomAbs_Ellipse ? doc::PointAt::Centre : doc::PointAt::Middle;
    } else if (py::isinstance<PyFeature>(value)) {
        const auto f = value.cast<PyFeature>();
        if (!(f.part == part) || f.get().type != doc::FeatureType::Point) {
            throw Error("That feature is not a reference point of this part.");
        }
        place.ref.feature = f.id;
    } else {
        const gp_Pnt p = pointOf(value);
        place.x = p.X(), place.y = p.Y(), place.z = p.Z();
        return place;
    }
    if (picked) {
        *picked = place.ref;
    }
    place.kind = doc::PointKind::Reference;
    if (!follow.value_or(!doc::namedByFile(m, place.ref)) && !doc::fix(place, stateFor(m))) {
        throw Error("That gives no point: use a face, an edge, a reference point or (x, y, z).");
    }
    return place;
}

doc::Heading headingOf(const PyPart& part, const py::handle& value, const std::optional<bool>& follow) {
    const doc::PartModel& m = part.part().model();
    doc::Heading h;
    if (py::isinstance<PyFace>(value)) {
        h.ref.emplace().face = ofPart<PyFace>(part, value).ref;
    } else if (py::isinstance<PyEdge>(value)) {
        h.ref.emplace().edge = ofPart<PyEdge>(part, value).ref();
    } else if (py::isinstance<PyFeature>(value)) {
        const auto f = value.cast<PyFeature>();
        if (!(f.part == part) || f.get().type != doc::FeatureType::Axis) {
            throw Error("That feature is not an axis of this part.");
        }
        h.ref.emplace().feature = f.id;
    } else {
        const gp_Dir d = directionOf(value);
        h.along = {d.X(), d.Y(), d.Z()};
        return h;
    }
    if (!follow.value_or(!doc::namedByFile(m, *h.ref)) && !doc::fix(h, stateFor(m))) {
        throw Error("That gives no direction: use a flat or round face, a straight or round edge, an axis, \"X\" or three numbers.");
    }
    return h;
}

std::vector<doc::PinData> pinsOf(const py::handle& value) {
    std::vector<doc::PinData> pins;
    if (value.is_none()) {
        return pins;
    }
    for (const py::handle& item : value.cast<py::sequence>()) {
        doc::PinData pin;
        if (py::isinstance<py::dict>(item)) {
            for (const auto& [key, text] : item.cast<py::dict>()) {
                const std::string what = key.cast<std::string>();
                QString* const to = what == "number" ? &pin.number : what == "name" ? &pin.name : what == "signal" ? &pin.signal : nullptr;
                if (!to) {
                    throw Error("A pin has a number, a name and a signal, not '" + what + "'.");
                }
                *to = q(py::str(text).cast<std::string>()).trimmed();
            }
        } else if (!item.is_none()) {
            pin.name = q(py::str(item).cast<std::string>()).trimmed();
        }
        pins.push_back(std::move(pin));
    }
    return pins;
}

const doc::BuiltConnection* pinGroup(const doc::PartModel& m, const QUuid& id) {
    const doc::BuiltConnection* found = nullptr;
    for (const auto& c : m.connections) {
        if (c.kind != doc::ConnectionKind::Pins || (!id.isNull() && c.id != id)) continue;
        if (found) return nullptr;
        found = &c;
    }
    return found;
}

py::dict electricalOf(const PyPart& part) {
    using namespace py::literals;
    const auto& model = part.part().model();
    const auto& data = model.electrical;
    auto result = py::module_::import("json").attr("loads")(doc::electricalJson(data).dump()).cast<py::dict>();
    result["separate"] = doc::keptBeside(data, part.part().filePath());
    py::list pins;
    if (const auto* group = pinGroup(model, data.point)) {
        for (const auto& p : group->pins)
            pins.append(py::dict("number"_a = u8(p.number), "name"_a = u8(p.name), "signal"_a = u8(p.signal)));
    }
    result["pins"] = pins;
    return result;
}

void setElectrical(const PyPart& part, const py::dict& values) {
    auto& d = part.part();
    const auto& m = d.model();
    doc::ElectricalData data;
    try {
        auto copy = values.attr("copy")().cast<py::dict>();
        if (copy.contains("point") && py::isinstance<PyFeature>(copy["point"])) {
            const auto f = copy["point"].cast<PyFeature>();
            if (!(part == f.part)) throw Error("Choose a connection on this part.");
            copy["point"] = u8(f.id.toString());
        }
        data = doc::electricalFrom(nlohmann::json::parse(py::module_::import("json").attr("dumps")(copy).cast<std::string>()));
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
    const auto* group = pinGroup(m, data.point);
    if (!data.point.isNull() && !group) throw Error("Choose a connection with pins on this part.");
    const bool separate = values.contains("separate") ? values["separate"].cast<bool>() : doc::keptBeside(m.electrical, d.filePath());
    if (separate) {
        if (!doc::pointSource(d.filePath())) throw Error("Save or open the source part before keeping data beside it.");
        data.beside = d.filePath();
    }
    std::optional<std::vector<doc::PinData>> pins;
    if (values.contains("pins")) {
        pins = pinsOf(values["pins"]);
        if (pins->empty() && !group) pins.reset();
        if (pins && (!group || pins->size() > group->pins.size())) throw Error("Choose a connection with enough pins.");
        if (pins && values["pins"].equal(electricalOf(part)["pins"]) && m.electrical.point == data.point) pins.reset();
        if (pins && separate && !doc::isSeparate(*m.feature(group->id), d.filePath()))
            throw Error("Choose a separately saved connection to keep its pin labels outside the part.");
    }
    if (!d.transact(QObject::tr("Electrical data"), [&](doc::PartModel& next) {
        next.electrical = data;
        if (pins) next.feature(group->id)->connection.pins = *pins;
        return true;
    }) && !d.editError().isEmpty()) fail(d.editError());
}

// The directions that were not given, from the places.
void direct(const PyPart& part, doc::ConnectionParams& p, const py::object& direction, const py::object& up,
            const std::optional<doc::PointRef>& picked, const std::optional<bool>& follow) {
    const doc::BuildState& state = stateFor(part.part().model());
    if (!direction.is_none()) {
        p.out = headingOf(part, direction, follow);
    } else if (picked && picked->isSet()) {
        if (std::optional<doc::Heading> out = doc::outOf(*picked, state)) {
            if (p.at.kind == doc::PointKind::Coordinates) {
                doc::fix(*out, state);
            }
            p.out = *out;
        } else {
            throw Error("Say which way the wires leave: direction=\"Z\", three numbers, a face or an edge.");
        }
    }
    p.up = up.is_none() ? doc::upFor(p, state) : headingOf(part, up, follow);
}

double roundness(const py::handle& value) {
    if (py::isinstance<PyEdge>(value)) {
        const BRepAdaptor_Curve c(value.cast<PyEdge>().shape);
        return c.GetType() == GeomAbs_Circle ? 2.0 * c.Circle().Radius() : 0.0;
    }
    if (py::isinstance<PyFace>(value)) {
        const BRepAdaptor_Surface s(value.cast<PyFace>().shape);
        return s.GetType() == GeomAbs_Cylinder ? 2.0 * s.Cylinder().Radius() : 0.0;
    }
    return 0.0;
}

} // namespace

void defineConnections(py::module_& m, py::class_<PyPart, PyDocument>& cls,
                       PyFeature (*add)(const PyPart&, doc::Feature, const std::string&)) {
    using namespace py::literals;
    using doc::BuiltPin;
    cls.def_property("electrical", &electricalOf, &setElectrical,
        "Electrical data as a dictionary. Assign a copy with maker, number, description, kind (plug, socket, terminal or cable), "
        "series, mating_number, wire_sizes, terminals and accessories (lists of strings), and wires_per_pin. point selects a connection feature. "
        "pins uses the same labels as set_pins. separate=True writes beside a saved part or STEP file.");
    py::class_<BuiltPin>(m, "Pin", "One pin of a connection point.")
        .def_property_readonly("number", [](const BuiltPin& p) { return u8(p.number); })
        .def_property_readonly("name", [](const BuiltPin& p) { return u8(p.name); })
        .def_property_readonly("signal", [](const BuiltPin& p) { return u8(p.signal); })
        .def_property_readonly("position", [](const BuiltPin& p) { return tupleOf(p.at.XYZ()); }, "(x, y, z) in mm.")
        .def("__repr__", [](const BuiltPin& p) { return "<Pin " + u8(p.number) + (p.name.isEmpty() ? "" : " " + u8(p.name)) + ">"; });
    py::class_<PyConnection>(m, "Connection", "A connection point or a clip of a part, as it was when asked for.")
        .def_readonly("name", &PyConnection::name)
        .def_property_readonly("kind", [](const PyConnection& c) { return c.built.kind == doc::ConnectionKind::Clip ? "clip" : "pins"; }, "\"pins\" or \"clip\".")
        .def_property_readonly("position", [](const PyConnection& c) { return tupleOf(c.built.axes.Location().XYZ()); }, "The first pin, or the middle of the clip: (x, y, z) in mm.")
        .def_property_readonly("direction", [](const PyConnection& c) { return tupleOf(c.built.axes.Direction().XYZ()); }, "The way wires leave.")
        .def_property_readonly("up", [](const PyConnection& c) { return tupleOf(c.built.axes.YDirection().XYZ()); })
        .def_property_readonly("straight", [](const PyConnection& c) { return c.built.straight; }, "How far a wire runs straight, in mm.")
        .def_property_readonly("allowance", [](const PyConnection& c) { return c.built.allowance; }, "Extra insertion length in mm.")
        .def_property_readonly("largest", [](const PyConnection& c) -> py::object {
            return c.built.largest > 0.0 ? py::object(py::float_(c.built.largest)) : py::object(py::none());
        }, "The thickest bundle a clip holds, in mm, or None.")
        .def_property_readonly("pins", [](const PyConnection& c) { return c.built.pins; }, "The pins in the order they are counted; none in a clip.")
        .def("__repr__", [](const PyConnection& c) {
            return "<Connection '" + c.name + "'" + (c.built.pins.empty() ? "" : ", " + std::to_string(c.built.pins.size()) + " pins") + ">";
        });

    cls.def("find_pins", [](const PyPart& part) {
        py::list result;
        for (const auto& group : doc::findPins(stateFor(part.part().model()))) {
            py::list positions;
            for (auto& end : group.ends) positions.append(tupleOf(end.at.XYZ()));
            result.append(py::dict("index"_a = py::len(result), "count"_a = group.ends.size(),
                "rows"_a = group.rows, "columns"_a = group.columns, "pitch"_a = group.pitch,
                "size"_a = group.size, "round"_a = group.round, "hole"_a = group.hole, "ring"_a = group.ring,
                "direction"_a = tupleOf(group.out.XYZ()), "positions"_a = positions));
        }
        return result;
    }, "Suggest groups of pin faces or holes. Each dictionary gives the index, positions, direction, size and pitch in mm. "
       "Does not add points. Ask again after changing the shape.")
    .def("use_pin_group", [add](const PyPart& part, int index, const std::vector<int>& omit, bool reverse,
                                 const std::string& numbering, int first, bool separate, const std::string& name) {
        auto groups = doc::findPins(stateFor(part.part().model()));
        if (index < 0 || size_t(index) >= groups.size()) throw Error("Choose a group from find_pins().");
        const auto order = std::ranges::find(doc::pinOrderNames, numbering);
        if (order == doc::pinOrderNames.end()) throw Error("Choose rows, zigzag or around for numbering.");
        doc::Feature f;
        f.type = doc::FeatureType::Connection;
        try {
            f.connection = groups[size_t(index)].take(omit, reverse, doc::PinOrder(order - doc::pinOrderNames.begin()));
        } catch (const std::invalid_argument& e) {
            throw Error(e.what());
        }
        f.connection.firstNumber = first;
        if (separate) beside(part, f.connection);
        return add(part, std::move(f), name);
    }, "index"_a, py::kw_only(), "omit"_a = std::vector<int>{}, "reverse"_a = false,
       "numbering"_a = "rows", "first_number"_a = 1, "separate"_a = false, "name"_a = "",
       "Accept a find_pins() group. omit lists zero-based indices in positions. reverse flips the wire direction. "
       "Use separate=True to keep the points beside the source part or STEP file, or in your folder if read-only.");

    cls.def("connection_point", [add](const PyPart& part, const py::object& at, const py::object& direction, const py::object& up,
                                      const py::object& last, std::optional<int> perRow, int rows, const std::string& numbering,
                                      int firstNumber, const py::object& pins, const py::object& straight, std::optional<bool> follow,
                                      const std::string& name, bool separate, const py::object& allowance) {
        doc::Feature f;
        f.type = doc::FeatureType::Connection;
        doc::ConnectionParams& p = f.connection;
        std::optional<doc::PointRef> picked(std::in_place);
        p.at = placeOf(part, at, follow, &*picked);
        p.pins = pinsOf(pins);
        p.rows = rows;
        p.perRow = perRow ? *perRow : !last.is_none() && rows > 0 ? static_cast<int>((p.pins.size() + static_cast<size_t>(rows) - 1) / static_cast<size_t>(rows)) : 1;
        if (!last.is_none()) {
            if (doc::pinCount(p) < 2) {
                throw Error("Say how many pins there are: per_row=8, and rows=2 if there is more than one row.");
            }
            p.corner = placeOf(part, last, follow);
        } else if (doc::pinCount(p) > 1) {
            throw Error("Give the pin in the far corner as well: last=(x, y, z), a face or an edge.");
        }
        const auto order = std::ranges::find(doc::pinOrderNames, numbering);
        if (order == doc::pinOrderNames.end()) {
            throw Error("Pins are numbered by \"rows\", \"zigzag\" or \"around\", not '" + numbering + "'.");
        }
        p.order = static_cast<doc::PinOrder>(order - doc::pinOrderNames.begin());
        p.firstNumber = firstNumber;
        p.allowance = lengthOf(allowance, part.get().units());
        if (!(p.allowance >= 0)) throw Error("Use a non-negative insertion allowance.");
        p.straight = lengthOf(straight, part.get().units());
        direct(part, p, direction, up, picked, follow);
        if (separate) beside(part, p);
        if (!last.is_none() && p.at.kind == doc::PointKind::Coordinates &&
            p.corner.kind == doc::PointKind::Coordinates && (picked->isSet() || separate))
            doc::measurePins(p, stateFor(part.part().model()));
        return add(part, std::move(f), name);
    }, "at"_a, "direction"_a = py::none(), py::kw_only(), "up"_a = py::none(), "last"_a = py::none(), "per_row"_a = py::none(),
       "rows"_a = 1, "numbering"_a = "rows", "first_number"_a = 1, "pins"_a = py::none(), "straight"_a = 5.0,
       "follow"_a = py::none(), "name"_a = "", "separate"_a = false, "allowance"_a = 0.,
       "The allowance adds insertion length beyond the pin. "
       "Says where wires go into a connector, at a face, an edge, a reference point or (x, y, z). direction is the way they "
       "leave (from the face or edge if not given), up squares the pins up. For more pins give the one in the far corner as "
       "last, how many a row has and how many rows: numbering=\"rows\" counts row by row, \"zigzag\" from row to row, "
       "\"around\" there and back like a chip. pins is a list with the name of each, or dicts with number, name and signal. "
       "straight is how far a wire runs straight before it bends. follow=False keeps the numbers when the model changes; "
       "that is what happens on a body from a file unless follow=True. separate=True saves the points outside the source file.")
    .def("clip_point", [add](const PyPart& part, const py::object& at, const py::object& direction, const py::object& up,
                             const py::object& largest, const py::object& straight, std::optional<bool> follow, const std::string& name, bool separate) {
        doc::Feature f;
        f.type = doc::FeatureType::Connection;
        doc::ConnectionParams& p = f.connection;
        p.kind = doc::ConnectionKind::Clip;
        std::optional<doc::PointRef> picked(std::in_place);
        p.at = placeOf(part, at, follow, &*picked);
        p.straight = lengthOf(straight, part.get().units());
        p.largest = largest.is_none() ? roundness(at) : lengthOf(largest, part.get().units());
        direct(part, p, direction, up, picked, follow);
        if (separate) beside(part, p);
        return add(part, std::move(f), name);
    }, "at"_a, "direction"_a = py::none(), py::kw_only(), "up"_a = py::none(), "largest"_a = py::none(), "straight"_a = 5.0,
       "follow"_a = py::none(), "name"_a = "", "separate"_a = false,
       "Says where wires pass through a clip. largest is the thickest bundle it holds: the diameter of the round face or edge "
       "given, unless you say another. separate=True saves the clip outside the source file.")
    .def("set_pins", [](const PyPart& part, const PyFeature& feature, const py::object& pins) {
        if (!(feature.part == part) || feature.get().type != doc::FeatureType::Connection ||
            feature.get().connection.kind == doc::ConnectionKind::Clip) {
            throw Error("Choose a connection point of this part.");
        }
        const std::vector<doc::PinData> data = pinsOf(pins);
        if (static_cast<int>(data.size()) > doc::pinCount(feature.get().connection)) {
            throw Error("There are more names than pins.");
        }
        if (!part.part().transact(QObject::tr("Pins of %1").arg(feature.get().name), [&](doc::PartModel& model) {
            model.feature(feature.id)->connection.pins = data;
            return true;
        }) && !part.part().editError().isEmpty()) fail(part.part().editError());
    }, "connection"_a, "pins"_a, "Names the pins of a connection point again, as pins does in connection_point().")
    .def_property_readonly("connections", [](const PyPart& part) {
        const doc::PartModel& model = part.part().model();
        std::vector<PyConnection> all;
        for (const doc::BuiltConnection& c : model.connections) {
            if (model.makerOf(c.id)) {
                all.push_back({u8(model.datumName(c.id)), c});
            }
        }
        return all;
    }, "The connection points and clips, with their pins worked out. Those of a circuit board are its connectors, by their "
       "references, with the signals of the board.");
}

} // namespace bl::python
