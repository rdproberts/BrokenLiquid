#include "python/Api.h"

#include "board/Component.h"
#include "board/PageEdit.h"
#include "drawing/Output.h"

#include <QFileInfo>
#include <QSaveFile>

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

// Another unit of a component that is on a page already.
PyBoardComponent placeUnit(const PyBoardPage& page, const PyBoardComponent& c, int unit, const electrical::Pose& pose) {
    if (!(c.board == page.board)) {
        throw Error("That component is on another board.");
    }
    const board::Circuit& circuit = page.board.board().circuit();
    const electrical::Symbol* symbol = page.board.board().design().symbols->find(c.get().symbol);
    if (!symbol || unit < 1 || unit > symbol->units.size()) {
        fail(QStringLiteral("%1 has %2 units.").arg(c.get().reference).arg(symbol ? symbol->units.size() : 0));
    }
    for (const electrical::Page& on : circuit.pages) {
        if (std::ranges::any_of(on.symbols, [&](const auto& s) { return s.part == c.id && s.unit == unit; })) {
            fail(QStringLiteral("Unit %1 of %2 is on %3 already.").arg(unit).arg(c.get().reference, on.name));
        }
    }
    draw(page, QStringLiteral("Place %1").arg(c.get().reference),
         [&](board::Design&, electrical::Page& on) { on.symbols.append({QUuid::createUuid(), c.id, unit, pose}); });
    return c;
}

// The symbols of a component, by page.
QHash<QUuid, QSet<QUuid>> symbolsOf(const PyBoardComponent& c, int unit) {
    QHash<QUuid, QSet<QUuid>> all;
    for (const electrical::Page& on : c.board.board().circuit().pages) {
        for (const electrical::PlacedSymbol& s : on.symbols) {
            if (s.part == c.id && (unit == 0 || s.unit == unit)) {
                all[on.id].insert(s.id);
            }
        }
    }
    return all;
}

const electrical::PlacedSymbol& symbolOf(const PyBoardComponent& c, int unit) {
    c.get();
    for (const electrical::Page& on : c.board.board().circuit().pages) {
        for (const electrical::PlacedSymbol& s : on.symbols) {
            if (s.part == c.id && s.unit == unit) {
                return s;
            }
        }
    }
    fail(unit == 1 ? QStringLiteral("%1 is on no page.").arg(c.get().reference)
                   : QStringLiteral("Unit %1 of %2 is on no page.").arg(unit).arg(c.get().reference));
}

// Turns, mirrors or moves units of a component, each about its own place.
void pose(const PyBoardComponent& c, const QString& label, int unit, const std::function<electrical::Pose(const electrical::Pose&)>& by) {
    symbolOf(c, unit == 0 ? 1 : unit);
    c.board.board().transact(label, [&](board::Design& design) {
        bool any = false;
        for (const auto& [page, ids] : symbolsOf(c, unit).asKeyValueRange()) {
            for (const QUuid& id : ids) {
                const auto& on = design.circuit.pages.at(board::pageAt(design.circuit, page)).symbols;
                electrical::Stretched how;
                any |= board::moveWired(design, page, {id}, by(std::ranges::find(on, id, &electrical::PlacedSymbol::id)->pose), how);
                if (!how.problem.isEmpty()) fail(how.problem);
            }
        }
        return any;
    });
}

// Puts copies of components on a page, everything between them in the same arrangement.
std::vector<PyBoardComponent> copyTo(const PyBoardPage& page, const std::vector<PyBoardComponent>& what, const py::object& by) {
    const Point way = onGrid(by);
    if (what.empty()) {
        return {};
    }
    QSet<QUuid> ids;
    QUuid from;
    for (const PyBoardComponent& c : what) {
        if (!(c.board == what.front().board)) {
            throw Error("The components to copy are on different boards.");
        }
        for (const auto& [on, symbols] : symbolsOf(c, 0).asKeyValueRange()) {
            if (!from.isNull() && on != from) {
                throw Error("The components to copy are on different pages.");
            }
            from = on;
            ids += symbols;
        }
    }
    if (ids.isEmpty()) {
        throw Error("The components to copy are on no page.");
    }
    const board::Design copied = board::excerpt(what.front().board.board().design(), from, ids);
    page.get();
    std::vector<PyBoardComponent> made;
    page.board.board().transact(QStringLiteral("Copy"), [&](board::Design& design) {
        const qsizetype before = design.circuit.components.size();
        board::paste(design, page.id, copied, {way});
        for (qsizetype i = before; i < design.circuit.components.size(); ++i) {
            made.push_back({page.board, design.circuit.components.at(i).id});
        }
        return true;
    });
    return made;
}

PyBoardComponent place(const PyBoardPage& page, const py::object& what, const py::object& at, const std::string& reference,
                       const std::string& value, const std::string& footprint, int turns, bool mirrored, int unit) {
    if (py::isinstance<PyBoardComponent>(what)) {
        if (!reference.empty() || !value.empty() || !footprint.empty()) {
            throw Error("A component that is placed already keeps its reference, value and footprint.");
        }
        return placeUnit(page, what.cast<PyBoardComponent>(), unit, poseOf(at, turns, mirrored));
    }
    std::string found;
    if (const board::WholePart* whole = libraryPart(what, &found)) {
        return placeWhole(page, *whole, reference, value.empty() ? found : value, footprint, poseOf(at, turns, mirrored), unit);
    }
    if (py::isinstance<py::dict>(what)) {
        const auto symbol = std::make_shared<const electrical::Symbol>(symbolGiven(what));
        if (symbol->supply) {
            throw Error("That is a supply symbol: use supply().");
        }
        const board::LibraryPart own{.name = symbol->name, .symbol = symbol->name, .words = symbol->words};
        return placeWhole(page, {own, symbol}, reference, value, footprint, poseOf(at, turns, mirrored), unit);
    }
    if (!py::isinstance<py::str>(what)) {
        throw Error("part is a component of a library, the name of a symbol, or a symbol as a dictionary.");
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
        .def_property_readonly("at", [](const PyBoardComponent& c) { return mm(symbolOf(c, 1).pose.at); }, "Where it is on its page: (x, y). Set it with move().")
        .def_property_readonly("turns", [](const PyBoardComponent& c) { return symbolOf(c, 1).pose.turns; }, "Quarter turns counter-clockwise.")
        .def_property_readonly("mirrored", [](const PyBoardComponent& c) { return symbolOf(c, 1).pose.mirrored; })
        .def("move", [](const PyBoardComponent& c, const py::object& at, int unit) {
            const Point to = onGrid(at);
            pose(c, QStringLiteral("Move"), unit, [&](const electrical::Pose& now) { return electrical::Pose{to - now.at}; });
        }, "at"_a, py::kw_only(), "unit"_a = 1, "Moves it to another place on its page. Wires stay where they are.")
        .def("turn", [](const PyBoardComponent& c, int turns, int unit) {
            pose(c, QStringLiteral("Turn"), unit, [&](const electrical::Pose& now) { return electrical::about(now.at, ((turns % 4) + 4) % 4, false); });
        }, "turns"_a = 1, py::kw_only(), "unit"_a = 1, "Turns it where it is, by quarter turns counter-clockwise.")
        .def("mirror", [](const PyBoardComponent& c, int unit) {
            pose(c, QStringLiteral("Mirror"), unit, [](const electrical::Pose& now) { return electrical::about(now.at, 0, true); });
        }, py::kw_only(), "unit"_a = 1, "Mirrors it left to right where it is.")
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
             "Places a new component and returns it. part is one of a library, from find_parts() or library_part(), the name of a "
             "symbol from standard_symbols(), or a symbol as a dictionary, as symbol_from_pins() makes. The board gets a copy of everything the part is made of. Without a reference it gets the "
             "next free one (R1, R2, ...). turns: quarter turns counter-clockwise. component.pins says where its pins are then. "
             "A component drawn in several units: give the one placed before as part, with the next unit.")
        .def("copy", &copyTo, "components"_a, "by"_a,
             "Copies components of one page, of this board or another, to this page, moved by (x, y). They get the next free references.")
        .def_property("number", [](const PyBoardPage& p) { return board::pageAt(p.board.board().circuit(), p.get().id) + 1; },
                      [](const PyBoardPage& p, int number) {
                          p.get();
                          const auto count = p.board.board().circuit().pages.size();
                          if (number < 1 || number > count) {
                              fail(QStringLiteral("There are %1 pages.").arg(count));
                          }
                          p.board.board().transact(QStringLiteral("Move Page"), [&](board::Design& design) { return board::movePage(design.circuit, p.id, number - 1); });
                      }, "Its place among the pages, from 1. Set it to move the page there.")
        .def_property("paper", [](const PyBoardPage& p) { return std::string(drawing::sizeOf(p.get().paper).name); },
                      [](const PyBoardPage& p, const std::string& name) {
                          const drawing::Paper paper = paperFrom(name);
                          draw(p, QStringLiteral("Page Properties"), [&](auto&, electrical::Page& on) { on.paper = paper; on.format = {}; });
                      }, "\"A3\", \"ANSI B\" ...")
        .def_property("portrait", [](const PyBoardPage& p) { return p.get().portrait; },
                      [](const PyBoardPage& p, bool on) { draw(p, QStringLiteral("Page Properties"), [&](auto&, electrical::Page& page) { page.portrait = on; page.format = {}; }); })
        .def("remove", [](const PyBoardPage& p) {
            p.get();
            if (p.board.board().circuit().pages.size() < 2) {
                throw Error("A circuit needs a page.");
            }
            p.board.board().transact(QStringLiteral("Delete Page"), [&](board::Design& design) { return board::deletePage(design.circuit, p.id); });
        }, "Takes the page out of the circuit, and the components that are drawn on it alone.")
        .def("export", [](const PyBoardPage& p, const py::object& path) {
            const QString to = outputPath(path);
            if (QFileInfo(to).suffix().compare(QLatin1String("svg"), Qt::CaseInsensitive) != 0) {
                throw Error("A page of a circuit is exported as an .svg file.");
            }
            const board::BoardDocument& d = p.board.board();
            const QByteArray data = drawing::svgOf(board::displayOf(d.design(), board::pageAt(d.circuit(), p.get().id), d.title()), p.get().name);
            QSaveFile file(to);
            if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
                fail(QStringLiteral("Cannot write %1: %2").arg(to, file.errorString()));
            }
        }, "path"_a, "Saves the page with its border and title block as an .svg file.")
        .def("wire", [](const PyBoardPage& p, const py::args& points) {
            if (points.size() < 2) {
                throw Error("A wire needs two places or more.");
            }
            std::vector<Point> at;
            const auto& design = p.board.board().design();
            bool named = false;
            for (const py::handle& point : points) {
                if (!py::isinstance<py::str>(point)) {
                    at.push_back(onGrid(point));
                    continue;
                }
                named = true;
                const QString name = q(point.cast<std::string>());
                std::optional<Point> found;
                for (const auto& s : p.get().symbols) {
                    const auto* c = board::component(design.circuit, s.part);
                    if (!c) continue;
                    for (const auto& pin : design.symbols->pins(c->symbol, s.unit)) {
                        if (c->reference + '.' + pin.number != name) continue;
                        if (found) fail(QStringLiteral("Pin %1 occurs twice. Give its position.").arg(name));
                        found = s.pose.apply(pin.at);
                    }
                }
                if (!found) fail(QStringLiteral("No pin %1 on this page. Give a pin such as R1.2.").arg(name));
                at.push_back(*found);
            }
            if (named && at.size() == 2) {
                auto space = board::wireSpace(design, p.get());
                electrical::avoidOthers(space, p.get(), board::pinsIn(design), at.front(), at.back());
                at = electrical::wirePath(at.front(), at.back(), space);
                if (at.size() < 2) throw Error("No clear wire path. Give the corners or move a symbol.");
            }
            draw(p, QStringLiteral("Wire"), [&](auto&, electrical::Page& on) { electrical::addWire(on, at); });
        }, "Draws a wire between pins, e.g. page.wire('R1.2', 'U1.7'), with square corners around symbols. "
           "Give (x, y) places in mm for explicit corners or ends. Pure coordinate paths use straight segments. "
           "A crossing needs junction() to join.")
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
            QUuid id;
            b.board().transact(QStringLiteral("New Page"), [&](board::Design& design) {
                id = board::addPage(design, name.empty() ? QStringLiteral("Page %1").arg(design.circuit.pages.size() + 1) : q(name));
                return true;
            });
            return {b, id};
        }, "name"_a = "", "Adds an empty page at the end, with the paper of the one before it.")
        .def_property("symbol_style", [](const PyBoard& b) { return b.board().design().drafting.symbols == electrical::SymbolStyle::Ansi ? "ANSI" : "IEC"; },
                      [](const PyBoard& b, const std::string& name) {
                          const QString style = q(name).toUpper();
                          if (style != QLatin1String("IEC") && style != QLatin1String("ANSI")) {
                              throw Error("The symbols are \"IEC\", the international ones, or \"ANSI\", the American ones.");
                          }
                          b.board().transact(QStringLiteral("Symbols"), [&](board::Design& design) {
                              design.drafting.symbols = style == QLatin1String("ANSI") ? electrical::SymbolStyle::Ansi : electrical::SymbolStyle::Iec;
                              return true;
                          });
                      }, "How all symbols are drawn: \"IEC\" or \"ANSI\".")
        .def_property("sheet_standard", [](const PyBoard& b) { return b.board().design().drafting.standard == drawing::DraftingStandard::Ansi ? "ANSI" : "ISO"; },
                      [](const PyBoard& b, const std::string& name) {
                          const drawing::DraftingStandard standard = standardFrom(name);
                          b.board().transact(QStringLiteral("Page Properties"), [&](board::Design& design) { design.drafting.standard = standard; return true; });
                      }, "Of the borders and title blocks of all pages: \"ISO\" or \"ANSI\".")
        .def_property("title_block", [](const PyBoard& b) { return propertiesOf(b.board().design().drafting.title); },
                      [](const PyBoard& b, const py::dict& values) {
                          const std::vector<doc::CustomProperty> title = propertiesFrom(values);
                          b.board().transact(QStringLiteral("Edit Title Block"), [&](board::Design& design) { design.drafting.title = title; return true; });
                      }, "What the title blocks of all pages say: {\"Title\": ..., \"DrawnBy\": ...}. Set a whole new one to change them.")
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
