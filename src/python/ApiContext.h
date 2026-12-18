#pragma once

#include "python/Api.h"

namespace bl::python {
using Support = doc::ExternalReference (*)(const PyAssembly&, const py::object&);
void definePartReferences(py::class_<PyPart, PyDocument>& cls);
void defineContext(py::module_& m, py::class_<PyAssembly, PyDocument>& cls,
                   QUuid (*componentId)(const PyAssembly&, const py::object&), Support support);
} // namespace bl::python
