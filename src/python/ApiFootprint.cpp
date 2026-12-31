#include "python/Api.h"

#include "board/FootprintEdit.h"
#include "electrical/Json.h"

namespace bl::python {
namespace {

using namespace py::literals;
using namespace electrical::files;
using board::Footprint;
using board::FootprintEdit;
using board::Pad;

template <class F> auto edit(F work) {
    try {
        return work();
    } catch (const py::error_already_set&) {
        throw;
    } catch (const std::exception& e) {
        fail(QString::fromUtf8(e.what()));
    }
}

json dataOf(const py::handle& value) {
    return json::parse(
        py::module_::import("json").attr("dumps")(value, "allow_nan"_a = false).cast<std::string>());
}

py::object asObject(const json& data) {
    return py::module_::import("json").attr("loads")(data.dump());
}

planar::Point pointOf(const py::object& p) {
    return point(dataOf(p), 500 * planar::kPerMm);
}

Pad padOf(const py::dict& input) {
    auto p = dataOf(input);
    if (!p.contains("at"))
        p["at"] = {0, 0};
    return board::footprintFrom(
               {{"name", "Pad"}, {"schema", board::kFootprintSchema}, {"pads", json::array({p})}})
        .pads.front();
}

void pattern(FootprintEdit& d, const py::dict& pad, int columns, int rows, const py::object& pitch,
             const py::object& centre, double sweep, const std::string& prefix, int start, int step,
             bool snake) {
    edit([&] {
        board::PadPattern p{columns, rows, pointOf(pitch)};
        if (!centre.is_none())
            p.centre = pointOf(centre);
        p.sweep = sweep;
        p.prefix = q(prefix);
        p.start = start;
        p.step = step;
        p.snake = snake;
        d.pattern(padOf(pad), p);
    });
}

} // namespace

void defineFootprint(py::module_& m) {
    py::class_<FootprintEdit> fp(m, "Footprint",
                                 "A working copy, in mm. Pad indices count from zero in drawing order. Pass "
                                 ".drawing to board.add_footprint or LibraryPart.add_footprint.");
    fp.def(py::init([](const std::string& name) { return edit([&] { return FootprintEdit(q(name)); }); }),
           "name"_a)
        .def_property(
            "drawing", [](const FootprintEdit& d) { return asObject(board::toJson(d.drawing())); },
            [](FootprintEdit& d, const py::dict& data) {
                edit([&] { d.change([&](Footprint& f) { f = board::footprintFrom(dataOf(data)); }); });
            },
            "A dictionary like a footprint file. Assign the changed copy to edit any item, including prints, "
            "courtyard, pinOne and body (offset and turn are triples).")
        .def_property(
            "symbol", [](const FootprintEdit& d) { return u8(d.work().symbol); },
            [](FootprintEdit& d, const std::string& name) {
                edit([&] {
                    auto next = d.work();
                    next.symbol = q(name);
                    d.set(std::move(next));
                });
            },
            "The standard symbol to check against the pads.")
        .def_property_readonly(
            "problems",
            [](const FootprintEdit& d) {
                std::vector<std::string> out;
                for (const auto& problem : d.problems())
                    out.push_back(u8(problem));
                return out;
            },
            "What the live check found, including pins without pads.")
        .def_property_readonly(
            "detached", [](const FootprintEdit& d) { return d.work().detached; },
            "A change has broken the link to the package dimensions.")
        .def_property_readonly(
            "package",
            [](const FootprintEdit& d) -> py::object {
                return d.work().package ? asObject(board::toJson(*d.work().package)) : py::none();
            },
            "The original package dimensions for the body, or None.")
        .def(
            "generate",
            [](FootprintEdit& d, const py::dict& package) {
                edit([&] { d.generate(board::packageFrom(dataOf(package))); });
            },
            "package"_a, "Start again from package dimensions as in LibraryPart.add_footprint.")
        .def(
            "pad",
            [](FootprintEdit& d, const py::dict& pad, const py::object& sketch) {
                edit([&] {
                    auto copy = py::dict(pad.attr("copy")());
                    if (!sketch.is_none()) {
                        json points = json::array();
                        for (auto p : board::padOutline(sketch.cast<PySketch>().get().sketch))
                            points.push_back(electrical::files::mm(p));
                        copy["shape"] = "polygon";
                        copy["outline"] = asObject(points);
                    }
                    d.change([&](Footprint& f) { f.pads.append(padOf(copy)); });
                });
            },
            "pad"_a, py::kw_only(), "sketch"_a = py::none(),
            "Add one pad. Give number, at, shape and size or a polygon outline relative to at. Optional hole "
            "is a diameter or slot (width, height), plated is a bool. mask and paste take expansion per side "
            "or False. A closed sketch supplies the polygon.")
        .def("pattern", &pattern, "pad"_a, "columns"_a, py::kw_only(), "rows"_a = 1,
             "pitch"_a = py::make_tuple(0, 0), "centre"_a = py::none(), "sweep"_a = 360., "prefix"_a = "",
             "start"_a = 1, "step"_a = 1, "snake"_a = false,
             "Place a row or grid from the first pad with pitch (dx, dy). snake reverses alternate rows. "
             "With centre, turn the pad round it instead. A partial sweep in degrees includes both ends.")
        .def(
            "renumber",
            [](FootprintEdit& d, const std::vector<int>& indices, const std::string& prefix, int start,
               int step) {
                edit([&] { d.number({indices.begin(), indices.end()}, q(prefix), start, step); });
            },
            "indices"_a, py::kw_only(), "prefix"_a = "", "start"_a = 1, "step"_a = 1,
            "Number the pads in the order given.")
        .def(
            "copy",
            [](FootprintEdit& d, const std::vector<int>& indices, const py::object& by, bool mx, bool my) {
                edit([&] { d.copy({indices.begin(), indices.end()}, pointOf(by), mx, my); });
            },
            "indices"_a, "by"_a, py::kw_only(), "mirror_x"_a = false, "mirror_y"_a = false,
            "Copy by (dx, dy) after reversing X or Y about the origin. Numbered pads get free numbers.")
        .def(
            "distance",
            [](FootprintEdit& d, int first, int second, const std::optional<double>& distance) {
                return edit([&] {
                    if (distance)
                        d.dimension(first, second, *distance);
                    return d.measure(first, second);
                });
            },
            "first"_a, "second"_a, "distance"_a = py::none(),
            "Read a centre distance, or set it by moving the second pad along the line of centres.")
        .def(
            "opening_area",
            [](const FootprintEdit& d, int index, const std::string& layer) {
                return edit([&] {
                    if (layer != "mask" && layer != "paste")
                        throw Error("Choose mask or paste.");
                    return board::padOpening(d.pad(index), layer == "mask" ? board::LayerKind::Mask
                                                                           : board::LayerKind::Paste)
                               .area() /
                           1e12;
                });
            },
            "index"_a, "layer"_a = "mask", "Area of a pad's mask or paste opening in square mm.")
        .def(
            "draw",
            [](FootprintEdit& d, const py::dict& item) {
                edit([&] {
                    d.change([&](Footprint& f) {
                        f.prints.append(board::printFrom(dataOf(item), 500 * planar::kPerMm));
                    });
                });
            },
            "item"_a,
            "Add a print on a layer: line (two ends), arc (centre with radius, from and sweep), area "
            "(vertices), or text (with at and height). Give width for strokes.")
        .def("undo", &FootprintEdit::undo, "Undo one edit, returning False if there was none.")
        .def("redo", &FootprintEdit::redo, "Repeat one undone edit.")
        .def(
            "save",
            [](const FootprintEdit& d, const py::object& path) { edit([&] { d.save(pathOf(path)); }); },
            "path"_a, "Write a footprint file with the original package if present.")
        .def(
            "open", [](FootprintEdit& d, const py::object& path) { edit([&] { d.open(pathOf(path)); }); },
            "path"_a, "Read a footprint file as one undoable change.");
}
} // namespace bl::python
