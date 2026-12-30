#include "python/ApiLayout.h"

#include "board/AreaEdit.h"
#include "board/CopperFill.h"

#include <array>

// Copper areas of a board: their boundary, how they are filled, and what came of it.
namespace bl::python {
namespace {

using namespace py::literals;
using board::Contour;
using board::CopperArea;
using planar::Length;

struct PyWeakPad { // as it was when asked for
    std::string reference, number;
    py::tuple at;
    int spokes = 0;
};

// Corners as (x, y). A corner given as ((x, y), (x, y)) begins an arc: the second place is on its way to the next corner.
Contour contourFrom(const py::handle& outline) {
    Contour contour;
    for (const py::handle& corner : outline) {
        const auto parts = corner.cast<py::sequence>();
        const bool arc = parts.size() == 2 && py::isinstance<py::sequence>(parts[0]);
        if (arc) {
            contour.bends.insert(static_cast<int>(contour.size()), onBoard(parts[1]));
        }
        contour << onBoard(arc ? py::object(parts[0]) : py::reinterpret_borrow<py::object>(corner));
    }
    if (const QString why = board::whyNot(contour); !why.isEmpty()) {
        fail(why);
    }
    return contour;
}
py::list listOf(const Contour& contour) {
    py::list corners;
    for (int i = 0; i < contour.size(); ++i) {
        const auto over = contour.bends.constFind(i);
        corners.append(over == contour.bends.cend() ? mm(contour[i]) : py::make_tuple(mm(contour[i]), mm(*over)));
    }
    return corners;
}

constexpr std::array<const char*, 3> kJoins{"spokes", "solid", "none"};
board::PadJoin joinFrom(const std::string& word) {
    const auto it = std::ranges::find(kJoins, word);
    if (it == kJoins.end()) {
        throw Error("Pads are joined with \"spokes\", \"solid\" or \"none\".");
    }
    return static_cast<board::PadJoin>(it - kJoins.begin());
}
Length islandsFrom(const py::object& islands) {
    if (py::isinstance<py::str>(islands)) {
        const auto word = islands.cast<std::string>();
        if (word == "remove") return 0;
        if (word == "keep") return board::kEveryIsland;
    } else if (py::isinstance<py::float_>(islands) || py::isinstance<py::int_>(islands)) {
        return sizeOf(islands.cast<double>(), "The side of an island that stays");
    }
    throw Error("islands is \"remove\", \"keep\", or the side in mm of a square: larger ones stay.");
}
py::object islandsOf(const CopperArea& a) {
    return a.smallestIsland == 0                     ? py::object(py::str("remove"))
           : a.smallestIsland == board::kEveryIsland ? py::object(py::str("keep"))
                                                     : py::object(py::float_(planar::toMm(a.smallestIsland)));
}
void checkSpokes(int spokes, int fewest) {
    if (spokes < 1 || spokes > 16) {
        throw Error("A pad has 1 to 16 spokes.");
    }
    if (fewest < 0 || fewest > spokes) {
        throw Error("fewest_spokes is at most the number of spokes.");
    }
}
QUuid netFrom(const PyBoard& b, const std::optional<std::string>& net) { return net ? netCalled(b, *net).id : QUuid(); }

Length insideEdge(const PyBoard& b, double distance) {
    const Length length = sizeOf(distance, "The distance from the edge", 0.0);
    if (board::boardOf(b.board().design()).empty()) {
        throw Error("This board has no closed edge that an area could go along with. Give the area an outline.");
    }
    return length;
}

PyArea area(const PyBoard& b, const std::optional<std::string>& net, const py::object& outline, const std::string& layer, std::optional<double> fromEdge,
            const std::vector<py::object>& cuts, double distance, double narrowest, const std::string& pads, const std::string& holes, const std::string& vias,
            int spokes, double spokeWidth, double spokeGap, double spokeAngle, int fewest, const py::object& islands, int order) {
    if (outline.is_none() == !fromEdge) {
        throw Error("An area has either an outline, or a distance from_edge to go along with the edge of the board.");
    }
    CopperArea a{.id = QUuid::createUuid(), .net = netFrom(b, net), .layer = copperCalled(b, layer)};
    if (fromEdge) {
        a.fromEdge = insideEdge(b, *fromEdge);
    } else {
        a.outline = contourFrom(outline);
    }
    for (const py::object& cut : cuts) {
        a.cuts << contourFrom(cut);
    }
    checkSpokes(spokes, fewest);
    a.distance = sizeOf(distance, "The distance", 0.0);
    a.narrowest = sizeOf(narrowest, "The narrowest copper", 0.0);
    a.pads = joinFrom(pads), a.holes = joinFrom(holes), a.vias = joinFrom(vias);
    a.spokes = spokes, a.fewestSpokes = fewest;
    a.spokeWidth = sizeOf(spokeWidth, "The width of a spoke");
    a.spokeGap = sizeOf(spokeGap, "The gap round a pad", 0.0);
    a.spokeAngle = board::turnOf(finite(spokeAngle, "The angle"));
    a.smallestIsland = islandsFrom(islands);
    a.order = order;
    b.board().transact(QStringLiteral("Copper Area"), [&](board::Design& design) {
        design.layout.areas.put(a);
        return true;
    });
    return {b, a.id};
}

// The copper it has, when that is as it should be now.
const board::Filling* fillingOf(const PyArea& a) {
    a.get();
    board::CopperFill& copper = a.board.board().copper();
    copper.look();
    return copper.stateOf(a.id) == board::CopperFill::State::Filled ? copper.fillingOf(a.id) : nullptr;
}
const board::Filling& needFilling(const PyArea& a) {
    const board::Filling* filling = fillingOf(a);
    if (!filling) {
        throw Error("This area is not filled, or out of date: call board.fill_copper() first.");
    }
    return *filling;
}

template <class C> void length(C& c, const char* name, Length CopperArea::* what, const char* called, double least, const char* doc) {
    c.def_property(name, [what](const PyArea& a) { return planar::toMm(a.get().*what); },
                   [=](const PyArea& a, double value) {
                       const Length to = sizeOf(value, called, least);
                       a.edit(QStringLiteral("Change Copper Area"), [&](CopperArea& now) { now.*what = to; });
                   }, doc);
}
template <class C> void joined(C& c, const char* name, board::PadJoin CopperArea::* what, const char* doc) {
    c.def_property(name, [what](const PyArea& a) { return kJoins[static_cast<std::size_t>(a.get().*what)]; },
                   [what](const PyArea& a, const std::string& word) {
                       const auto to = joinFrom(word);
                       a.edit(QStringLiteral("Change Copper Area"), [&](CopperArea& now) { now.*what = to; });
                   }, doc);
}

} // namespace

void defineCopper(py::module_& m, py::class_<PyBoard, PyDocument>& board) {
    const QString change = QStringLiteral("Change Copper Area");
    py::class_<PyWeakPad>(m, "WeakPad", "A pad with fewer spokes left than its copper area asks for, as it was when asked for.")
        .def_readonly("reference", &PyWeakPad::reference, "Of its component; \"\" for a via.")
        .def_readonly("number", &PyWeakPad::number)
        .def_readonly("at", &PyWeakPad::at, "Its middle: (x, y) in mm.")
        .def_readonly("spokes", &PyWeakPad::spokes, "Those that are left.")
        .def("__repr__", [](const PyWeakPad& p) { return "<WeakPad " + p.reference + " " + p.number + ">"; });

    py::class_<PyArea> c(m, "BoardArea", "An area of copper, filled round everything that is not of its net.");
    c.def_property("net", [](const PyArea& a) { return netName(a.board, a.get().net); },
                   [=](const PyArea& a, const std::optional<std::string>& net) {
                       const QUuid to = netFrom(a.board, net);
                       a.edit(change, [&](CopperArea& now) { now.net = to; });
                   }, "The name of its net; None gives it none.")
        .def_property("layer", [](const PyArea& a) { return board::keyOf(a.get().layer); },
                      [=](const PyArea& a, const std::string& layer) {
                          const board::Layer to = copperCalled(a.board, layer);
                          a.edit(change, [&](CopperArea& now) { now.layer = to; });
                      })
        .def_property("outline", [](const PyArea& a) -> py::object { return a.get().fromEdge ? py::object(py::none()) : py::object(listOf(a.get().outline)); },
                      [=](const PyArea& a, const py::object& outline) {
                          const Contour to = contourFrom(outline);
                          a.edit(change, [&](CopperArea& now) { now.outline = to, now.fromEdge.reset(); });
                      }, "Its corners as for area(). None when it goes along with the edge of the board.")
        .def_property("from_edge", [](const PyArea& a) { return a.get().fromEdge ? std::optional(planar::toMm(*a.get().fromEdge)) : std::nullopt; },
                      [=](const PyArea& a, double distance) {
                          const Length to = insideEdge(a.board, distance);
                          a.edit(change, [&](CopperArea& now) { now.fromEdge = to, now.outline = {}; });
                      }, "How far inside the edge of the board it ends, in mm, whatever edge that gets later. None when it has an outline.")
        .def_property_readonly("cuts", [](const PyArea& a) {
            py::list all;
            for (const Contour& cut : a.get().cuts) all.append(listOf(cut));
            return all;
        }, "The pieces cut out of it.")
        .def("cut", [](const PyArea& a, const py::object& outline) {
            const Contour piece = contourFrom(outline);
            a.edit(QStringLiteral("Cut Piece Out"), [&](CopperArea& now) { now.cuts << piece; });
        }, "outline"_a, "Cuts a piece out of it, with corners as for area().")
        .def("remove_cut", [](const PyArea& a, int index) {
            const qsizetype count = a.get().cuts.size();
            if (index < 0 || index >= count) {
                fail(QStringLiteral("There is no cut %1: the area has %2.").arg(index).arg(count));
            }
            a.edit(QStringLiteral("Remove Cut"), [&](CopperArea& now) { now.cuts.removeAt(index); });
        }, "index"_a, "Fills that piece again: one of cuts, from 0.")
        .def("copy_to", [](const PyArea& a, const std::string& layer) {
            const board::Layer to = copperCalled(a.board, layer);
            a.get();
            QList<QUuid> made;
            a.board.board().transact(QStringLiteral("Copy to Layers"), [&](board::Design& design) {
                made = board::copyArea(design, a.id, {to});
                return !made.isEmpty();
            });
            if (made.isEmpty()) {
                fail(QStringLiteral("There is such an area on %1 already.").arg(q(layer)));
            }
            return PyArea{a.board, made.front()};
        }, "layer"_a, "The same area on another layer of copper.")
        .def_property("order", [](const PyArea& a) { return a.get().order; },
                      [=](const PyArea& a, int to) { a.edit(change, [&](CopperArea& now) { now.order = to; }); },
                      "Where two areas of different nets meet, the lower one keeps away. Of equal ones that is the larger.")
        .def_property("spokes", [](const PyArea& a) { return a.get().spokes; },
                      [=](const PyArea& a, int to) {
                          checkSpokes(to, std::min(to, a.get().fewestSpokes));
                          a.edit(change, [&](CopperArea& now) { now.spokes = to, now.fewestSpokes = std::min(to, now.fewestSpokes); });
                      }, "How many join a pad.")
        .def_property("fewest_spokes", [](const PyArea& a) { return a.get().fewestSpokes; },
                      [=](const PyArea& a, int to) {
                          checkSpokes(a.get().spokes, to);
                          a.edit(change, [&](CopperArea& now) { now.fewestSpokes = to; });
                      }, "Pads with fewer are in weak_pads.")
        .def_property("spoke_angle", [](const PyArea& a) { return a.get().spokeAngle; },
                      [=](const PyArea& a, double to) {
                          const double angle = board::turnOf(finite(to, "The angle"));
                          a.edit(change, [&](CopperArea& now) { now.spokeAngle = angle; });
                      }, "Of the first one, in degrees, as the pad is turned.")
        .def_property("islands", [](const PyArea& a) { return islandsOf(a.get()); },
                      [=](const PyArea& a, const py::object& islands) {
                          const Length to = islandsFrom(islands);
                          a.edit(change, [&](CopperArea& now) { now.smallestIsland = to; });
                      }, "Pieces that touch nothing of the net: \"remove\", \"keep\", or the side in mm of a square: larger ones stay.")
        .def_property_readonly("filled", [](const PyArea& a) { return fillingOf(a) != nullptr; }, "Whether its copper is there and as it should be now.")
        .def_property_readonly("copper_size", [](const PyArea& a) { return needFilling(a).copper.area() * 1e-12; }, "Of its copper, in square mm.")
        .def("covers", [](const PyArea& a, const py::object& at) { return needFilling(a).copper.contains(onBoard(at)); }, "at"_a,
             "Whether its copper lies at a place (x, y).")
        .def_property_readonly("weak_pads", [](const PyArea& a) {
            const board::Design& design = a.board.board().design();
            const board::Parts parts(design);
            std::vector<PyWeakPad> all;
            for (const board::WeakPad& w : needFilling(a).weak) {
                PyWeakPad pad{.at = mm(w.at), .spokes = w.spokes};
                if (const board::Placement* placed = design.layout.placements.find(w.pad.id)) {
                    const board::Component* component = board::component(design.circuit, placed->component);
                    pad.reference = component ? u8(board::referenceOf(design.circuit, *component, placed->path)) : std::string();
                    const auto pads = parts.pads(*placed);
                    const auto it = std::ranges::find(pads, w.pad.index, &board::PlacedPad::index);
                    pad.number = it == pads.end() ? std::string() : u8(it->pad.number);
                }
                all.push_back(std::move(pad));
            }
            return all;
        }, "Pads and vias of its net that have fewer spokes left than fewest_spokes. They are joined badly, or not at all.")
        .def("__repr__", [](const PyArea& a) { return "<BoardArea " + netName(a.board, a.get().net) + " " + board::keyOf(a.get().layer) + ">"; });
    length(c, "distance", &CopperArea::distance, "The distance", 0.0, "At least, from copper and holes of other nets, in mm. The rules may ask for more.");
    length(c, "narrowest", &CopperArea::narrowest, "The narrowest copper", 0.0, "Nothing narrower is left of it, in mm.");
    length(c, "spoke_width", &CopperArea::spokeWidth, "The width of a spoke", 0.001, "In mm.");
    length(c, "spoke_gap", &CopperArea::spokeGap, "The gap round a pad", 0.0, "In mm: what the spokes go across.");
    joined(c, "pads", &CopperArea::pads, "How it joins pads without a hole: \"spokes\", \"solid\" or \"none\".");
    joined(c, "holes", &CopperArea::holes, "How it joins pads with a hole.");
    joined(c, "vias", &CopperArea::vias, "How it joins vias.");
    defineItem(c, "Takes it out.");

    board.def("area", &area, "net"_a.none(true), "outline"_a = py::none(), py::kw_only(), "layer"_a = "top-copper", "from_edge"_a = py::none(),
              "cuts"_a = std::vector<py::object>(), "distance"_a = 0.0, "narrowest"_a = 0.2, "pads"_a = "spokes", "holes"_a = "spokes", "vias"_a = "solid",
              "spokes"_a = 4, "spoke_width"_a = 0.3, "spoke_gap"_a = 0.3, "spoke_angle"_a = 0.0, "fewest_spokes"_a = 2, "islands"_a = "remove", "order"_a = 0,
              "Adds an area of copper to a layer. Either outline: its corners (x, y) in mm, where a corner given as ((x, y), (x, y)) begins an "
              "arc that goes through the second place; or from_edge: it goes along with the edge of the board, that far inside it. cuts: "
              "outlines of pieces to leave free. The rest are the properties of BoardArea with these names. Call fill_copper() when the "
              "board is as you want it: until then the area joins nothing.")
        .def_property_readonly("areas", &PyArea::all)
        .def("fill_copper", [](const PyBoard& b) {
            board::CopperFill& copper = b.board().copper();
            copper.fill();
            if (!copper.isReady()) {
                throw Error("Some copper areas could not be filled. The log says why.");
            }
        }, "Fills all copper areas that are not filled or out of date, and waits for it.");
}

} // namespace bl::python
