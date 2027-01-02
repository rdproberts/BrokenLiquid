#include "python/ApiLayout.h"

#include "board/CopperFill.h"
#include "board/FactoryFiles.h"
#include "board/FitCheck.h"

#include "board/HandRoute.h"

#include <nlohmann/json.hpp>

// The layout of a circuit board: where its parts stand, and the copper between them.
namespace bl::python {
namespace {

using namespace py::literals;
using board::Layout;
using planar::Point;

using PyPlacement = PyItem<board::Placement, &Layout::placements>;
using PyTrack = PyItem<board::Track, &Layout::tracks>;
using PyVia = PyItem<board::Via, &Layout::vias>;

struct PyPad { // as it was when asked for
    std::string number, net;
    py::tuple at;
    std::string side;
};
struct PyOpenLine {
    std::string net;
    py::tuple start, end;
    double length = 0.0;
};

bool bottomFrom(const std::string& side) {
    if (side != "top" && side != "bottom") {
        throw Error("side is \"top\" or \"bottom\".");
    }
    return side == "bottom";
}

std::string referenceOf(const PyPlacement& p) {
    return u8(board::referenceOf(p.board.board().design(), p.get()));
}

board::PartUse partCalled(const PyBoard& b, const std::string& reference) {
    const board::Circuit& circuit = b.board().circuit();
    for (const board::PartUse& use : board::usesOf(circuit)) {
        if (board::referenceOf(circuit, *use.component, use.path) == q(reference)) {
            return use;
        }
    }
    fail(QStringLiteral("There is no component called %1.").arg(q(reference)));
}
std::optional<PyPlacement> placementOf(const PyBoard& b, const board::PartUse& use) {
    for (const board::Placement& p : b.board().design().layout.placements) {
        if (p.component == use.component->id && p.path == use.path) {
            return PyPlacement{b, p.id};
        }
    }
    return std::nullopt;
}

PyPlacement place(const PyBoard& b, const std::string& reference, const py::object& at, double angle, const std::string& side) {
    const board::PartUse use = partCalled(b, reference);
    const auto& footprints = b.board().design().footprints;
    if (!footprints.contains(use.component->footprint)) {
        fail(use.component->footprint.isEmpty()
                 ? QStringLiteral("%1 has no footprint: set component.footprint to one of board.footprints.").arg(q(reference))
                 : QStringLiteral("The board has no footprint called %1: see add_footprint().").arg(use.component->footprint));
    }
    board::Placement placed{.id = QUuid::createUuid(), .path = use.path, .component = use.component->id};
    if (const auto now = placementOf(b, use)) {
        placed = now->get();
    }
    placed.place = {onBoard(at), board::turnOf(finite(angle, "The angle")), bottomFrom(side)};
    b.board().transact(QStringLiteral("Place %1").arg(q(reference)), [&](board::Design& design) {
        design.layout.placements.put(placed);
        return true;
    });
    return {b, placed.id};
}

void commitCopper(const PyBoard& b, board::RouteEdit& edit, bool check, const char* label) {
    board::checkEdit(b.board(), edit, check);
    if (!edit.problem.isEmpty()) fail(edit.problem);
    if (edit.empty()) return;
    b.board().transact(QString::fromLatin1(label), [&](board::Design& next) {
        edit.apply(next);
        return true;
    });
}

std::vector<PyTrack> track(const PyBoard& b, const std::string& net, const std::vector<py::object>& points, const std::string& layer,
                           std::optional<double> width, const py::object& over, const std::string& style, bool diagonalFirst,
                           bool check, bool stop, bool replace) {
    if (points.size() < 2) {
        throw Error("A track needs two places or more.");
    }
    const board::Net wire = netCalled(b, net);
    board::Track piece{.net = wire.id, .layer = copperCalled(b, layer)};
    const auto& design = b.board().design();
    const board::Scope scope{design.circuit.classes.of(wire), {}, piece.layer};
    piece.width = width ? sizeOf(*width, "The width") : design.rules.find(board::Rule::TrackWidth, scope)->value;
    if (!over.is_none()) {
        if (points.size() != 2) {
            throw Error("An arc has two ends: give two places, and the third on its way as over.");
        }
        piece.over = onBoard(over);
    }
    using board::PathStyle;
    if (style != "direct" && style != "45" && style != "rounded")
        throw Error("Choose direct, 45 or rounded for the track style.");
    if (piece.over && style != "direct") throw Error("Use over with the direct style.");
    const auto mode = style == "45" ? PathStyle::Octilinear : style == "rounded" ? PathStyle::Rounded : PathStyle::Direct;
    const auto& rules = b.board().check();
    board::RouteEdit edit;
    for (std::size_t i = 1; i < points.size(); ++i) {
        piece.from = onBoard(points[i - 1]);
        piece.to = onBoard(points[i]);
        const auto result = board::stroke(rules, piece, mode, diagonalFirst, check);
        edit.tracks.insert(edit.tracks.end(), result.tracks.begin(), result.tracks.end());
        if (result.end != piece.to) {
            if (!stop) fail(result.by ? board::reasonOf(*result.by) : QStringLiteral("The arc goes too far out."));
            break;
        }
    }
    std::vector<PyTrack> all;
    for (const board::Track& t : edit.tracks) {
        all.push_back({b, t.id});
    }
    if (replace) board::replaceRun(design, edit);
    commitCopper(b, edit, check, "Track");
    return all;
}

PyVia via(const PyBoard& b, const std::string& net, const py::object& at, std::optional<double> size,
          std::optional<double> hole, bool check) {
    const board::Net wire = netCalled(b, net);
    board::Via v{.id = QUuid::createUuid(), .net = wire.id, .at = onBoard(at)};
    const auto& design = b.board().design();
    const board::Scope scope{design.circuit.classes.of(wire), {}, board::Layer{}};
    v.size = size ? sizeOf(*size, "The size") : design.rules.find(board::Rule::ViaDiameter, scope)->value;
    v.hole = hole ? sizeOf(*hole, "The hole") : design.rules.find(board::Rule::ViaHole, scope)->value;
    if (v.hole >= v.size) {
        throw Error("The hole leaves no copper: it has to be smaller than the size.");
    }
    board::RouteEdit edit;
    edit.vias.push_back(v);
    commitCopper(b, edit, check, "Via");
    return {b, v.id};
}

std::string addFootprint(const PyBoard& b, const py::dict& data) {
    board::Footprint footprint;
    try {
        nlohmann::json j = nlohmann::json::parse(py::module_::import("json").attr("dumps")(data, "allow_nan"_a = false).cast<std::string>());
        if (!j.contains("schema")) {
            j["schema"] = board::kFootprintSchema;
        }
        footprint = board::footprintFrom(j);
    } catch (const py::error_already_set&) {
        throw;
    } catch (const std::exception& e) {
        fail(QStringLiteral("The footprint cannot be used: %1.").arg(QString::fromUtf8(e.what())));
    }
    const std::string name = u8(footprint.name);
    b.board().transact(QStringLiteral("Add Footprint"), [&](board::Design& design) {
        design.keep(std::move(footprint));
        return true;
    });
    return name;
}

} // namespace

void defineLayout(py::module_& m, py::class_<PyBoard, PyDocument>& board) {
    py::class_<PyPlacement> placement(m, "PlacedPart", "A component on the board.");
    py::class_<PyTrack> trackClass(m, "BoardTrack", "A piece of a track, round at both ends.");
    py::class_<PyVia> viaClass(m, "BoardVia", "A hole with copper in it that joins all layers.");

    py::class_<PyPad>(m, "BoardPad", "A pad of a placed component, as it was when asked for.")
        .def_readonly("number", &PyPad::number)
        .def_readonly("at", &PyPad::at, "Its middle: (x, y) in mm.")
        .def_readonly("net", &PyPad::net, "The name of its net; \"\" for none.")
        .def_readonly("side", &PyPad::side, "\"top\", \"bottom\", or \"both\" with a hole.")
        .def("__repr__", [](const PyPad& p) { return "<BoardPad " + p.number + (p.net.empty() ? "" : " " + p.net) + ">"; });
    py::class_<PyOpenLine>(m, "OpenConnection", "Two places that belong together and are not joined yet, as they were when asked for.")
        .def_readonly("net", &PyOpenLine::net)
        .def_readonly("start", &PyOpenLine::start)
        .def_readonly("end", &PyOpenLine::end)
        .def_readonly("length", &PyOpenLine::length, "In mm, straight. 0: copper on two layers that only lacks a via.")
        .def("__repr__", [](const PyOpenLine& l) { return "<OpenConnection " + l.net + ">"; });

    placement.def_property_readonly("reference", &referenceOf)
        .def_property_readonly("at", [](const PyPlacement& p) { return mm(p.get().place.at); })
        .def_property_readonly("angle", [](const PyPlacement& p) { return p.get().place.angle; }, "Degrees, counter-clockwise as seen from above.")
        .def_property_readonly("side", [](const PyPlacement& p) { return p.get().place.bottom ? "bottom" : "top"; })
        .def_property_readonly("pads", [](const PyPlacement& p) {
            const board::Placement& placed = p.get();
            std::vector<PyPad> all;
            for (const board::PlacedPad& on : board::Parts(p.board.board().design()).pads(placed)) {
                all.push_back({u8(on.pad.number), netName(p.board, on.net), mm(on.pad.at), on.pad.hole ? "both" : on.pad.bottom ? "bottom" : "top"});
            }
            return all;
        })
        .def("__repr__", [](const PyPlacement& p) { return "<PlacedPart " + referenceOf(p) + ">"; });
    defineItem(placement, "Takes it off the board. It stays in the circuit.");

    trackClass.def_property_readonly("net", [](const PyTrack& t) { return netName(t.board, t.get().net); })
        .def_property_readonly("layer", [](const PyTrack& t) { return board::keyOf(t.get().layer); })
        .def_property_readonly("width", [](const PyTrack& t) { return planar::toMm(t.get().width); })
        .def_property_readonly("start", [](const PyTrack& t) { return mm(t.get().from); })
        .def_property_readonly("end", [](const PyTrack& t) { return mm(t.get().to); })
        .def_property_readonly("over", [](const PyTrack& t) -> py::object {
            return t.get().over ? py::object(mm(*t.get().over)) : py::object(py::none());
        }, "A place on the way when it is an arc, otherwise None.")
        .def("__repr__", [](const PyTrack& t) { return "<BoardTrack " + netName(t.board, t.get().net) + ">"; });
    trackClass.def_property_readonly("rule_override", [](const PyTrack& t) { return t.get().overrideRule; }, "Whether it was drawn with check=False where it breaks a rule.")
        .def("drag", [](const PyTrack& t, py::object start, py::object to, double grip, bool check) {
            auto edit = board::dragCopper(t.board.board(), t.id, onBoard(start), onBoard(to),
                                          sizeOf(grip, "The grip distance", 0.0), check);
            commitCopper(t.board, edit, check, "Drag");
        }, "start"_a, "to"_a, py::kw_only(), "grip"_a=0.1, "check"_a=true,
           "Takes the track at start, a place on it, to another place. An end no further than grip mm from start moves alone. "
           "Otherwise the piece is slid, and what it is joined to follows and keeps its direction.")
        .def("change", [](const PyTrack& t, std::optional<double> width, std::optional<std::string> layer, bool check) {
            auto piece = t.get();
            if (width) piece.width = sizeOf(*width, "The width");
            if (layer) piece.layer = copperCalled(t.board, *layer);
            board::RouteEdit edit;
            edit.tracks.push_back(piece);
            commitCopper(t.board, edit, check, "Change Track");
        }, py::kw_only(), "width"_a=py::none(), "layer"_a=py::none(), "check"_a=true,
           "Changes the width in mm or the layer. Raises an error when that would break a rule or a connection; check=False: only the rules are let go.")
        .def("delete_run", [](const PyTrack& t, bool whole) {
            t.get();
            const auto edit = board::deleteRun(t.board.board().design(), t.id, whole);
            if (!edit.problem.isEmpty()) fail(edit.problem);
            t.board.board().transact(QStringLiteral("Delete run"), [&](board::Design& next) {
                edit.apply(next);
                return true;
            });
        }, "whole"_a=false, "Takes it out as far as the next branch or pad on both sides; whole=True: all from pad to pad, with its vias and branches. What is locked stays.");
    defineItem(trackClass, "Takes it out.");

    viaClass.def_property_readonly("net", [](const PyVia& v) { return netName(v.board, v.get().net); })
        .def_property_readonly("at", [](const PyVia& v) { return mm(v.get().at); })
        .def_property_readonly("size", [](const PyVia& v) { return planar::toMm(v.get().size); })
        .def_property_readonly("hole", [](const PyVia& v) { return planar::toMm(v.get().hole); })
        .def("__repr__", [](const PyVia& v) { return "<BoardVia " + netName(v.board, v.get().net) + ">"; });
    viaClass.def_property_readonly("rule_override", [](const PyVia& v) { return v.get().overrideRule; }, "Whether it was placed with check=False where it breaks a rule.")
        .def("move_to", [](const PyVia& v, py::object at, bool check) {
            auto edit = board::dragCopper(v.board.board(), v.id, v.get().at, onBoard(at), 0, check);
            commitCopper(v.board, edit, check, "Drag");
        }, "at"_a, py::kw_only(), "check"_a=true, "Moves it with the tracks that end there.");
    defineItem(viaClass, "Takes it out.");

    defineCopper(m, board);
    defineLayoutUpdate(m, board);
    defineMarks(m, board);

    board.def_property_readonly("footprints", [](const PyBoard& b) {
             std::vector<std::string> names;
             for (const QString& name : b.board().design().footprints.keys()) {
                 names.push_back(u8(name));
             }
             return names;
         }, "The names of the footprints this board has copies of.")
        .def("add_footprint", &addFootprint, "footprint"_a,
             "Takes a footprint into the board, in place of one with its name, and returns the name. footprint: a dictionary like "
             "a footprint file, with \"name\" and \"pads\"; each pad has a \"number\", a \"shape\" (circle, rectangle, rounded, "
             "obround or polygon), \"at\" and \"size\" in mm (of a circle one number, its diameter), and may have \"angle\", "
             "\"hole\" and \"corner\".")
        .def_property_readonly("copper_layers", [](const PyBoard& b) {
            std::vector<std::string> names;
            for (const board::Layer& l : board::copperLayers(b.board().design().layout.stack)) {
                names.push_back(board::keyOf(l));
            }
            return names;
        }, "From the top: \"top-copper\", \"inner-1\", ..., \"bottom-copper\".")
        .def("set_copper_layers", [](const PyBoard& b, int count) {
            if (count < 1 || count > board::kMostCopper) {
                fail(QStringLiteral("A board has 1 to %1 layers of copper.").arg(board::kMostCopper));
            }
            b.board().transact(QStringLiteral("Layers"), [&](board::Design& design) {
                board::Stack next = board::stackOf(count);
                const board::Stack& was = design.layout.stack;
                next.openVias = was.openVias, next.maskColor = was.maskColor, next.printColor = was.printColor;
                design.layout.stack = next;
                return true;
            });
        }, "count"_a, "Gives the board that many layers, with usual thicknesses that add up to 1.6 mm.")
        .def_property("open_vias", [](const PyBoard& b) { return b.board().design().layout.stack.openVias; },
                      [](const PyBoard& b, bool open) {
                          b.board().transact(open ? QStringLiteral("Open Vias") : QStringLiteral("Cover Vias"), [&](board::Design& design) {
                              return std::exchange(design.layout.stack.openVias, open) != open;
                          });
                      },
                      "Whether the vias are left free of solder mask, on both sides. Otherwise it covers them.")
        .def("export_layers", [](const PyBoard& b, const py::object& folder, const std::string& names, const py::object& origin) {
            board::FactoryOptions options{.names = q(names)};
            if (!origin.is_none()) {
                options.origin = onBoard(origin);
            }
            std::vector<std::string> out;
            try {
                for (const QString& path : board::writeFactoryFiles(b.board(), pathOf(folder), options)) {
                    out.push_back(u8(path));
                }
            } catch (const std::exception& e) {
                throw Error(e.what());
            }
            return out;
        }, "folder"_a, py::kw_only(), "names"_a = "words", "origin"_a = py::none(),
             "Writes what a factory makes the board from into a folder that is there: a Gerber file for each layer, and the holes, "
             "plated and not. Returns their paths. names: \"words\" (board-copper-top.gbr) or \"endings\" (board.gtl). origin: "
             "the place (x, y) in mm that all files count from, otherwise the board's own. Raises an error, and writes nothing, when "
             "the outline is open, a copper area is out of date (see fill_copper), or a hole is as large as its pad. Before they are "
             "put there, they are read back and compared with the layout, as check_files does. Not checked by making a board "
             "yet: look at the files, for instance with bl.gerber(folder), before you order.")
        .def_property_readonly("thickness", [](const PyBoard& b) { return planar::toMm(b.board().design().layout.stack.thickness()); },
                               "Of the finished board in mm, with copper and solder mask.")
        .def_property("origin", [](const PyBoard& b) { return mm(b.board().design().layout.origin); },
                      [](const PyBoard& b, const py::handle& at) {
                          const Point origin = onBoard(at);
                          b.board().transact(QStringLiteral("Place Origin"), [&](board::Design& design) {
                              const bool other = design.layout.origin != origin;
                              design.layout.origin = origin;
                              return other;
                          });
                      },
                      "Where the coordinates and the grid shown in the window begin, (x, y) in mm. Places in scripts are not counted from it.")
        .def("place", &place, "reference"_a, "at"_a, py::kw_only(), "angle"_a = 0.0, "side"_a = "top",
             "Puts a component on the board, or moves it there. angle: degrees, counter-clockwise as seen from above. On the bottom "
             "it is mirrored left to right before it is turned.")
        .def("check_3d", [](const PyBoard& b, double clearance, const py::object& housing) {
            const auto file = housing.is_none() ? QString() : pathOf(housing);
            py::list out;
            try {
                for (const auto& hit : board::checkFit(b.board(), clearance, file)) {
                    out.append(py::dict("first"_a = hit.first.isNull() ? py::none() : py::cast(PyPlacement{b, hit.first}),
                                        "second"_a = hit.second.isNull() ? py::none() : py::cast(PyPlacement{b, hit.second}),
                                        "text"_a = u8(hit.text), "gap"_a = hit.gap, "volume"_a = hit.volume,
                                        "reason"_a = u8(hit.reason)));
                }
            } catch (const std::exception& e) {
                throw Error(e.what());
            }
            return out;
        }, "clearance"_a = 0.0, "housing"_a = py::none(),
           "Checks parts against each other and an optional housing file (part or STEP, in board coordinates), which the plate "
           "must not run into either. Returns dicts with first and second (placed parts; None for the plate and the housing), gap in mm, shared volume in cubic mm, "
           "text and reason. Only pairs without a reason enter problems. Editing clears these findings.")
        .def("ignore_fit", [](const PyBoard& b, PyPlacement first, PyPlacement second, const std::string& reason) {
            if (!(b == first.board && b == second.board)) throw Error("Choose parts on this board.");
            try {
                board::allowFit(b.board(), first.id, second.id, q(reason));
            } catch (const std::exception& e) {
                throw Error(e.what());
            }
        }, "first"_a, "second"_a, "reason"_a, "Ignores a pair of placed parts in future 3D checks, including overlaps.")
        .def("restore_fit", [](const PyBoard& b, PyPlacement first, PyPlacement second) {
            if (!(b == first.board && b == second.board)) throw Error("Choose parts on this board.");
            try {
                board::restoreFit(b.board(), first.id, second.id);
            } catch (const std::exception& e) {
                throw Error(e.what());
            }
        }, "first"_a, "second"_a, "Removes an exception for two placed parts.")
        .def_property_readonly("placements", [](const PyBoard& b) {
            std::vector<PyPlacement> all;
            for (const board::PartUse& use : board::usesOf(b.board().circuit())) {
                if (const auto placed = placementOf(b, use)) {
                    all.push_back(*placed);
                }
            }
            for (const PyPlacement& placed : PyPlacement::all(b)) { // gone from the circuit
                if (std::ranges::find(all, placed) == all.end()) {
                    all.push_back(placed);
                }
            }
            return all;
        }, "The components that are on the board, in the order they are drawn, and then those that are gone from the circuit.")
        .def("placement", [](const PyBoard& b, const std::string& reference) {
            const board::Circuit& circuit = b.board().circuit();
            const auto isCalled = [&](const board::PartUse& use) { return board::referenceOf(circuit, *use.component, use.path) == q(reference); };
            if (std::ranges::none_of(board::usesOf(circuit), isCalled)) { // the board may call one so still
                for (const PyPlacement& placed : PyPlacement::all(b)) {
                    if (referenceOf(placed) == reference) {
                        return placed;
                    }
                }
            }
            const auto placed = placementOf(b, partCalled(b, reference));
            if (!placed) {
                fail(QStringLiteral("%1 is not on the board yet.").arg(q(reference)));
            }
            return *placed;
        }, "reference"_a)
        .def_property_readonly("waiting", [](const PyBoard& b) {
            std::vector<std::string> names;
            for (const board::PartUse& use : board::Parts(b.board().design()).waiting()) {
                names.push_back(u8(board::referenceOf(b.board().circuit(), *use.component, use.path)));
            }
            return names;
        }, "The components that are not on the board yet, by reference.")
        .def("track", &track, "net"_a, "points"_a, py::kw_only(), "layer"_a = "top-copper", "width"_a = py::none(), "over"_a = py::none(),
             "style"_a="direct", "diagonal_first"_a=false, "check"_a=true, "stop"_a=false, "replace"_a=false,
             "Draws a track through the places given and returns its pieces. style: \"direct\", straight from each to the next; \"45\", "
             "in two pieces at 45 degrees, diagonal_first or last; \"rounded\", the same with round corners. With two places and over, a "
             "third place on the way, it is an arc. Without a width it has the usual one of its net's class on the layer. Raises an error "
             "where it would break a rule; stop=True: ends there instead; check=False: is drawn all the same, and marked. replace=True: "
             "takes the old way between the two ends out, if that has no branches.")
        .def("via", &via, "net"_a, "at"_a, py::kw_only(), "size"_a = py::none(), "hole"_a = py::none(), "check"_a=true,
             "Places a via through all layers. Without sizes it has the usual ones of its net's class. Raises an error where it would break a "
             "rule; check=False: is placed all the same, and marked.")
        .def_property_readonly("tracks", &PyTrack::all)
        .def_property_readonly("vias", &PyVia::all)
        .def_property_readonly("open_connections", [](const PyBoard& b) {
            std::vector<PyOpenLine> all;
            for (const board::OpenLine& l : b.board().copper().provenOpen()) {
                const Point d = l.to - l.from;
                all.push_back({netName(b, l.net), mm(l.from), mm(l.to), std::hypot(planar::toMm(d.x), planar::toMm(d.y))});
            }
            return all;
        }, "What still has to be joined: the shortest lines that would close every net, between placed components. Copper areas that "
           "are not filled, or out of date, join nothing: see fill_copper().");
}

} // namespace bl::python
