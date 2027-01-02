#pragma once

// A wiring project in Python. Its tables are in ApiElectrical.cpp, its check in ApiWiringCheck.cpp.

#include "python/Api.h"

#include "electrical/WiringDocument.h"

#include <functional>

namespace bl::python {

struct PyElectrical : PyDocument {
    electrical::WiringDocument& wiring() const { return static_cast<electrical::WiringDocument&>(get()); }
    const electrical::Project& project() const { return wiring().project(); }

    void edit(const QString& label, const std::function<void(electrical::Project&)>& change) const {
        try {
            wiring().transact(label, [&](electrical::Project& p) {
                change(p);
                return true;
            });
        } catch (const std::runtime_error& e) {
            throw Error(e.what());
        }
    }
};

void defineWiringCheck(py::module_& m, py::class_<PyElectrical, PyDocument>& cls);

} // namespace bl::python
