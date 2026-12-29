#include "python/Api.h"

#include <algorithm>

namespace bl::python {
namespace {

using namespace py::literals;
using board::Rule;
using board::Scope;

template <class F> auto checked(F fn) {
    try {
        return fn();
    } catch (const std::runtime_error& e) {
        throw Error(e.what());
    }
}

QString pathOrName(const py::object& file) {
    if (py::isinstance<py::str>(file)) {
        const auto word = file.cast<std::string>();
        if (word == "two-layer" || word == "four-layer") return q(word);
    }
    return pathOf(file);
}

const board::Net& named(const board::Circuit& circuit, const std::string& name) {
    auto it = std::ranges::find(circuit.nets, q(name), &board::Net::name);
    if (it == circuit.nets.end()) throw Error("There is no net called " + name + ".");
    return *it;
}

std::optional<board::Layer> side(const std::string& name) {
    if (name.empty()) return {};
    const auto layer = board::layer(name);
    if (!layer) throw Error("Choose a board layer such as top-copper.");
    return layer;
}

py::dict at(const Scope& scope) {
    return py::dict("net_class"_a = u8(scope.first), "other_class"_a = u8(scope.second),
                    "layer"_a = scope.layer ? board::keyOf(*scope.layer) : "");
}

py::object number(std::optional<planar::Length> nm) {
    if (!nm) return py::none();
    return py::float_(planar::toMm(*nm));
}

struct PyRules {
    PyBoard board;

    const board::Design& design() const { return board.board().design(); }
    template <class F> void change(F apply) const {
        checked([&] {
            board.board().transact(QStringLiteral("Board Rules"), [&](board::Design& d) {
                apply(d);
                d.rules.check(&d.circuit.classes);
                return true;
            });
        });
    }

    py::dict get(const std::string& key, const std::string& net, const std::string& other,
                 const std::string& layer) const {
        const auto& circuit = design().circuit;
        const auto name = [&](const std::string& n) {
            return n.empty() ? QString() : circuit.classes.of(named(circuit, n));
        };
        const Scope scope{name(net), name(other), side(layer)};
        auto found = checked([&] { return design().rules.find(board::ruleFrom(key), scope); });
        auto result = at(found ? found->from : Scope{});
        result["value"] = found ? number(found->value) : py::none();
        return result;
    }
};

} // namespace

void defineRules(py::module_& m, py::class_<PyBoard, PyDocument>& boardClass) {
    py::class_<PyRules> cls(m, "BoardRules", "Board rules in mm. A net has the rule of its class, else the board's; in each, "
                                            "a rule for the layer comes before the one for all layers. Between two nets "
                                            "a rule for the pair of classes comes first, else the stricter of the two "
                                            "nets' own. Preview. Check the offer before ordering.");
    boardClass.def_property_readonly("rules", [](const PyBoard& b) { return PyRules{b}; },
                                     "The rules and net classes of this design.");
    cls.def_property_readonly("classes", [](const PyRules& r) {
        py::dict result;
        for (const auto& c : r.design().circuit.classes.list) {
            py::list patterns;
            for (const auto& pattern : c.patterns) patterns.append(u8(pattern));
            result[py::str(u8(c.name))] = patterns;
        }
        return result;
    }, "Class names and patterns in matching order.")
    .def("define_class", [](const PyRules& r, const std::string& name, const std::vector<std::string>& patterns) {
        board::ClassPattern entry{q(name), {}};
        if (entry.name.trimmed().isEmpty()) throw Error("Give the class a name.");
        for (const auto& p : patterns) {
            if (p.empty()) throw Error("Give a net name pattern.");
            entry.patterns.append(q(p));
        }
        r.change([&](auto& d) {
            auto& list = d.circuit.classes.list;
            auto it = std::ranges::find(list, entry.name, &board::ClassPattern::name);
            if (it == list.end()) list.append(entry);
            else *it = entry;
        });
    }, "name"_a, "patterns"_a = std::vector<std::string>{},
       "Add a class or replace its patterns. The first matching pattern wins. * matches any text, ? one character. "
       "Matching is case sensitive over the whole name. The fallback is signal.")
    .def("assign", [](const PyRules& r, const std::string& net, const std::string& name) {
        r.change([&](auto& d) {
            auto& classes = d.circuit.classes;
            const auto id = named(d.circuit, net).id;
            if (name.empty()) classes.assigned.remove(id);
            else if (classes.contains(q(name))) classes.assigned.insert(id, q(name));
            else throw Error("There is no net class called " + name + ".");
        });
    }, "net"_a, "name"_a = "", "Choose a class by hand. Omit name to follow the patterns again.")
    .def("class_of", [](const PyRules& r, const std::string& net) {
        const auto& c = r.design().circuit;
        return u8(c.classes.of(named(c, net)));
    }, "net"_a, "The class of the named net now.")
    .def_property_readonly("rows", [](const PyRules& r) {
        py::list rows;
        const auto& rules = r.design().rules;
        for (auto it = rules.rows().begin(); it != rules.rows().end(); ++it) {
            auto row = at(it.key());
            py::dict values;
            for (auto field = it.value().begin(); field != it.value().end(); ++field) {
                values[board::keyOf(field.key())] = planar::toMm(field.value());
            }
            row["values"] = values;
            rows.append(row);
        }
        return rows;
    }, "The values set explicitly in each scope.")
    .def("get", &PyRules::get, "key"_a, "net"_a = "", "other"_a = "", "layer"_a = "",
         "Look up a rule for zero, one or two net names. Returns value (None if unset), net_class, other_class "
         "and layer of the winning rule. An empty layer asks for all-layer rules.")
    .def("set", [](const PyRules& r, const py::dict& values, const std::string& first,
                    const std::string& other, const std::string& layer) {
        if (first.empty() && !other.empty()) throw Error("Give the first net class too.");
        const Scope scope{q(first), q(other), side(layer)};
        board::RuleRow sizes;
        QList<Rule> clear;
        for (const auto& [key, value] : values) {
            const auto rule = checked([&] { return board::ruleFrom(py::cast<std::string>(key)); });
            if (value.is_none()) {
                clear.append(rule);
            } else {
                if (!PyNumber_Check(value.ptr()) || PyBool_Check(value.ptr())) throw Error("Give a size in mm.");
                const double mm = finite(py::cast<double>(value), board::keyOf(rule));
                if (mm < 0 || mm > planar::toMm(board::kBoardLimit)) throw Error("Choose a size from 0 to 800 mm.");
                sizes[rule] = planar::fromMm(mm);
            }
        }
        r.change([&](auto& d) { d.rules.set(scope, sizes, clear); });
    }, "values"_a, py::kw_only(), "net_class"_a = "", "other_class"_a = "", "layer"_a = "",
       "Change a dictionary of sizes together. Use None to remove an override. Keys are clearance, track_min, "
       "track_width, track_max, pad_clearance, pad_track, hole_clearance, via_hole_min, via_diameter_min, via_hole, via_diameter, "
       "via_ring, hole_min, hole_max, unplated_min, ring, edge, hole_spacing, via_spacing, mask_bridge, silk_width "
       "and silk_to_pad. A pair of classes has distances only: clearance, pad_clearance, pad_track, hole_clearance, "
       "hole_spacing and via_spacing.")
    .def_property_readonly("origin", [](const PyRules& r) {
        const auto& rules = r.design().rules;
        return py::dict("source"_a = u8(rules.source), "date"_a = u8(rules.date), "offer"_a = u8(rules.offer));
    }, "Source, date and scope of the starting offer. The design can differ from it.")
    .def("load", [](const PyRules& r, const py::object& file) {
        const auto path = pathOrName(file);
        r.change([&](auto& d) { d.rules = board::loadRules(path); });
    }, "file"_a, "Replace the rule values from two-layer, four-layer or a rule file. Keeps the circuit's classes.")
    .def("save", [](const PyRules& r, const py::object& file) {
        const auto path = outputPath(file);
        checked([&] { board::saveRules(r.design().rules, path); });
    }, "file"_a, "Write the design's rule values and their origin as a JSON file.")
    .def("compare", [](const PyRules& r, const py::object& file) {
        const auto path = pathOrName(file);
        auto factory = checked([&] { return board::loadRules(path); });
        py::list rows;
        for (const auto& diff : board::compare(r.design().rules, factory)) {
            auto row = at(diff.scope);
            row["rule"] = board::keyOf(diff.rule);
            row["design"] = number(diff.design);
            row["factory"] = number(diff.factory);
            row["result"] = diff.stricter ? "stricter" : "looser";
            rows.append(row);
        }
        return rows;
    }, "file"_a, "List stricter and looser limits than an offer or file, without changing the board. "
                 "Usual drawing sizes are choices rather than limits.");
}

} // namespace bl::python
