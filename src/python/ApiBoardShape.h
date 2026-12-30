#pragma once

#include "python/Api.h"
#include "board/BoardImport.h"

namespace bl::python {

board::Snapshot importBoard(const py::object& path, bool parts, double minimum, bool bottomUp,
                            const py::dict& heights, const py::object& models, double height, bool vias, int plate,
                            const py::object& library);
py::list boardParts(const doc::PartModel& model, const QUuid& feature = {});
std::vector<std::string> boardChanges(const doc::PartModel& model, const QUuid& id,
                                      const std::function<doc::Document&()>& edit = {});
PyPart boardDocument(const PyAssembly& a, const QUuid& component);
void defineBoardReload(py::class_<PyFeature>& feature);

} // namespace bl::python
