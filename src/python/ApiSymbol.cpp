#include "python/Api.h"

#include "electrical/SymbolEdit.h"

namespace bl::python {

void defineSymbol(py::module_& m) {
    using namespace py::literals;
    m.def("symbol_from_pins", [](const std::string& name, py::iterable pins, const std::string& prefix, bool supplyApart) {
        electrical::PinTable table;
        table.kind = 2;
        table.unit = 3;
        table.supplyApart = supplyApart;
        for (auto pin : pins) {
            QStringList row;
            if (py::isinstance<py::dict>(pin)) {
                const auto dict = pin.cast<py::dict>();
                for (auto key : {"number", "name", "kind", "unit"}) {
                    row << (dict.contains(key) ? q(py::str(dict[key]).cast<std::string>()) : QString());
                }
            } else {
                if (!py::isinstance<py::sequence>(pin) || py::isinstance<py::str>(pin) ||
                    py::len(pin) < 2 || py::len(pin) > 4) throw Error("Give each pin as a number, name, kind and optional unit.");
                for (auto field : pin) row << q(py::str(field).cast<std::string>());
            }
            table.rows << row;
        }
        try {
            auto s = electrical::fromPins(q(name), table, q(prefix));
            auto issues = electrical::faultsOf(s);
            if (!issues.empty()) fail(issues.join('\n'));
            return py::module_::import("json").attr("loads")(electrical::fileOf(s).toStdString());
        } catch (const std::exception& e) {
            throw Error(e.what());
        }
    }, "name"_a, "pins"_a, py::kw_only(), "prefix"_a = "U", "supply_apart"_a = false,
       "Makes a symbol from the pins of a data sheet, and returns it as a dictionary like a symbol file. Each pin is (number, name, "
       "kind, unit) or a dictionary with these keys; kind and unit may be left out, and a number may be a range such as \"1-8\". Supplies "
       "go to the top, grounds to the bottom, inputs to the left and outputs to the right, buses together. page.place() takes it, and "
       "LibraryPart(name, symbol=...).save() keeps it in a library. supply_apart: the supply and ground pins become a unit of their own, "
       "to be placed apart from the others.");
}

} // namespace bl::python
