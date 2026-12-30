#pragma once

// Pages and components of a board as Python has them.

#include "python/Api.h" // before all of Qt

#include "board/PageEdit.h"

#include <algorithm>
#include <cmath>

namespace bl::python {

struct PyBoardPage {
    PyBoard board;
    QUuid id;

    const electrical::Page& get() const {
        const auto& pages = board.board().circuit().pages;
        const auto it = std::ranges::find(pages, id, &electrical::Page::id);
        if (it == pages.end()) {
            throw Error("The page has been deleted.");
        }
        return *it;
    }
};

struct PyBoardComponent {
    PyBoard board;
    QUuid id;

    const board::Component& get() const {
        const board::Component* c = board::component(board.board().circuit(), id);
        if (!c) {
            throw Error("The component has been deleted.");
        }
        return *c;
    }
    void edit(const QString& label, const std::function<void(board::Component&)>& change) const {
        get();
        board.board().transact(label, [&](board::Design& design) {
            change(*std::ranges::find(design.circuit.components, id, &board::Component::id));
            return true;
        });
    }
};

// Everything on a page stands on the grid, so that two things there meet or are well apart.
inline planar::Point onGrid(const py::handle& at) {
    const auto v = at.cast<std::vector<double>>();
    if (v.size() != 2) {
        throw Error("A place on a page needs two numbers: (x, y) in mm.");
    }
    const auto snap = [](double mm) {
        if (!(std::abs(finite(mm, "A coordinate")) <= planar::toMm(electrical::kPageLimit))) {
            throw Error("A place on a page is at most 1500 mm from its lower left corner.");
        }
        return static_cast<std::int64_t>(std::llround(planar::fromMm(mm) / static_cast<double>(electrical::kGrid))) * electrical::kGrid;
    };
    return {snap(v[0]), snap(v[1])};
}

// Numbers, pieces and the parts list (ApiParts.cpp).
void defineParts(py::class_<PyBoard, PyDocument>& board, py::class_<PyBoardPage>& page, py::class_<PyBoardComponent>& component);

} // namespace bl::python
