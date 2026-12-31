#include "python/ApiLayout.h"

#include "board/CopperFill.h"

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

std::vector<PyTrack> track(const PyBoard& b, const std::string& net, const std::vector<py::object>& points, const std::string& layer,
                           std::optional<double> width, const py::object& over) {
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
    std::vector<board::Track> pieces;
    for (std::size_t i = 1; i < points.size(); ++i) {
        piece.id = QUuid::createUuid();
        piece.from = onBoard(points[i - 1]);
        piece.to = onBoard(points[i]);
        if (!board::isOnBoard(piece)) {
            throw Error("The arc goes too far out.");
        }
        if (piece.from != piece.to) {
            pieces.push_back(piece);
        }
    }
    b.board().transact(QStringLiteral("Track"), [&](board::Design& design) {
        for (const board::Track& t : pieces) {
            design.layout.tracks.put(t);
        }
        return true;
    });
    std::vector<PyTrack> all;
    for (const board::Track& t : pieces) {
        all.push_back({b, t.id});
    }
    return all;
}

PyVia via(const PyBoard& b, const std::string& net, const py::object& at, std::optional<double> size,
          std::optional<double> hole) {
    const board::Net wire = netCalled(b, net);
    board::Via v{.id = QUuid::createUuid(), .net = wire.id, .at = onBoard(at)};
    const auto& design = b.board().design();
    const board::Scope scope{design.circuit.classes.of(wire), {}, board::Layer{}};
    v.size = size ? sizeOf(*size, "The size") : design.rules.find(board::Rule::ViaDiameter, scope)->value;
    v.hole = hole ? sizeOf(*hole, "The hole") : design.rules.find(board::Rule::ViaHole, scope)->value;
    if (v.hole >= v.size) {
        throw Error("The hole leaves no copper: it has to be smaller than the size.");
    }
    b.board().transact(QStringLiteral("Via"), [&](board::Design& design) {
        design.layout.vias.put(v);
        return true;
    });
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
    defineItem(trackClass, "Takes it out.");

    viaClass.def_property_readonly("net", [](const PyVia& v) { return netName(v.board, v.get().net); })
        .def_property_readonly("at", [](const PyVia& v) { return mm(v.get().at); })
        .def_property_readonly("size", [](const PyVia& v) { return planar::toMm(v.get().size); })
        .def_property_readonly("hole", [](const PyVia& v) { return planar::toMm(v.get().hole); })
        .def("__repr__", [](const PyVia& v) { return "<BoardVia " + netName(v.board, v.get().net) + ">"; });
    defineItem(viaClass, "Takes it out.");

    defineCopper(m, board);
    defineLayoutUpdate(m, board);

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
                design.layout.stack = board::stackOf(count);
                return true;
            });
        }, "count"_a, "Gives the board that many layers, with usual thicknesses that add up to 1.6 mm.")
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
             "Draws a track through the places given, straight from each to the next, and returns its pieces. With two places and "
             "over, a third place on the way, it is an arc. Without a width it has the usual one of its net's class on the layer. "
             "It is drawn as it is asked for: nothing checks distances yet.")
        .def("via", &via, "net"_a, "at"_a, py::kw_only(), "size"_a = py::none(), "hole"_a = py::none(),
             "Place a through via. Omitted diameter and hole follow the top copper rules for its net.")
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
