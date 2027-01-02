#include "python/ApiChecks.h"
#include "python/ApiWiring.h"

#include "electrical/WiringCheck.h"

#include <algorithm>

namespace bl::python {
namespace {

using namespace electrical;
using namespace py::literals;

struct PyWiringFinding {
    PyElectrical project;
    WiringFinding it;
};

std::string word(std::string_view key) { return std::string(key); }

WiringFault faultFrom(const std::string& key) {
    if (const auto fault = wiringFault(key)) {
        return *fault;
    }
    QStringList all;
    for (int i = 0; i < kWiringFaults; ++i) {
        all << QString::fromLatin1(keyOf(WiringFault(i)));
    }
    fail(QStringLiteral("The check has nothing called %1. It knows: %2.").arg(q(key), all.join(QStringLiteral(", "))));
}

QList<WiringFinding> lookAt(const PyElectrical& d) {
    d.wiring().lookAtBoards();
    return wiringFindings(d.wiring(), fitOf(d.project(), host().cache(), host().documents()));
}

void setRules(const PyElectrical& d, const std::function<void(WiringRules&)>& change) {
    d.edit(QStringLiteral("Rules of the Check"), [&](Project& p) { change(p.rules); });
}

} // namespace

void defineWiringCheck(py::module_& m, py::class_<PyElectrical, PyDocument>& cls) {
    py::class_<PyWiringFinding>(m, "WiringFinding", "Something the check of a wiring project has found, as it was then.")
        .def_property_readonly("kind", [](const PyWiringFinding& f) { return word(keyOf(f.it.fault)); },
                               "supply-to-ground, supplies-meet, pins-clash, plug-turned, names-crossed, same-direction, pin-open, pin-in-use, wire-open, "
                               "pin-full, alike, wire-size, bundle-size, bend-tight, no-component, no-harness, harness-old, board-old or file-missing.")
        .def_property_readonly("weight", [](const PyWiringFinding& f) { return word(keyOf(f.it.weight)); }, "\"error\" or \"warning\".")
        .def_property_readonly("text", [](const PyWiringFinding& f) { return u8(f.it.text); })
        .def_property_readonly("help", [](const PyWiringFinding& f) { return u8(f.it.help); }, "What to do about it.")
        .def_property_readonly("wires", [](const PyWiringFinding& f) {
            std::vector<std::string> numbers;
            for (const Wire& w : f.project.project().wires) {
                if (f.it.wires.contains(w.id)) {
                    numbers.push_back(u8(w.number));
                }
            }
            return numbers;
        }, "The numbers of the wires it is about.")
        .def_property_readonly("pins", [](const PyWiringFinding& f) {
            std::vector<std::string> all;
            for (const QUuid& id : f.it.pins) {
                for (const Device& d : f.project.project().devices) {
                    for (const DevicePin& pin : d.pins) {
                        if (pin.id == id) {
                            all.push_back(u8(d.tag + QLatin1Char('.') + pin.number));
                        }
                    }
                }
            }
            return all;
        }, "The pins it is about, such as \"A1.J1.3\".")
        .def_property_readonly("ignored", [](const PyWiringFinding& f) { return u8(f.it.ignored); }, "Why it may stay. Empty: it counts.")
        .def("ignore", [](const PyWiringFinding& f, const std::string& reason) {
            const QString why = reasonFor(reason);
            f.project.edit(QStringLiteral("Ignore"), [&](Project& p) { ignoreFinding(p.rules.ignored, f.it.key, why); });
        }, "reason"_a, "Takes it out of the count, in this project and its file.")
        .def("count_again", [](const PyWiringFinding& f) {
            f.project.edit(QStringLiteral("Count Again"), [&](Project& p) { ignoreFinding(p.rules.ignored, f.it.key, {}); });
        }, "Undoes ignore().")
        .def("__repr__", [](const PyWiringFinding& f) { return "<WiringFinding " + word(keyOf(f.it.fault)) + ": " + u8(f.it.text) + ">"; });

    cls.def("check_wiring", [](const PyElectrical& d, bool ignored) {
            std::vector<PyWiringFinding> all;
            for (const WiringFinding& f : lookAt(d)) {
                if (ignored || f.ignored.isEmpty()) {
                    all.push_back({d, f});
                }
            }
            return all;
        }, py::kw_only(), "ignored"_a = false,
           "What the wires join or leave open and should not, and what does not fit: a list of WiringFinding, empty when nothing was found. That does not "
           "say that the wiring is safe. Pins are judged by their kind, or by the name of their signal. The linked assembly and the parts of "
           "harnesses are read for terminals, clips and bends. ignored: with those somebody has given a reason for.")
        .def_property_readonly("check_weights", [](const PyElectrical& d) {
            py::dict all;
            for (int i = 0; i < kWiringFaults; ++i) {
                all[py::str(word(keyOf(WiringFault(i))))] = word(keyOf(d.project().rules.weight(WiringFault(i))));
            }
            return all;
        }, "How much each kind of finding weighs in this project: \"off\", \"warning\" or \"error\".")
        .def("set_check_weight", [](const PyElectrical& d, const std::string& kind, const std::string& weight) {
            const auto fault = faultFrom(kind);
            const auto how = weightNamed(weight);
            setRules(d, [&](WiringRules& rules) { rules.setWeight(fault, how); });
        }, "kind"_a, "weight"_a)
        .def("pin_rule", [](const PyElectrical& d, const std::string& one, const std::string& other) {
            return word(keyOf(d.project().rules.pairs.of(pinKindNamed(one), pinKindNamed(other))));
        }, "one"_a, "other"_a, "Whether two kinds of pin may be joined: \"off\" (they may), \"warning\" or \"error\". Kinds are those of add_pin.")
        .def("set_pin_rule", [](const PyElectrical& d, const std::string& one, const std::string& other, const std::string& weight) {
            const auto a = pinKindNamed(one), b = pinKindNamed(other);
            const auto how = weightNamed(weight);
            setRules(d, [&](WiringRules& rules) { rules.pairs.set(a, b, how); });
        }, "one"_a, "other"_a, "weight"_a)
        .def_property_readonly("signal_words", [](const PyElectrical& d) {
            py::dict all;
            for (const auto& [name, meaning] : d.project().rules.words.asKeyValueRange()) {
                all[py::str(u8(name))] = word(keyOf(meaning));
            }
            return all;
        }, "What the words in names of signals mean: \"ground\", \"supply\", \"sends\", \"receives\", or \"nothing\" for one that takes the meaning from "
           "the whole name, such as SENSE. # stands for a number: #V.")
        .def("set_signal_word", [](const PyElectrical& d, const std::string& name, const std::optional<std::string>& meaning) {
            const QString text = q(name).trimmed().toUpper();
            const auto what = meaning ? signalMeaning(*meaning) : std::nullopt;
            if (text.isEmpty() || (meaning && !what)) {
                throw Error("Give a word, and \"ground\", \"supply\", \"sends\", \"receives\", \"nothing\" or None.");
            }
            setRules(d, [&](WiringRules& rules) {
                if (what) {
                    rules.words.insert(text, *what);
                } else {
                    rules.words.remove(text);
                }
            });
        }, "word"_a, "meaning"_a, "Adds or changes a word of signal_words in this project. None takes it out.");
}

} // namespace bl::python
