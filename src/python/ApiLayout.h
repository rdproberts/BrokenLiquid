#pragma once

// What the files for the layout of a board share: things of the layout looked up by id, places and sizes, nets and layers.

#include "python/Api.h"

#include "board/Taken.h"

#include <algorithm>

namespace bl::python {

// Something of the layout: the board and its id, looked up at every use.
template <class T, SharedMap<T> board::Layout::*List> struct PyItem {
    PyBoard board;
    QUuid id;

    const T& get() const {
        const T* item = (board.board().design().layout.*List).find(id);
        if (!item) {
            throw Error("It has been deleted.");
        }
        return *item;
    }
    void edit(const QString& label, const std::function<void(T&)>& change) const {
        get();
        board.board().transact(label, [&](board::Design& design) { return (design.layout.*List).edit(id, change); });
    }
    void remove() const {
        get();
        board.board().transact(QStringLiteral("Delete"), [&](board::Design& design) { return (design.layout.*List).remove(id); });
    }
    bool operator==(const PyItem& o) const { return board == o.board && id == o.id; }

    static std::vector<PyItem> all(const PyBoard& b) {
        std::vector<PyItem> items;
        for (const T* item : (b.board().design().layout.*List).sorted()) {
            items.push_back({b, item->id});
        }
        return items;
    }
};
using PyArea = PyItem<board::CopperArea, &board::Layout::areas>;

inline planar::Point onBoard(const py::handle& at) {
    const auto v = at.cast<std::vector<double>>();
    if (v.size() != 2) {
        throw Error("A place on a board needs two numbers: (x, y) in mm.");
    }
    for (double x : v) {
        if (!(std::abs(finite(x, "A coordinate")) <= planar::toMm(board::kBoardLimit))) {
            throw Error("A place on a board is at most 800 mm from the origin.");
        }
    }
    return {planar::fromMm(v[0]), planar::fromMm(v[1])};
}
inline planar::Length sizeOf(double mm, const char* what, double least = 0.001) {
    if (!(finite(mm, what) >= least && mm <= 100.0)) {
        fail(QStringLiteral("%1 has to be from %2 to 100 mm.").arg(QLatin1String(what)).arg(least));
    }
    return planar::fromMm(mm);
}

inline board::Net netCalled(const PyBoard& b, const std::string& name) { // by the circuit, or else by the board
    const auto& nets = b.board().circuit().nets;
    if (const auto it = std::ranges::find(nets, q(name), &board::Net::name); it != nets.end()) {
        return *it;
    }
    for (const board::TakenNet& net : b.board().design().layout.nets) {
        if (net.name == q(name)) {
            return {.id = net.id, .name = net.name};
        }
    }
    fail(QStringLiteral("There is no net called %1.").arg(q(name)));
}
inline std::string netName(const PyBoard& b, const QUuid& id) { return u8(board::netName(b.board().design(), id)); } // "" for none

inline board::Layer copperCalled(const PyBoard& b, const std::string& name) {
    const board::Stack& stack = b.board().design().layout.stack;
    const auto layer = board::layer(name);
    if (!layer || board::copperIndex(stack, *layer) < 0) {
        QStringList names;
        for (const board::Layer& l : board::copperLayers(stack)) {
            names << QString::fromStdString(board::keyOf(l));
        }
        fail(QStringLiteral("This board has no copper called %1. It has %2.").arg(q(name), names.join(QStringLiteral(", "))));
    }
    return *layer;
}

template <class C> void defineItem(C& c, const char* gone) {
    using Item = typename C::type;
    c.def_property("locked", [](const Item& i) { return i.get().locked; },
                   [](const Item& i, bool on) { i.edit(QStringLiteral("Lock"), [&](auto& x) { x.locked = on; }); },
                   "Whether it stays where it is when others make room.")
        .def("remove", &Item::remove, gone)
        .def("__eq__", [](const Item& a, const Item& b) { return a == b; }, py::is_operator())
        .def("__hash__", [](const Item& i) { return qHash(i.id); });
}

void defineLayoutUpdate(py::module_& m, py::class_<PyBoard, PyDocument>& board); // ApiLayoutUpdate.cpp
void defineMarks(py::module_& m, py::class_<PyBoard, PyDocument>& board);

} // namespace bl::python
