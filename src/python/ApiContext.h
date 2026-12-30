#pragma once

#include "python/Api.h"

namespace bl::python {
using Support = doc::ExternalReference (*)(const PyAssembly&, const py::object&);
std::optional<std::pair<PyAssembly, QUuid>> routeComponent(
    const py::handle& value, std::vector<doc::ExternalReference::Step>& inside);
void definePartReferences(py::class_<PyPart, PyDocument>& cls);
void defineContext(py::module_& m, py::class_<PyAssembly, PyDocument>& cls,
                   QUuid (*componentId)(const PyAssembly&, const py::object&), Support support);
} // namespace bl::python
