#pragma once

// A board's pages and components as Python holds them.

#include "python/Api.h" // first: the headers of Python cannot stand after those of Qt

#include "board/PageEdit.h"

namespace bl::python {

struct PyBoardPage {
    PyBoard board;
    QUuid id;

    const electrical::Page& get() const;
};

struct PyBoardComponent {
    PyBoard board;
    QUuid id;

    const board::Component& get() const;
    void edit(const QString& label, const std::function<void(board::Component&)>& change) const;
};

planar::Point onGrid(const py::handle& at); // (x, y) in mm, to the grid all pages have
planar::Point placeOn(const PyBoardPage& page, const py::handle& at); // that, or a pin such as "R1.2"
electrical::Pose poseOf(const py::handle& at, int turns, bool mirrored);

// Names, supplies, marks and buses.
void defineNets(py::module_& m, py::class_<PyBoard, PyDocument>& board, py::class_<PyBoardPage>& page);
// The electrical check (ApiCircuitCheck.cpp).
void defineCircuitCheck(py::module_& m, py::class_<PyBoard, PyDocument>& board);
// Files for a factory compared with the board (ApiBoardFiles.cpp).
void defineBoardFiles(py::module_& m, py::class_<PyBoard, PyDocument>& board);
// Which parts are connectors (ApiBoardConnectors.cpp).
void defineBoardConnectors(py::class_<PyBoard, PyDocument>& board);
// Page marks, copying circuits and pages as files (ApiBoardOutput.cpp).
void defineOutput(py::module_& m, py::class_<PyBoard, PyDocument>& board, py::class_<PyBoardPage>& page);
// Numbers, pieces and the parts list (ApiParts.cpp).
void defineParts(py::class_<PyBoard, PyDocument>& board, py::class_<PyBoardPage>& page, py::class_<PyBoardComponent>& component);

} // namespace bl::python
