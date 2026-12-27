#include "python/Api.h"

#include "doc/Board.h"
#include "exchange/Slicer.h"

#include <cmath>

namespace bl::python {
namespace {

template<class F>
auto checked(F operation) {
    try {
        return operation();
    } catch (const Standard_Failure& e) {
        throw Error(e.what());
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
}

void replace(const PyPart& p, doc::Scan scan) {
    p.part().transact(QStringLiteral("Point cloud"), [&](auto& m) {
        m.scan = std::move(scan);
        return true;
    });
}

gp_Pnt pick(const py::handle& obj) {
    const auto p = pointOf(obj);
    if (!std::isfinite(p.X()) || !std::isfinite(p.Y()) || !std::isfinite(p.Z())) {
        throw Error("Use finite coordinates for each point.");
    }
    return p;
}

} // namespace

void sendToSlicer(const PyDocument& document, const std::string& handler) {
    auto& d = document.get();
    auto* p = dynamic_cast<doc::Document*>(&d);
    auto* a = dynamic_cast<assembly::AssemblyDocument*>(&d);
    for (const auto& h : exchange::slicers()) {
        if (h.name != q(handler)) continue;
        const auto why = exchange::sendToSlicer(p ? &p->model() : nullptr, a ? &a->model() : nullptr, h);
        if (!why.isEmpty()) fail(why);
        return;
    }
    throw Error("Choose a registered handler from slicers() or leave it empty for the system default.");
}

void defineManufacturing(py::module_& m, py::class_<PyPart, PyDocument>& part) {
    using namespace py::literals;
    m.def("slicers", [] {
        std::vector<std::string> names;
        for (const auto& h : exchange::slicers()) {
            if (!h.name.isEmpty()) names.push_back(u8(h.name));
        }
        return names;
    }, "Names of the programs this computer opens 3MF files with, for send_to_slicer(). Those that call themselves "
       "slicers come first; others can be viewers or anything else that was chosen for such a file once. An empty name selects "
       "the system default.");
    part.def("send_to_slicer", &sendToSlicer, "handler"_a = "",
             "Open the visible bodies as a temporary 3MF in a registered handler or the system default.")
        .def("insert_point_cloud", [](const PyPart& p, py::object path) {
            const auto file = pathOf(path);
            const auto scan = checked([&] { return doc::readCloud(file); });
            replace(p, scan);
            return scan->points.size();
        }, "path"_a,
        "Replace the reference scan with XYZ, PLY or ASCII PCD points in mm. Return the point count. "
        "XYZ accepts a header such as x y z nx ny nz r g b with byte colours.")
        .def("align_point_cloud", [](const PyPart& p, py::iterable pairs, int iterations) {
            const doc::AlignedScan a = checked([&] {
                doc::PointPairs picks;
                for (auto pair : pairs) {
                    auto [source, target] = pair.cast<std::pair<py::object, py::object>>();
                    picks.emplace_back(pick(source), pick(target));
                }
                return doc::alignCloud(p.part().model(), picks, iterations);
            });
            replace(p, a.scan);
            if (!a.doubt.isEmpty()) {
                warn(a.doubt);
            }
            return py::dict("rms"_a = a.rms, "mean"_a = a.mean, "max"_a = a.maximum, "outliers"_a = a.outliers,
                            "iterations"_a = a.iterations, "settled"_a = a.settled);
        }, "pairs"_a = py::tuple(), "iterations"_a = 30,
        "Fit at least three (scan XYZ, part XYZ) pairs in mm and refine against visible faces. "
        "Omit pairs to refine the current pose. Use zero iterations for the picked fit alone. Returns how well it lies: "
        "rms, mean and max in mm of up to 10,000 points without the outliers (left out of the fit), and whether it settled. "
        "Warns when the sizes or the distances say that it cannot be right.")
        .def("compare_point_cloud", [](const PyPart& p, bool sides) {
            auto c = checked([&] { return doc::compareCloud(p.part().model()); });
            for (double& d : c.distances) {
                d = sides ? d : std::abs(d);
            }
            return py::dict("max"_a = c.maximum, "mean"_a = c.mean, "rms"_a = c.rms, "outside"_a = c.outside, "inside"_a = c.inside,
                            "distances"_a = c.distances);
        }, py::kw_only(), "signed"_a = false,
        "Distances to the visible faces in scan order, their max, mean and rms in mm, and the farthest point outside the "
        "part and inside it. signed=True makes the distances inside negative.")
        .def("import_board", [](const PyPart& p, py::object outline, py::object drills) {
            const auto layer = pathOf(outline);
            const auto holes = drills.is_none() ? QString{} : pathOf(drills);
            auto sketch = checked([&] { return doc::readBoard(layer, holes); });
            QUuid id;
            p.part().transact(QStringLiteral("Import Board"), [&](auto& model) {
                id = doc::insertBoard(model, std::move(sketch));
                return true;
            });
            return PySketch{p, id};
        }, "outline"_a, "drills"_a = py::none(),
        "Import the selected Gerber outline layer and optional Excellon drills as a front-plane sketch.");
}

} // namespace bl::python
