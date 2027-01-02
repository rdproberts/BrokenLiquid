#include "python/ApiBoardPage.h"

#include "board/CircuitCheck.h"

#include <algorithm>

namespace bl::python {
namespace {

using namespace py::literals;
using board::CircuitFinding;
using board::CircuitRules;
using board::Design;

struct PyCircuitFinding {
    PyBoard board;
    CircuitFinding it;
};

std::string word(std::string_view key) { return std::string(key); }

board::CircuitFault faultFrom(const std::string& key) {
    if (const auto fault = board::circuitFault(key)) {
        return *fault;
    }
    QStringList all;
    for (int i = 0; i < board::kCircuitFaults; ++i) {
        all << QString::fromLatin1(board::keyOf(board::CircuitFault(i)));
    }
    fail(QStringLiteral("The check has nothing called %1. It knows: %2.").arg(q(key), all.join(QStringLiteral(", "))));
}

board::FindingWeight weightFrom(const std::string& key) {
    if (const auto weight = board::findingWeight(key)) {
        return *weight;
    }
    throw Error("The weight is \"off\", \"warning\" or \"error\".");
}

electrical::PinKind kindFrom(const std::string& key) {
    if (const auto kind = electrical::pinKind(key)) {
        return *kind;
    }
    QStringList all;
    for (int i = 0; i < electrical::kPinKinds; ++i) {
        all << QString::fromLatin1(electrical::keyOf(electrical::PinKind(i)));
    }
    fail(QStringLiteral("There is no kind of pin called %1. There are: %2.").arg(q(key), all.join(QStringLiteral(", "))));
}

void ignore(const PyCircuitFinding& f, const std::string& reason) {
    if (q(reason).trimmed().isEmpty()) {
        throw Error("Give the reason, for whoever reads the circuit next.");
    }
    f.board.board().transact(QStringLiteral("Ignore"), [&](Design& design) { return board::ignoreFinding(design, f.it.key, q(reason)); });
}

} // namespace

void defineCircuitCheck(py::module_& m, py::class_<PyBoard, PyDocument>& cls) {
    py::class_<PyCircuitFinding>(m, "CircuitFinding", "Something the electrical check has found, as it was then.")
        .def_property_readonly("kind", [](const PyCircuitFinding& f) { return word(board::keyOf(f.it.fault)); },
                               "pins-clash, supplies-meet, supply-open, input-open, mark-in-use, piece-missing, reference, one-pin, pin-open, "
                               "names-alike, bus-gap, no-symbol, no-footprint, no-value or drawing.")
        .def_property_readonly("weight", [](const PyCircuitFinding& f) { return word(board::keyOf(f.it.weight)); }, "\"error\" or \"warning\".")
        .def_property_readonly("text", [](const PyCircuitFinding& f) { return u8(f.it.text); })
        .def_property_readonly("help", [](const PyCircuitFinding& f) { return u8(f.it.help); }, "What to do about it.")
        .def_property_readonly("pins", [](const PyCircuitFinding& f) {
            std::vector<std::pair<std::string, std::string>> all;
            const board::Circuit& circuit = f.board.board().circuit();
            for (const board::PinRef& pin : f.it.pins) {
                if (const board::Component* c = board::component(circuit, pin.component)) {
                    all.emplace_back(u8(board::referenceOf(circuit, *c, pin.path)), u8(pin.number));
                }
            }
            return all;
        }, "The pins it is about, as (reference, number). The number is empty when it is about the part.")
        .def_property_readonly("net", [](const PyCircuitFinding& f) -> std::optional<std::string> {
            const auto& nets = f.board.board().circuit().nets;
            const auto net = std::ranges::find(nets, f.it.net, &board::Net::id);
            return net == nets.end() ? std::nullopt : std::optional(u8(net->name));
        }, "The name of the net it is about, or None.")
        .def_property_readonly("page", [](const PyCircuitFinding& f) {
            return f.it.page.isNull() ? std::nullopt : std::optional(PyBoardPage{f.board, f.it.page});
        }, "Where to look, or None.")
        .def_property_readonly("ignored", [](const PyCircuitFinding& f) { return u8(f.it.ignored); }, "Why it may stay. Empty: it counts.")
        .def("ignore", &ignore, "reason"_a, "Takes it out of the count, in this design and its file. It comes back when it gets worse, such as a third output on the net.")
        .def("count_again", [](const PyCircuitFinding& f) {
            f.board.board().transact(QStringLiteral("Count Again"), [&](Design& design) { return board::ignoreFinding(design, f.it.key, {}); });
        }, "Undoes ignore().")
        .def("mark_open", [](const PyCircuitFinding& f) {
            bool done = false;
            f.board.board().transact(QStringLiteral("Not Connected"), [&](Design& design) { return done = board::markOpen(design, f.it); });
            if (!done) {
                throw Error("It is not about an open pin.");
            }
        }, "Marks the open pin it is about as not connected.")
        .def("__repr__", [](const PyCircuitFinding& f) { return "<CircuitFinding " + word(board::keyOf(f.it.fault)) + ": " + u8(f.it.text) + ">"; });

    cls.def("check_circuit", [](const PyBoard& b, bool ignored) {
            std::vector<PyCircuitFinding> all;
            for (const CircuitFinding& f : b.board().circuitFindings()) {
                if (ignored || f.ignored.isEmpty()) {
                    all.push_back({b, f});
                }
            }
            return all;
        }, py::kw_only(), "ignored"_a = false,
           "What is joined in the circuit that should not be, and open that should not be: a list of CircuitFinding, empty when all is well. "
           "ignored: with those somebody has given a reason for.")
        .def_property_readonly("check_weights", [](const PyBoard& b) {
            py::dict all;
            for (int i = 0; i < board::kCircuitFaults; ++i) {
                const auto fault = board::CircuitFault(i);
                all[py::str(word(board::keyOf(fault)))] = word(board::keyOf(b.board().design().circuitRules.weight(fault)));
            }
            return all;
        }, "How much each kind of finding weighs in this design: \"off\", \"warning\" or \"error\".")
        .def("set_check_weight", [](const PyBoard& b, const std::string& kind, const std::string& weight) {
            const auto fault = faultFrom(kind);
            const auto how = weightFrom(weight);
            b.board().transact(QStringLiteral("Rules of the Check"), [&](Design& design) {
                design.circuitRules.setWeight(fault, how);
                return true;
            });
        }, "kind"_a, "weight"_a)
        .def("pin_rule", [](const PyBoard& b, const std::string& one, const std::string& other) {
            return word(board::keyOf(b.board().design().circuitRules.pair(kindFrom(one), kindFrom(other))));
        }, "one"_a, "other"_a, "Whether two kinds of pin may be on one net: \"off\" (they may), \"warning\" or \"error\". Kinds are those of symbols, such as \"output\" and \"power-input\".")
        .def("set_pin_rule", [](const PyBoard& b, const std::string& one, const std::string& other, const std::string& weight) {
            const auto a = kindFrom(one), c = kindFrom(other);
            const auto how = weightFrom(weight);
            b.board().transact(QStringLiteral("Rules of the Check"), [&](Design& design) {
                design.circuitRules.setPair(a, c, how);
                return true;
            });
        }, "one"_a, "other"_a, "weight"_a);
}

} // namespace bl::python
