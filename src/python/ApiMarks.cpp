#include "python/ApiLayout.h"

#include "board/Marks.h"

namespace bl::python {
namespace {
using namespace py::literals;
using PyMark = PyItem<board::Drawing, &board::Layout::drawings>;

board::Layer layerOf(const std::string& word) {
    auto l = board::layer(word);
    if (!l)
        throw Error("There is no layer \"" + word + "\". Layers are called top-silkscreen, bottom-copper, inner-1, top-mask, top-notes.");
    return *l;
}

template <class F> auto marking(F fn) {
    try {
        return fn();
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
}

PyMark put(const PyBoard& board, board::Print print, bool negative = false) {
    QUuid id;
    return marking([&] {
        board.board().transact("Board Mark", [&](board::Design& d) {
            id = board::putMark(d, std::move(print), negative);
            return true;
        });
        return PyMark{board, id};
    });
}

PyMark text(const PyBoard& b, const std::string& words, py::object at, const std::string& on, double height,
            double thickness, double angle, const std::string& font, bool negative) {
    return put(
        b,
        {layerOf(on), board::PrintText{onBoard(at), q(words), sizeOf(height, "Height"),
                                       sizeOf(thickness, "Thickness"), finite(angle, "Angle"), q(font)}},
        negative);
}
} // namespace

void defineMarks(py::module_& m, py::class_<PyBoard, PyDocument>& cls) {
    using namespace py::literals;
    py::class_<PyMark> mark(m, "BoardMark", "A text, a logo or another drawing on a board.");
    defineItem(mark, "Takes it off the board.");
    mark.def_property_readonly("layer", [](const PyMark& p) { return board::keyOf(p.get().print.layer); })
        .def_property_readonly(
            "text",
            [](const PyMark& p) {
                const auto* t = std::get_if<board::PrintText>(&p.get().print.shape);
                return t ? u8(t->displayed.isNull() ? t->text : t->displayed) : std::string{};
            },
            "Its words, with the fields filled in. Empty: it is no text.")
        .def_property_readonly(
            "area", [](const PyMark& p) { return board::areaOf(p.get().print).area() / 1e12; },
            "What is printed of it, in square mm.")
        .def_property_readonly(
            "negative", [](const PyMark& p) { return p.get().negative; },
            "Whether it is cut out of the copper areas of its layer.");

    cls.def_property_readonly("marks", &PyMark::all, "The texts, logos and other drawings on the board.")
        .def("add_text", &text, "text"_a, "at"_a, py::kw_only(), "layer"_a = "top-silkscreen",
             "height"_a = 1.0, "thickness"_a = 0.15, "angle"_a = 0.0, "font"_a = "stroke",
             "negative"_a = false,
             "Puts a text on a layer of the board, with its middle at (x, y). It is mirrored by itself on the "
             "bottom. `font`: \"stroke\" for letters drawn with a pen `thickness` wide, or the name of a font of "
             "this computer. {name}, {revision}, {date} and {layer} in it fill themselves in. `negative`: on "
             "copper, it is cut out of the copper areas.")
        .def(
            "add_logo",
            [](const PyBoard& b, const std::string& file, py::object at, double width,
               const std::string& layer, double angle, bool negative, std::optional<double> minimum) {
                return marking([&] {
                    const auto on = layerOf(layer);
                    const auto limit = board::lineMinimum(b.board().design(), on);
                    auto logo = board::readLogo(q(file), on, onBoard(at), sizeOf(width, "Width"),
                                                finite(angle, "Angle"),
                                                minimum ? sizeOf(*minimum, "Minimum", 0) : limit);
                    return py::make_tuple(put(b, logo.print, negative), planar::toMm(logo.thinnest),
                                          u8(logo.warning));
                });
            },
            "file"_a, "at"_a, "width"_a, py::kw_only(), "layer"_a = "top-silkscreen", "angle"_a = 0.0,
            "negative"_a = false, "minimum"_a = py::none(),
            "Puts a logo on the board: closed shapes from an SVG or DXF file, or what is dark in a picture, "
            "made `width` mm wide. Returns the mark, about how thin its thinnest line is, and a warning, empty "
            "when that is not less than `minimum`, or than the rules of the board ask for.")
        .def(
            "arrange_labels",
            [](const PyBoard& b, double height, double thickness, double angle, bool values) {
                return marking([&] {
                    board::ArrangedLabels done;
                    b.board().transact("Arrange Labels", [&](board::Design& d) {
                        done = board::arrangeLabels(d, {sizeOf(height, "Height"), sizeOf(thickness, "Thickness"),
                                                        finite(angle, "Angle"), values});
                        return done.placed > 0;
                    });
                    std::vector<std::string> without;
                    for (const QString& name : done.without)
                        without.push_back(u8(name));
                    return py::make_tuple(done.placed, without);
                });
            },
            py::kw_only(), "height"_a = 1.0, "thickness"_a = 0.15, "angle"_a = 0.0, "values"_a = true,
            "Puts the references of all parts that are not locked, and their values, beside them: turned the "
            "same way, off pads, holes, parts and each other. Returns how many labels that are, and the "
            "references of the parts for which there is no room and that stay as they were.")
        .def(
            "alignment_marks",
            [](const PyBoard& b, py::list points, double diameter, double ring, bool bottom) {
                QList<planar::Point> centres;
                for (auto p : points)
                    centres << onBoard(p);
                marking([&] {
                    b.board().transact("Alignment Marks", [&](board::Design& d) {
                        board::alignmentDots(d, centres, sizeOf(diameter, "Diameter"), sizeOf(ring, "Ring"),
                                             bottom);
                        return true;
                    });
                });
            },
            "points"_a, "diameter"_a, "ring"_a, py::kw_only(), "bottom"_a = false,
            "Puts three alignment marks on one side: round copper with a ring round it that is free of copper and "
            "mask.")
        .def(
            "tooling_hole",
            [](const PyBoard& b, py::object at, double diameter) {
                marking([&] { board::toolingHole(b.board(), onBoard(at), sizeOf(diameter, "Diameter")); });
            },
            "at"_a, "diameter"_a, "Adds a hole without copper to the sketch of the outline.")
        .def(
            "mark_table",
            [](const PyBoard& b, const std::string& kind, py::object at, double height, double thickness) {
                if (kind != "layers" && kind != "drills")
                    throw Error("A table is of the \"layers\" or of the \"drills\".");
                return text(b, "{" + kind + "}", at, "top-notes", height, thickness, 0, "stroke", false);
            },
            "kind"_a, "at"_a, py::kw_only(), "height"_a = 1.0, "thickness"_a = 0.15,
            "Puts a table of the \"layers\" or the \"drills\" on the notes layer. It follows the board.")
        .def(
            "outline_dimensions",
            [](const PyBoard& b, py::object at, double height, double thickness) {
                const auto p = onBoard(at);
                marking([&] {
                    b.board().transact("Outline Dimensions", [&](board::Design& d) {
                        board::outlineDimensions(d, p, sizeOf(height, "Height"),
                                                 sizeOf(thickness, "Thickness"));
                        return true;
                    });
                });
            },
            "at"_a, py::kw_only(), "height"_a = 1.0, "thickness"_a = 0.15,
            "Writes the width of the board at this y, and its depth at this x, on the notes layer. They follow the "
            "outline.");
}
} // namespace bl::python
