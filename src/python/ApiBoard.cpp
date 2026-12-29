#include "python/Api.h"

#include "board/Component.h"

#include <algorithm>

namespace bl::python {
void defineRules(py::module_& m, py::class_<PyBoard, PyDocument>& board);
const board::WholePart* libraryPart(const py::handle& given, std::string* value);
namespace {

using namespace py::literals;
using electrical::kGrid;
using planar::Point;

struct PyBoardPage {
    PyBoard board;
    QUuid id;

    const electrical::Page& get() const {
        const auto& pages = board.board().circuit().pages;
        const auto it = std::ranges::find(pages, id, &electrical::Page::id);
        if (it == pages.end()) {
            throw Error("The page has been deleted.");
        }
        return *it;
    }
};

struct PyBoardComponent {
    PyBoard board;
    QUuid id;

    const board::Component& get() const {
        const board::Component* c = board::component(board.board().circuit(), id);
        if (!c) {
            throw Error("The component has been deleted.");
        }
        return *c;
    }
    void edit(const QString& label, const std::function<void(board::Component&)>& change) const {
        get();
        board.board().transact(label, [&](board::Design& design) {
            change(*std::ranges::find(design.circuit.components, id, &board::Component::id));
            return true;
        });
    }
};

// A net as it is now: nets are worked out again after every change.
struct PyNet {
    std::string name;
    std::vector<std::pair<std::string, std::string>> pins; // reference and number
};

// Everything on a page stands on the grid, so that two things there meet or are well apart.
Point onGrid(const py::handle& at) {
    const auto v = at.cast<std::vector<double>>();
    if (v.size() != 2) {
        throw Error("A place on a page needs two numbers: (x, y) in mm.");
    }
    const auto snap = [](double mm) {
        if (!(std::abs(finite(mm, "A coordinate")) <= planar::toMm(electrical::kPageLimit))) {
            throw Error("A place on a page is at most 1500 mm from its lower left corner.");
        }
        return static_cast<std::int64_t>(std::llround(planar::fromMm(mm) / static_cast<double>(kGrid))) * kGrid;
    };
    return {snap(v[0]), snap(v[1])};
}
py::tuple mm(Point p) { return py::make_tuple(planar::toMm(p.x), planar::toMm(p.y)); }

// Changes the page as one undo step.
void draw(const PyBoardPage& page, const QString& label, const std::function<void(board::Design&, electrical::Page&)>& change) {
    page.get();
    page.board.board().transact(label, [&](board::Design& design) {
        change(design, *std::ranges::find(design.circuit.pages, page.id, &electrical::Page::id));
        return true;
    });
}

// The design's own copy of a symbol, taken from those that come with the program when it has none.
const electrical::Symbol& symbolIn(board::Design& design, const QString& name) {
    if (!design.symbols->find(name)) {
        const electrical::Symbol* standard = electrical::standardSymbols().find(name);
        if (!standard) {
            fail(QStringLiteral("There is no symbol called %1: standard_symbols() lists them.").arg(name));
        }
        design.keep(*standard);
    }
    return *design.symbols->find(name);
}

electrical::Pose poseOf(const py::handle& at, int turns, bool mirrored) {
    return {onGrid(at), ((turns % 4) + 4) % 4, mirrored};
}

// One of a library's, with everything it is made of.
PyBoardComponent placeWhole(const PyBoardPage& page, const board::WholePart& whole, const std::string& reference,
                            const std::string& value, const std::string& footprint, const electrical::Pose& pose, int unit) {
    if (!whole.symbol) {
        fail(QStringLiteral("%1 has no symbol, so it cannot be drawn.").arg(whole.part.name));
    }
    if (unit < 1 || unit > whole.symbol->units.size()) {
        fail(QStringLiteral("%1 has %2 units.").arg(whole.part.name).arg(whole.symbol->units.size()));
    }
    if (!footprint.empty() && !whole.part.choice(q(footprint))) {
        fail(QStringLiteral("%1 has no footprint called %2.").arg(whole.part.name, q(footprint)));
    }
    QUuid id;
    draw(page, QStringLiteral("Place %1").arg(whole.part.name), [&](board::Design& design, electrical::Page& on) {
        id = board::take(design, whole, q(value), q(footprint)).id;
        if (!reference.empty()) {
            design.circuit.components.back().reference = q(reference);
        }
        on.symbols.append({QUuid::createUuid(), id, unit, pose});
    });
    return {page.board, id};
}

PyBoardComponent place(const PyBoardPage& page, const py::object& what, const py::object& at, const std::string& reference,
                       const std::string& value, const std::string& footprint, int turns, bool mirrored, int unit) {
    std::string found;
    if (const board::WholePart* whole = libraryPart(what, &found)) {
        return placeWhole(page, *whole, reference, value.empty() ? found : value, footprint, poseOf(at, turns, mirrored), unit);
    }
    const auto symbol = what.cast<std::string>();
    board::Component part;
    part.id = QUuid::createUuid();
    draw(page, QStringLiteral("Place %1").arg(q(symbol)), [&](board::Design& design, electrical::Page& on) {
        const electrical::Symbol& s = symbolIn(design, q(symbol));
        if (s.supply) {
            throw Error("That is a supply symbol: use supply().");
        }
        if (unit < 1 || unit > s.units.size()) {
            fail(QStringLiteral("%1 has %2 units.").arg(s.name).arg(s.units.size()));
        }
        part.symbol = s.name;
        part.reference = reference.empty() ? board::nextReference(design.circuit, s.prefix) : q(reference);
        part.value = q(value);
        part.footprint = q(footprint);
        design.circuit.components.append(part);
        on.symbols.append({QUuid::createUuid(), part.id, unit, poseOf(at, turns, mirrored)});
    });
    return {page.board, part.id};
}

std::vector<PyNet> netsOf(const PyBoard& b) {
    const board::Circuit& circuit = b.board().circuit();
    QHash<QUuid, const board::Net*> byId;
    for (const board::Net& net : circuit.nets) {
        byId.insert(net.id, &net);
    }
    QHash<QUuid, const board::Component*> parts;
    for (const board::Component& c : circuit.components) {
        parts.insert(c.id, &c);
    }
    std::vector<PyNet> all;
    for (const board::NamedNet& named : board::netsByName(circuit)) {
        PyNet& net = all.emplace_back(PyNet{u8(named.name), {}});
        for (const board::PinRef& pin : byId[named.id]->pins) {
            if (const board::Component* c = parts.value(pin.component)) {
                net.pins.emplace_back(u8(board::referenceOf(circuit, *c, pin.path)), u8(pin.number));
            }
        }
    }
    return all;
}

} // namespace

void defineBoard(py::module_& m) {
    py::class_<PyBoard, PyDocument> cls(m, "Board", "A circuit board document. A preview: its file format may still change.");
    py::class_<PyBoardPage> page(m, "BoardPage", "A page of a board's circuit. Places are (x, y) in mm from the lower left corner, "
                                                 "rounded to the grid of 2.54 mm that all symbols and wires stand on.");
    py::class_<PyBoardComponent> component(m, "BoardComponent", "A part of a board's circuit.");

    py::class_<PyNet>(m, "Net", "Pins that are connected, as they were when asked for.")
        .def_readonly("name", &PyNet::name)
        .def_readonly("pins", &PyNet::pins, "A list of (reference, pin number).")
        .def("__repr__", [](const PyNet& n) { return "<Net " + n.name + ", " + std::to_string(n.pins.size()) + " pins>"; });

    component
        .def_property("reference", [](const PyBoardComponent& c) { return u8(c.get().reference); },
                      [](const PyBoardComponent& c, const std::string& v) { c.edit(QStringLiteral("Reference"), [&](auto& x) { x.reference = q(v); }); })
        .def_property("value", [](const PyBoardComponent& c) { return u8(c.get().value); },
                      [](const PyBoardComponent& c, const std::string& v) { c.edit(QStringLiteral("Value"), [&](auto& x) { x.value = q(v); }); })
        .def_property("part_number", [](const PyBoardComponent& c) { return u8(c.get().partNumber); },
                      [](const PyBoardComponent& c, const std::string& v) { c.edit(QStringLiteral("Part Number"), [&](auto& x) { x.partNumber = q(v); }); })
        .def_property("footprint", [](const PyBoardComponent& c) { return u8(c.get().footprint); },
                      [](const PyBoardComponent& c, const std::string& v) { c.edit(QStringLiteral("Footprint"), [&](auto& x) { x.footprint = q(v); }); })
        .def_property("do_not_fit", [](const PyBoardComponent& c) { return c.get().doNotFit; },
                      [](const PyBoardComponent& c, bool on) { c.edit(QStringLiteral("Do Not Fit"), [&](auto& x) { x.doNotFit = on; }); },
                      "Whether it is left off the finished board.")
        .def_property_readonly("symbol", [](const PyBoardComponent& c) { return u8(c.get().symbol); })
        .def_property_readonly("part", [](const PyBoardComponent& c) { return u8(c.get().part); },
                               "The library's component it was placed as, by the name of the board's copy; \"\" for a symbol alone.")
        .def_property_readonly("fields", [](const PyBoardComponent& c) {
            py::dict all;
            for (const board::Field& f : c.get().fields) {
                all[py::str(u8(f.name))] = u8(f.value);
            }
            return all;
        }, "What else is known of it, by name.")
        .def_property_readonly("pins", [](const PyBoardComponent& c) {
            const board::Design& design = c.board.board().design();
            const QString& symbol = c.get().symbol;
            py::dict all;
            for (const electrical::Page& on : design.circuit.pages) {
                for (const electrical::PlacedSymbol& s : on.symbols) {
                    if (s.part == c.id) {
                        for (const electrical::Pin& pin : design.symbols->pins(symbol, s.unit)) {
                            all[py::str(u8(pin.number))] = mm(s.pose.apply(pin.at));
                        }
                    }
                }
            }
            return all;
        }, "Where wires meet its pins, by number: (x, y) on the page it is drawn on.")
        .def("remove", [](const PyBoardComponent& c) {
            c.get();
            c.board.board().transact(QStringLiteral("Delete"), [&](board::Design& design) {
                design.circuit.components.removeIf([&](const board::Component& x) { return x.id == c.id; });
                for (electrical::Page& on : design.circuit.pages) {
                    if (std::ranges::any_of(std::as_const(on).symbols, [&](const auto& s) { return s.part == c.id; })) {
                        on.symbols.removeIf([&](const auto& s) { return s.part == c.id; });
                    }
                }
                return true;
            });
        }, "Takes it out of the circuit and off its page. Wires stay.")
        .def("__eq__", [](const PyBoardComponent& a, const PyBoardComponent& b) { return a.board == b.board && a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyBoardComponent& c) { return qHash(c.id); })
        .def("__repr__", [](const PyBoardComponent& c) {
            const board::Component& x = c.get();
            return "<BoardComponent " + u8(x.reference) + (x.value.isEmpty() ? "" : " " + u8(x.value)) + ">";
        });

    page.def_property("name", [](const PyBoardPage& p) { return u8(p.get().name); },
                      [](const PyBoardPage& p, const std::string& name) { draw(p, QStringLiteral("Rename Page"), [&](auto&, auto& on) { on.name = q(name); }); })
        .def("place", &place, "part"_a, "at"_a, py::kw_only(), "reference"_a = "", "value"_a = "", "footprint"_a = "",
             "turns"_a = 0, "mirrored"_a = false, "unit"_a = 1,
             "Places a new component and returns it. part is one of a library, from find_parts() or library_part(), or the name of a "
             "symbol from standard_symbols(). The board gets a copy of everything the part is made of. Without a reference it gets the "
             "next free one (R1, R2, ...). turns: quarter turns counter-clockwise. component.pins says where its pins are then.")
        .def("wire", [](const PyBoardPage& p, const py::args& points) {
            if (points.size() < 2) {
                throw Error("A wire needs two places or more.");
            }
            std::vector<Point> at;
            for (const py::handle& point : points) {
                at.push_back(onGrid(point));
            }
            draw(p, QStringLiteral("Wire"), [&](auto&, electrical::Page& on) {
                for (size_t i = 1; i < at.size(); ++i) {
                    if (at[i] != at[i - 1]) {
                        on.lines.append({QUuid::createUuid(), at[i - 1], at[i]});
                    }
                }
            });
        }, "Draws a wire through the places given, straight from each to the next. It joins what stands at its ends or on it; "
           "wires that only cross are not joined, see junction().")
        .def("junction", [](const PyBoardPage& p, const py::object& at) {
            const Point point = onGrid(at);
            draw(p, QStringLiteral("Junction"), [&](auto&, electrical::Page& on) { on.junctions.append({QUuid::createUuid(), point}); });
        }, "at"_a, "Joins the wires that cross there.")
        .def("label", [](const PyBoardPage& p, const std::string& text, const py::object& at) {
            const Point point = onGrid(at);
            if (q(text).trimmed().isEmpty()) {
                throw Error("A label needs a name.");
            }
            draw(p, QStringLiteral("Label"), [&](auto&, electrical::Page& on) { on.labels.append({.id = QUuid::createUuid(), .at = point, .text = q(text).trimmed()}); });
        }, "text"_a, "at"_a, "Names the wire there. Wires of one name are one net, on other pages too.")
        .def("supply", [](const PyBoardPage& p, const std::string& name, const py::object& at, const std::string& symbol, int turns) {
            if (q(name).trimmed().isEmpty()) {
                throw Error("A supply needs a name.");
            }
            draw(p, QStringLiteral("Supply"), [&](board::Design& design, electrical::Page& on) {
                if (!symbolIn(design, q(symbol)).supply) {
                    fail(QStringLiteral("%1 is no supply symbol.").arg(q(symbol)));
                }
                on.supplies.append({QUuid::createUuid(), q(name).trimmed(), q(symbol), poseOf(at, turns, false)});
            });
        }, "name"_a, "at"_a, py::kw_only(), "symbol"_a = "supply", "turns"_a = 0,
           "Puts a supply or ground there: everything of its name is one net, all over the design.")
        .def("no_connect", [](const PyBoardPage& p, const py::object& at) {
            const Point point = onGrid(at);
            draw(p, QStringLiteral("Not Connected"), [&](auto&, electrical::Page& on) { on.openMarks.append({QUuid::createUuid(), point}); });
        }, "at"_a, "Marks the pin there as open on purpose.")
        .def("__repr__", [](const PyBoardPage& p) { return "<BoardPage '" + u8(p.get().name) + "'>"; });

    cls.def_property_readonly("pages", [](const PyBoard& b) {
           std::vector<PyBoardPage> all;
           for (const electrical::Page& p : b.board().circuit().pages) {
               all.push_back({b, p.id});
           }
           return all;
       }, "The pages in their order, those of blocks among them.")
        .def("page", [](const PyBoard& b, const py::object& which) -> PyBoardPage {
            const auto& pages = b.board().circuit().pages;
            if (py::isinstance<py::int_>(which)) {
                const int number = which.cast<int>();
                if (number < 1 || number > pages.size()) {
                    fail(QStringLiteral("There are %1 pages.").arg(pages.size()));
                }
                return {b, pages[number - 1].id};
            }
            const QString name = q(which.cast<std::string>());
            const auto it = std::ranges::find(pages, name, &electrical::Page::name);
            if (it == pages.end()) {
                fail(QStringLiteral("There is no page called %1.").arg(name));
            }
            return {b, it->id};
        }, "which"_a, "A page by its number, from 1, or by its name.")
        .def("add_page", [](const PyBoard& b, const std::string& name) -> PyBoardPage {
            const QUuid id = QUuid::createUuid();
            b.board().transact(QStringLiteral("New Page"), [&](board::Design& design) {
                auto& pages = design.circuit.pages;
                pages.append(electrical::Page{.id = id, .name = name.empty() ? QStringLiteral("Page %1").arg(pages.size() + 1) : q(name)});
                return true;
            });
            return {b, id};
        }, "name"_a = "")
        .def_property_readonly("components", [](const PyBoard& b) {
            std::vector<PyBoardComponent> all;
            for (const board::Component& c : b.board().circuit().components) {
                all.push_back({b, c.id});
            }
            return all;
        })
        .def("component", [](const PyBoard& b, const std::string& reference) -> PyBoardComponent {
            const auto& all = b.board().circuit().components;
            const auto it = std::ranges::find(all, q(reference), &board::Component::reference);
            if (it == all.end()) {
                fail(QStringLiteral("There is no component called %1.").arg(q(reference)));
            }
            return {b, it->id};
        }, "reference"_a)
        .def_property_readonly("nets", &netsOf, "What is connected with what, by name.")
        .def("net", [](const PyBoard& b, const std::string& name) {
            for (PyNet& net : netsOf(b)) {
                if (net.name == name) {
                    return net;
                }
            }
            fail(QStringLiteral("There is no net called %1.").arg(q(name)));
        }, "name"_a)
        .def_property_readonly("open_pins", [](const PyBoard& b) {
            const board::Circuit& circuit = b.board().circuit();
            std::vector<std::pair<std::string, std::string>> all;
            for (const board::OpenPin& open : b.board().drawn().open) {
                if (const board::Component* c = open.marked ? nullptr : board::component(circuit, open.pin.component)) {
                    all.emplace_back(u8(board::referenceOf(circuit, *c, open.pin.path)), u8(open.pin.number));
                }
            }
            return all;
        }, "Pins with nothing on them that are not marked with no_connect(): a list of (reference, pin number).")
        .def_property_readonly("problems", [](const PyBoard& b) {
            std::vector<std::string> all;
            for (const board::Finding& f : b.board().drawn().findings) {
                all.push_back(u8(f.text));
            }
            return all;
        }, "What is drawn but cannot mean anything, in words.");

    defineLayout(m, cls);
    defineRules(m, cls);
    defineLibrary(m);

    m.def("standard_symbols", [] {
        py::dict all;
        for (const QString& name : electrical::standardSymbols().names()) {
            all[py::str(u8(name))] = u8(electrical::standardSymbols().find(name)->title);
        }
        return all;
    }, "The symbols for circuits that come with the program: their names and titles.");
}

} // namespace bl::python
