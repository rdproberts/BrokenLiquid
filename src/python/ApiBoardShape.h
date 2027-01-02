#pragma once

#include "python/Api.h"
#include "assembly/Bom.h"
#include "board/BoardImport.h"

namespace bl::python {

board::Snapshot importBoard(const py::object& path, bool parts, double minimum, bool bottomUp,
                            const py::dict& heights, const py::object& models, double height, bool vias, int plate,
                            const py::object& library);
inline assembly::BomKind bomKind(bool partsOnly, bool boardParts) {
    return boardParts ? assembly::BomKind::WithBoards : partsOnly ? assembly::BomKind::PartsOnly : assembly::BomKind::TopLevel;
}
py::list boardParts(const doc::PartModel& model, const QUuid& feature = {});
// The faces of a circuit board called `name`: "top", "H1", the hole or the part with this reference ("J1.2", "J1"). `component`
// is where the board is a component of an assembly.
std::vector<PyFace> boardFaces(const PyDocument& document, const QUuid& component, const doc::PartModel& part,
                               const TopLoc_Location& placed, const std::string& name, const ShapeFilter& filter);
constexpr auto kBoardFacesHelp = "The faces of a circuit board by name: \"top\", \"bottom\", a hole such as \"H1\" or \"J1.2\", or a part by its "
                                 "reference, \"J1\". Filters as for faces().";
std::vector<std::string> boardChanges(const doc::PartModel& model, const QUuid& id,
                                      const std::function<doc::Document&()>& edit = {});
PyPart boardDocument(const PyAssembly& a, const QUuid& component);
void defineBoardReload(py::class_<PyFeature>& feature);
void defineBoardConnectors(py::class_<PyFeature>& feature); // ApiBoardConnectors.cpp

} // namespace bl::python
