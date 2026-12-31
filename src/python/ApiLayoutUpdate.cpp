#include "python/ApiLayout.h"

#include "board/LayoutUpdate.h"

#include <array>

// What the circuit of a board and its layout say differently, and bringing the layout up to date.
namespace bl::python {
namespace {

using namespace py::literals;
using board::LayoutDifference;

struct PyDifference { // as it was when asked for
    LayoutDifference d;
    std::string reference; // of the part, as it is called now
    std::vector<std::pair<std::string, std::string>> pins;
    std::string from, to; // names of nets
    bool applied = false;
};

constexpr std::array<const char*, 8> kKinds{"new", "gone", "footprint", "value", "reference", "pins", "net name", "copper"};

std::vector<PyDifference> listOf(const board::Design& design, const board::LayoutComparison& comparison) {
    std::vector<PyDifference> all;
    for (const LayoutDifference& d : comparison.list) {
        PyDifference one{.d = d};
        const auto called = [&](const QUuid& component, const board::Path& path, const board::Placement* placed) {
            const board::Component* c = board::component(design.circuit, component);
            return u8(c ? board::referenceOf(design.circuit, *c, path) : placed ? board::referenceOf(design, *placed) : QString());
        };
        if (!d.component.isNull()) {
            one.reference = called(d.component, d.path, design.layout.placements.find(d.placement));
        }
        for (const board::Piece& piece : d.things) {
            const board::Placement* placed = piece.kind == board::Piece::Kind::Pad ? design.layout.placements.find(piece.id) : nullptr;
            if (placed && placed->taken && piece.index < placed->taken->pads.size()) {
                const std::pair pin{called(placed->component, placed->path, placed), u8(placed->taken->pads[piece.index].pin)};
                if (std::ranges::find(one.pins, pin) == one.pins.end()) {
                    one.pins.push_back(pin);
                }
            }
        }
        if (d.kind == LayoutDifference::Kind::Pins || d.kind == LayoutDifference::Kind::NetName || d.kind == LayoutDifference::Kind::Copper) {
            one.from = u8(d.before);
            one.to = u8(d.now);
        }
        all.push_back(std::move(one));
    }
    return all;
}

std::vector<PyDifference> update(const PyBoard& b, const std::optional<std::vector<PyDifference>>& only, const std::string& tracks) {
    if (tracks != "keep" && tracks != "take") {
        throw Error("tracks is \"keep\" or \"take\".");
    }
    const board::Design before = b.board().design();
    const board::LayoutUpdate update(before);
    const board::LayoutComparison& comparison = update.comparison();
    board::LayoutUpdate::Wish wish{.takeTracks = tracks == "take"};
    if (only) {
        wish.only.emplace();
        for (const PyDifference& one : *only) {
            const LayoutDifference* d = comparison.find(one.d.key);
            if (!d) {
                fail(QStringLiteral("This is not different any more: %1.").arg(one.d.text));
            }
            if (d->ready == LayoutDifference::Ready::No || (d->ready == LayoutDifference::Ready::WithTracks && !wish.takeTracks)) {
                fail(QStringLiteral("%1: this cannot be done. %2").arg(d->text, d->note));
            }
            wish.only->insert(d->key);
        }
    }
    std::vector<PyDifference> all = listOf(before, comparison);
    board::LayoutUpdate::Result result = update.apply(wish);
    if (result.done.isEmpty()) {
        return all;
    }
    b.board().transact(QStringLiteral("Update from Schematic"), [&](board::Design& design) {
        design.layout = result.design.layout;
        return true;
    });
    for (PyDifference& one : all) {
        one.applied = result.done.contains(one.d.key);
    }
    for (PyDifference& left : listOf(b.board().design(), board::compareWithCircuit(b.board().design()))) { // what it could not decide
        if (std::ranges::none_of(all, [&](const PyDifference& one) { return one.d.key == left.d.key; })) {
            all.push_back(std::move(left));
        }
    }
    return all;
}

} // namespace

void defineLayoutUpdate(py::module_& m, py::class_<PyBoard, PyDocument>& board) {
    py::class_<PyDifference>(m, "LayoutDifference", "Something the circuit and the layout of a board say differently, as it was when asked for.")
        .def_property_readonly("kind", [](const PyDifference& d) { return kKinds[static_cast<std::size_t>(d.d.kind)]; },
                               "\"new\" or \"gone\" (a component), \"footprint\", \"value\" or \"reference\" (of one), \"pins\" (on another net), "
                               "\"net name\", or \"copper\" (whose net is gone, or that joins several).")
        .def_property_readonly("text", [](const PyDifference& d) { return u8(d.d.text); }, "In a sentence.")
        .def_property_readonly("note", [](const PyDifference& d) { return u8(d.d.note); }, "What an update does about it, or why it cannot.")
        .def_readonly("reference", &PyDifference::reference, "The component, as the circuit calls it; \"\" when it is about a net.")
        .def_readonly("pins", &PyDifference::pins, "The pins it is about, each as (reference, pin).")
        .def_property_readonly("before", [](const PyDifference& d) { return u8(d.d.before); }, "What the layout has: a footprint, a value, a name or a net.")
        .def_property_readonly("now", [](const PyDifference& d) { return u8(d.d.now); }, "What the circuit has.")
        .def_property_readonly("locked", [](const PyDifference& d) { return d.d.locked; },
                               "A component that is gone from the circuit and locked on the board. It only leaves when it is given in only.")
        .def_property_readonly("ready", [](const PyDifference& d) {
            using Ready = LayoutDifference::Ready;
            return d.d.ready == Ready::Yes ? "yes" : d.d.ready == Ready::No ? "no" : "with tracks";
        }, "Whether an update can do it: \"yes\", \"no\", or \"with tracks\", which is with tracks=\"take\".")
        .def_readonly("applied", &PyDifference::applied, "Whether the update that returned it has done it.")
        .def("__repr__", [](const PyDifference& d) { return "<LayoutDifference " + u8(d.d.text) + ">"; });

    board.def("compare_with_schematic", [](const PyBoard& b) { return listOf(b.board().design(), board::compareWithCircuit(b.board().design())); },
              "What the circuit and the layout say differently, as a list; empty when they have the same components on the same nets. Changes nothing.")
        .def("update_from_schematic", &update, "only"_a = py::none(), py::kw_only(), "tracks"_a = "keep",
             "Brings the layout up to date with the circuit in one step, and returns the list of what was different, each with applied. What it "
             "left unclear is at the end. only: a list of differences to take, otherwise all that can be done. New components are put beside the "
             "board. Those that are gone leave it, unless they are locked. A changed footprint keeps its place and the tracks to pads that are "
             "still there. Copper gets the net of the pads it touches; where these are on several nets it stays as it is. tracks: \"keep\" those "
             "that led to what is gone, or \"take\" them away, back to the next pad or branch.");
}

} // namespace bl::python
