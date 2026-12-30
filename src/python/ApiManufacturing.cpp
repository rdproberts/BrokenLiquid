#include "python/Api.h"

#include "board/GerberView.h"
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

void defineGerber(py::module_& m) {
    using namespace py::literals;
    using View = board::GerberView;
    using planar::toMm;
    const auto point = [](const std::pair<double, double>& xy) {
        if (!std::isfinite(xy.first) || !std::isfinite(xy.second) || std::abs(xy.first) > 1000 || std::abs(xy.second) > 1000)
            throw Error("Give a point on the board in millimetres.");
        return planar::Point{planar::fromMm(xy.first), planar::fromMm(xy.second)};
    };
    py::class_<View, std::shared_ptr<View>>(m, "GerberView", "Read-only Gerber and drill artwork.")
        .def_property_readonly("layers", [](const View& view) {
            py::list layers;
            for (const auto& l : view.look.layers) {
                const auto& f = view.files[l.layer];
                layers.append(py::dict("index"_a=l.layer, "file"_a=u8(f.name), "role"_a=u8(f.role),
                                       "identified_by"_a=u8(f.identifiedBy), "area"_a=f.image.area() / 1e12,
                                       "visible"_a=l.visible, "opacity"_a=l.opacity, "colour"_a=u8(l.colour.name())));
            }
            return layers;
        }, "Layers from the top with their stable indices and filled areas in square mm.")
        .def_property_readonly("warnings", [](const View& view) {
            std::vector<std::string> lines;
            for (const auto& warning : view.warnings) lines.push_back(u8(warning));
            return lines;
        }, "Unknown commands, older commands and file problems.")
        .def_property("from_below", [](const View& v) { return v.look.fromBelow; },
                      [](View& v, bool below) { v.look.fromBelow = below; }, "Look from below and reverse the order.")
        .def("layer", [](View& view, int index, std::optional<std::string> role, std::optional<bool> visible,
                         std::optional<double> opacity, std::optional<std::string> colour) {
            if (index < 0 || index >= int(view.files.size())) throw Error("Choose a layer by its index.");
            if (opacity && !(*opacity >= 0 && *opacity <= 1)) throw Error("Give an opacity from 0 to 1.");
            QColor tint;
            if (colour) {
                tint = QColor::fromString(q(*colour));
                if (!tint.isValid()) throw Error("Give a colour such as #f07135.");
            }
            if (role) checked([&] { view.assign(index, q(*role)); });
            for (auto& l : view.look.layers) {
                if (l.layer != index) continue;
                if (visible) l.visible = *visible;
                if (opacity) l.opacity = *opacity;
                if (colour) l.colour = tint;
            }
        }, "index"_a, py::kw_only(), "role"_a=py::none(), "visible"_a=py::none(), "opacity"_a=py::none(),
           "colour"_a=py::none(), "Correct a function such as Copper,Top or change how a layer is shown.")
        .def("inspect", [point](const View& view, std::pair<double, double> xy) {
            py::list hits;
            for (const auto& id : view.hits(point(xy), 0)) {
                const auto item = view.items.value(id);
                const auto size = item.bounds.high - item.bounds.low;
                hits.append(py::dict("layer"_a=item.layer, "shape"_a=u8(item.shape), "net"_a=u8(item.net),
                                     "part"_a=u8(item.part), "pin"_a=u8(item.pin),
                                     "centre"_a=py::make_tuple(toMm(item.centre.x), toMm(item.centre.y)),
                                     "size"_a=py::make_tuple(toMm(size.x), toMm(size.y))));
            }
            return hits;
        }, "at"_a, "Visible shapes at (x,y) in mm, from nearest to farthest.")
        .def("measure", [point](const View& view, std::pair<double, double> a, std::pair<double, double> b, bool centres) {
            const auto snap = [&](planar::Point p) {
                auto hits = view.hits(p, 0);
                if (hits.empty()) throw Error("Choose two places on visible shapes.");
                return view.snap(hits.front(), p, centres);
            };
            const auto d = snap(point(a)) - snap(point(b));
            return std::hypot(toMm(d.x), toMm(d.y));
        }, "first"_a, "second"_a, py::kw_only(), "centres"_a=false,
           "Distance in mm between the nearest edges at two picks, or between centres.")
        .def("highlight", [](View& v, const std::string& name) { checked([&] { v.light(q(name)); }); },
             "net"_a="", "Light a named net or clear the highlight.")
        .def("compare", [](const View& v, const View& other) {
            return checked([&] { return board::compareGerber(v, other); });
        }, "other"_a, "A new view of additions in green, removals in red and what both have in grey.")
        .def("picture", [](const View& v, const py::object& path, double scale) {
            checked([&] { v.picture(outputPath(path), scale); });
        }, "path"_a, py::kw_only(), "pixels_per_mm"_a=20., "Save a true-size SVG or PNG of the visible layers.");
    m.def("gerber", [](const py::object& paths) {
        QStringList names;
        if (py::isinstance<py::list>(paths) || py::isinstance<py::tuple>(paths)) {
            for (auto path : paths) names << pathOf(path);
        } else names << pathOf(paths);
        return checked([&] { return board::openGerber(names); });
    }, "paths"_a, "Read a file, folder, ZIP or list of Gerber and drill files as a GerberView.");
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
    defineGerber(m);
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
