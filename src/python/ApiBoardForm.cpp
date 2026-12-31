#include "python/Api.h"

#include "board/FormEdit.h"
#include "board/SolidDocument.h"
#include "doc/EdgeProjection.h"
#include "sketch/Sketch.h"

#include <algorithm>

// The outline of a circuit board, its holes and its keep-outs. All of them are sketches, so the functions of a part's
// sketches work on them.
namespace bl::python {
namespace {

using namespace py::literals;
using planar::Point;

planar::Length lengthFrom(double mm, const char* what) {
    if (!(std::abs(finite(mm, what)) <= planar::toMm(planar::kLimit))) {
        fail(QStringLiteral("%1 is too large.").arg(QLatin1String(what)));
    }
    return planar::fromMm(mm);
}

PyPart formOf(const PyBoard& b) { return PyPart{{&b.board().form()}}; }

struct PyBoardHole {
    PyBoard board;
    QUuid id;

    const board::BoardHole& get() const {
        const auto shape = board.board().design().form.shape;
        const board::BoardHole* hole = shape ? shape->hole(id) : nullptr;
        if (!hole) {
            throw Error("It has been deleted.");
        }
        return *hole;
    }
    void change(const board::HoleChange& change) const {
        get();
        QString why;
        if (!board::changeHoles(board.board(), {{id, change}}, &why) && !why.isEmpty()) {
            fail(why);
        }
    }
};

struct PyKeepOut {
    PyBoard board;
    QUuid id;

    const board::KeepOut& get() const {
        const board::KeepOut* k = board.board().design().layout.keepOuts.find(id);
        if (!k) {
            throw Error("It has been deleted.");
        }
        return *k;
    }
    void edit(const std::function<void(board::KeepOut&)>& change) const {
        board::KeepOut k = get();
        change(k);
        QString why;
        if (board::putKeepOut(board.board(), k, nullptr, &why).isNull()) {
            fail(why);
        }
    }
};

QString sideFrom(const std::string& side) {
    if (side != "both" && side != "top" && side != "bottom") {
        throw Error("side is \"top\", \"bottom\" or \"both\".");
    }
    return q(side);
}
QList<board::Layer> layersFrom(const PyBoard& b, const std::vector<std::string>& names) {
    QList<board::Layer> layers;
    for (const std::string& name : names) {
        const auto layer = board::layer(name);
        if (!layer || board::copperIndex(b.board().design().layout.stack, *layer) < 0) {
            fail(QStringLiteral("This board has no copper called %1: see copper_layers.").arg(q(name)));
        }
        layers << *layer;
    }
    return layers;
}

// What an outline may be made from.
board::FormStart startFrom(const py::object& source) {
    if (source.is_none()) {
        return {.sketch = std::make_shared<sketch::Sketch>()};
    }
    if (py::isinstance<PySketch>(source)) {
        return board::formFromSketch(source.cast<PySketch>().get().sketch);
    }
    if (py::isinstance<PyFace>(source)) {
        const sketch::Sketch outline = doc::outlineOf(source.cast<PyFace>().shape);
        if (outline.curves().empty()) {
            throw Error("Choose a flat face: its edges become the outline.");
        }
        return board::formFromSketch(outline);
    }
    if (py::isinstance<py::list>(source) || py::isinstance<py::tuple>(source)) {
        const auto places = source.cast<std::vector<std::vector<double>>>();
        if (places.size() < 3) {
            throw Error("An outline needs three corners or more.");
        }
        sketch::Sketch lines;
        std::vector<sketch::Id> ids;
        for (std::size_t i = 0; i < places.size(); ++i) {
            const auto &a = places[i], &b = places[(i + 1) % places.size()];
            if (a.size() != 2 || b.size() != 2) {
                throw Error("A corner needs two numbers: (x, y) in mm.");
            }
            for (const double x : a) {
                lengthFrom(x, "A coordinate");
            }
            ids.push_back(lines.addLine(a[0], a[1], b[0], b[1]));
        }
        for (std::size_t i = 0; i < ids.size(); ++i) {
            lines.addRelation(sketch::ConstraintType::Coincident, {lines.curve(ids[i])->p2, lines.curve(ids[(i + 1) % ids.size()])->p1});
        }
        return board::formFromSketch(std::move(lines));
    }
    return board::formFromFile(pathOf(source));
}
void tell(const board::FormStart& start) {
    for (const QString& note : start.notes) {
        py::module_::import("warnings").attr("warn")(u8(note), py::arg("stacklevel") = 2);
    }
}

PySketch outlineOf(const PyBoard& b) { return {formOf(b), b.board().design().form.outline}; }

PySketch setOutline(const PyBoard& b, const py::object& source) {
    const board::FormStart start = startFrom(source);
    if (!start.sketch) {
        fail(start.error);
    }
    QString why;
    if (!board::startForm(b.board(), QStringLiteral("Outline"), start, &why) && !why.isEmpty()) {
        fail(why);
    }
    tell(start);
    return outlineOf(b);
}

PySketch rectangle(const PyBoard& b, double width, double height, double radius, double hole, std::optional<double> inset) {
    board::RectangleForm form{lengthFrom(width, "The width"), lengthFrom(height, "The height"), lengthFrom(radius, "The radius"), lengthFrom(hole, "The hole")};
    form.inset = inset ? lengthFrom(*inset, "The inset") : std::max(form.radius, form.hole);
    if (const QString why = board::problemWith(form); !why.isEmpty()) {
        fail(why);
    }
    QString why;
    if (!board::startForm(b.board(), QStringLiteral("Outline"), {.sketch = std::make_shared<sketch::Sketch>(board::rectangleOf(form))}, &why) && !why.isEmpty()) {
        fail(why);
    }
    return outlineOf(b);
}

PyKeepOut addKeepOut(const PyBoard& b, const py::object& outline, const std::string& name, bool tracks, bool vias, bool areas, bool parts,
                     const std::string& side, const std::optional<std::vector<std::string>>& layers, double height) {
    const board::FormStart start = startFrom(outline);
    if (!start.sketch) {
        fail(start.error);
    }
    board::KeepOut k{.name = q(name).trimmed(), .tracks = tracks, .vias = vias, .areas = areas, .parts = parts, .height = lengthFrom(height, "The height")};
    if (layers) {
        k.layers = layersFrom(b, *layers);
    } else {
        board::setSide(k, sideFrom(side));
    }
    QString why;
    const QUuid id = board::putKeepOut(b.board(), k, start.sketch, &why);
    if (id.isNull()) {
        fail(why);
    }
    tell(start);
    return {b, id};
}

void remove(const PyBoard& b, const QUuid& id) {
    QString why;
    if (!board::removeFromForm(b.board(), {id}, &why)) {
        fail(why.isEmpty() ? QStringLiteral("It could not be deleted.") : why);
    }
}

} // namespace

void defineBoardForm(py::module_& m, py::class_<PyBoard, PyDocument>& board) {
    py::class_<PyBoardHole> hole(m, "BoardHole", "A hole of the board itself, such as one for a screw: a circle or a slot in the outline.");
    hole.def_property("name", [](const PyBoardHole& h) { return u8(h.get().name); }, [](const PyBoardHole& h, const std::string& name) { h.change({.name = q(name)}); })
        .def_property("size", [](const PyBoardHole& h) { return planar::toMm(h.get().size); },
                      [](const PyBoardHole& h, double size) { h.change({.size = lengthFrom(size, "The size")}); },
                      "Its diameter in mm, or how wide a slot is. A dimension in the outline that sets it changes with it.")
        .def_property("plated", [](const PyBoardHole& h) { return h.get().plated; }, [](const PyBoardHole& h, bool on) { h.change({.plated = on}); },
                      "Whether there is copper on its wall.")
        .def_property_readonly("at", [](const PyBoardHole& h) {
            const board::BoardHole& hole = h.get();
            return py::make_tuple(planar::toMm(hole.from.x + hole.to.x) / 2, planar::toMm(hole.from.y + hole.to.y) / 2);
        }, "Its middle: (x, y) in mm.")
        .def_property_readonly("ends", [](const PyBoardHole& h) { return py::make_tuple(mm(h.get().from), mm(h.get().to)); },
                               "Between which places the tool goes for a slot. For a round hole both are its middle.")
        .def("remove", [](const PyBoardHole& h) { h.get(); remove(h.board, h.id); }, "Takes its lines out of the outline.")
        .def("__repr__", [](const PyBoardHole& h) { return "<BoardHole " + u8(h.get().name) + ">"; })
        .def("__eq__", [](const PyBoardHole& a, const PyBoardHole& b) { return a.board == b.board && a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyBoardHole& h) { return qHash(h.id); });

    py::class_<PyKeepOut> keepOut(m, "BoardKeepOut", "A part of the board where some things may not be, or parts only up to a height.");
    const auto flag = [&](const char* name, bool board::KeepOut::*what, const char* doc) {
        keepOut.def_property(name, [what](const PyKeepOut& k) { return k.get().*what; }, [what](const PyKeepOut& k, bool on) { k.edit([&](board::KeepOut& now) { now.*what = on; }); }, doc);
    };
    flag("tracks", &board::KeepOut::tracks, "Whether tracks are kept out.");
    flag("vias", &board::KeepOut::vias, "Whether vias are kept out.");
    flag("areas", &board::KeepOut::areas, "Whether copper areas are kept out.");
    flag("parts", &board::KeepOut::parts, "Whether parts are kept out. See `height`.");
    flag("locked", &board::KeepOut::locked, "Whether the window leaves it as it is.");
    keepOut.def_property_readonly("sketch", [](const PyKeepOut& k) { k.get(); return PySketch{formOf(k.board), k.id}; },
                                  "Its lines, to be drawn and dimensioned with the functions of a sketch.")
        .def_property("name", [](const PyKeepOut& k) { return u8(k.get().name); },
                      [](const PyKeepOut& k, const std::string& name) {
                          if (q(name).trimmed().isEmpty()) {
                              throw Error("A keep-out needs a name.");
                          }
                          k.edit([&](board::KeepOut& now) { now.name = q(name).trimmed(); });
                      },
                      "Also the name of its sketch. When another sketch has it, it gets a number.")
        .def_property("side", [](const PyKeepOut& k) { return u8(board::sideOf(k.get())); },
                      [](const PyKeepOut& k, const std::string& side) { k.edit([&](board::KeepOut& now) { board::setSide(now, sideFrom(side)); }); },
                      "\"top\", \"bottom\" or \"both\"; \"inner\" when it is only for layers inside the board.")
        .def_property("layers", [](const PyKeepOut& k) {
            std::vector<std::string> names;
            for (const board::Layer& l : k.get().layers) {
                names.push_back(board::keyOf(l));
            }
            return names;
        }, [](const PyKeepOut& k, const std::vector<std::string>& names) {
            const QList<board::Layer> layers = layersFrom(k.board, names);
            k.edit([&](board::KeepOut& now) { now.layers = layers; });
        }, "The copper it is for; the outer layers also stand for their side of the board. An empty list: all of it.")
        .def_property("height", [](const PyKeepOut& k) { return planar::toMm(k.get().height); },
                      [](const PyKeepOut& k, double height) { k.edit([&](board::KeepOut& now) { now.height = lengthFrom(height, "The height"); }); },
                      "Parts up to this height in mm may stand there after all. 0: none.")
        .def_property_readonly("outline", [](const PyKeepOut& k) {
            std::vector<py::tuple> corners;
            for (const Point& p : k.get().outline) {
                corners.push_back(mm(p));
            }
            return corners;
        }, "Its corners as worked out from the sketch, with arcs in short straight pieces. Empty while the sketch does not close.")
        .def("remove", [](const PyKeepOut& k) { k.get(); remove(k.board, k.id); }, "Takes it and its sketch off the board.")
        .def("__repr__", [](const PyKeepOut& k) { return "<BoardKeepOut " + u8(k.get().name) + ">"; })
        .def("__eq__", [](const PyKeepOut& a, const PyKeepOut& b) { return a.board == b.board && a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyKeepOut& k) { return qHash(k.id); });

    board.def_property_readonly("outline", [](const PyBoard& b) -> std::optional<PySketch> {
             return b.board().design().form.outline.isNull() ? std::nullopt : std::optional(outlineOf(b));
         }, "The sketch with the edge of the board, its cut-outs and its holes, or None. Draw and dimension it with the functions of a "
            "sketch: the outer closed line is the edge, circles and slots in it are holes, other closed lines cut-outs.")
        .def("set_outline", &setOutline, "source"_a = py::none(),
             "Gives the board another outline and returns its sketch. source: a sketch or a flat face of a part, a list of corners "
             "(x, y) in mm, the path of a DXF file or of a board file, whose keep-outs come along; None: an empty sketch to draw in. "
             "Holes at the same place keep their names.")
        .def("set_rectangle", &rectangle, "width"_a, "height"_a, py::kw_only(), "radius"_a = 0.0, "hole"_a = 0.0, "inset"_a = py::none(),
             "Gives the board a rectangle as its outline, its lower left corner at (0, 0), and returns the sketch, all dimensioned. "
             "radius: of the corners; hole: the diameter of a hole in each corner, inset mm from both edges.")
        .def_property_readonly("form", &formOf,
                               "The sketches of the board as a part, for its equations, dimensions and links: "
                               "board.form.set_value(\"Outline.D1\", 60), board.form.equations = {...}. It takes no solids.")
        .def_property_readonly("solid", [](const PyBoard& b) {
            b.board().solid().follow();
            return PyPart{{&b.board().solid()}};
        }, "The board in 3D as a part, to measure, picture, or look at: its bodies, faces and what stands where. The circuit, the outline "
           "and the layout make it, so it cannot be changed itself. In an assembly insert the saved board like a part.")
        .def_property_readonly("outline_points", [](const PyBoard& b) {
            std::vector<std::vector<py::tuple>> rings;
            if (const auto shape = b.board().design().form.shape; shape && !shape->board.empty()) {
                for (const board::FormLoop& loop : shape->loops) {
                    if (loop.kind != board::FormLoop::Kind::Hole) {
                        auto& ring = rings.emplace_back();
                        for (const Point p : loop.ring) {
                            ring.push_back(mm(p));
                        }
                    }
                }
            }
            return rings;
        }, "The edge of the board and then its cut-outs, as lists of corners (x, y) in mm to the nanometre: arcs as short straight "
           "pieces within half a micrometre, the same on every computer. Empty while the edge does not close.")
        .def_property_readonly("holes", [](const PyBoard& b) {
            std::vector<PyBoardHole> all;
            if (const auto shape = b.board().design().form.shape) {
                for (const board::BoardHole& hole : shape->holes) {
                    all.push_back({b, hole.id});
                }
            }
            return all;
        }, "The holes in the outline, in the order they were drawn.")
        .def("hole", [](const PyBoard& b, const std::string& name) -> PyBoardHole {
            if (const auto shape = b.board().design().form.shape) {
                for (const board::BoardHole& hole : shape->holes) {
                    if (hole.name == q(name)) {
                        return {b, hole.id};
                    }
                }
            }
            fail(QStringLiteral("There is no hole called %1.").arg(q(name)));
        }, "name"_a)
        .def("add_keep_out", &addKeepOut, "outline"_a = py::none(), py::kw_only(), "name"_a = "", "tracks"_a = true, "vias"_a = true, "areas"_a = true,
             "parts"_a = true, "side"_a = "both", "layers"_a = py::none(), "height"_a = 0.0,
             "Adds a keep-out with its lines from anything set_outline() takes, and what it keeps out there. With height, parts up to "
             "that many mm may stand there: for a height limit alone give tracks=False, vias=False, areas=False. layers: for only some "
             "of copper_layers.")
        .def_property_readonly("keep_outs", [](const PyBoard& b) {
            std::vector<PyKeepOut> all;
            if (const auto& sketches = b.board().design().form.sketches) { // in the order they were drawn
                for (const doc::SketchFeature& s : sketches->sketches) {
                    if (b.board().design().layout.keepOuts.contains(s.id)) {
                        all.push_back({b, s.id});
                    }
                }
            }
            return all;
        })
        .def_property_readonly("outside", [](const PyBoard& b) {
            std::vector<std::string> all;
            for (const board::Finding& f : board::outsideFindings(b.board().design(), b.board().outside())) {
                all.push_back(u8(f.text));
            }
            return all;
        }, "What is not wholly on the board any more, in words: parts by their pads, tracks and vias.");
}

} // namespace bl::python
