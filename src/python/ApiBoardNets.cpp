#include "python/ApiBoardPage.h"

#include "board/BusJoin.h"
#include "board/Supplies.h"
#include "core/Settings.h"
#include "electrical/BusName.h"

#include <algorithm>

namespace bl::python {
namespace {

using namespace py::literals;
using board::Design;
using electrical::Page;
using planar::Point;

// A name, a supply or a "not connected" mark on a page.
struct PyMark {
    PyBoardPage page;
    QUuid id;

    template <class F> auto visit(F&& look) const {
        const Page& on = page.get();
        if (const auto l = std::ranges::find(on.labels, id, &electrical::Label::id); l != on.labels.end()) {
            return look(*l);
        }
        if (const auto s = std::ranges::find(on.supplies, id, &electrical::Supply::id); s != on.supplies.end()) {
            return look(*s);
        }
        if (const auto m = std::ranges::find(on.openMarks, id, &electrical::OpenMark::id); m != on.openMarks.end()) {
            return look(*m);
        }
        throw Error("It has been deleted.");
    }
};

Point placeOf(const electrical::Label& l) { return l.at; }
Point placeOf(const electrical::Supply& s) { return s.pose.at; }
Point placeOf(const electrical::OpenMark& m) { return m.at; }
QString nameOf(const electrical::Label& l) { return l.text; }
QString nameOf(const electrical::Supply& s) { return s.name; }
QString nameOf(const electrical::OpenMark&) { return {}; }
std::string kindOf(const electrical::Label& l) { return l.port ? "port" : electrical::isBus(l.text) ? "bus" : "label"; }
std::string kindOf(const electrical::Supply&) { return "supply"; }
std::string kindOf(const electrical::OpenMark&) { return "not connected"; }

electrical::Label& labelIn(Design& design, const PyMark& mark) {
    Page& on = design.circuit.pages[board::pageAt(design.circuit, mark.page.id)];
    const auto it = std::ranges::find(on.labels, mark.id, &electrical::Label::id);
    if (it == on.labels.end()) {
        throw Error("Only a label has that.");
    }
    return *it;
}

QString nameFrom(const std::string& text) {
    const QString name = q(text).trimmed();
    if (name.isEmpty()) {
        throw Error("A label needs a name.");
    }
    if (const QString why = electrical::faultOf(name); !why.isEmpty()) {
        fail(why);
    }
    return name;
}

// One undo step. Two nets that somebody named become one only when that is asked for.
void change(const PyBoardPage& page, const QString& label, bool join, const std::function<bool(Design&)>& what) {
    page.get();
    board::BoardDocument& document = page.board.board();
    const Design& before = document.design();
    document.transact(label, what, [&](const Design& now, const board::Drawn&) {
        if (const auto effect = board::effectOf(before.circuit, now.circuit); effect.joinsNames && !join) {
            fail(QStringLiteral("%1 Give join=True if that is meant.").arg(effect.text()));
        }
        return true;
    });
}

PyMark label(const PyBoardPage& page, const std::string& text, const py::object& at, bool everywhere, std::optional<int> turns, bool join) {
    const Point point = placeOn(page, at);
    const QString name = nameFrom(text);
    QUuid id;
    change(page, QStringLiteral("Label"), join, [&](Design& design) {
        id = board::addLabel(design, page.id, point, name, !everywhere, turns);
        return true;
    });
    return {page, id};
}

void wire(const PyBoardPage& p, const py::args& points, const std::string& name, bool everywhere, bool join) {
    if (points.size() < 2) {
        throw Error("A wire needs two places or more.");
    }
    std::vector<Point> at;
    const Design& design = p.board.board().design();
    bool named = false;
    for (const py::handle& point : points) {
        named |= py::isinstance<py::str>(point);
        at.push_back(placeOn(p, point));
    }
    if (named && at.size() == 2) {
        auto space = board::wireSpace(design, p.get());
        electrical::avoidOthers(space, p.get(), board::pinsIn(design), at.front(), at.back());
        at = electrical::wirePath(at.front(), at.back(), space);
        if (at.size() < 2) {
            throw Error("No clear wire path. Give the corners or move a symbol.");
        }
    }
    const QString text = name.empty() ? QString() : nameFrom(name);
    if (electrical::isBus(text)) {
        fail(QStringLiteral("%1 stands for several signals: draw a bus().").arg(text));
    }
    change(p, QStringLiteral("Wire"), join || text.isEmpty(), [&](Design& next) {
        Page& on = next.circuit.pages[board::pageAt(next.circuit, p.id)];
        electrical::addWire(on, at);
        if (!text.isEmpty()) {
            const board::Meeting end = board::meetingAt(design, {}, p.id, at.back());
            board::addLabel(next, p.id, board::spotFor(on, at, text, end.empty()), text, !everywhere);
        }
        return true;
    });
}

std::shared_ptr<const electrical::Symbol> supplySymbol(const Design& design, const QString& name, const py::object& given) {
    if (py::isinstance<py::dict>(given)) {
        return std::make_shared<const electrical::Symbol>(symbolGiven(given));
    }
    const QStringList folders = board::symbolFolders(board::Libraries::global());
    const auto usual = [&](const QString& symbol) { return board::supplySymbol(design, folders, symbol); };
    if (!given.is_none()) {
        const QString wanted = q(given.cast<std::string>());
        if (const auto symbol = usual(wanted)) {
            return symbol;
        }
        if (design.symbols->find(wanted) || electrical::standardSymbols().find(wanted)) {
            fail(QStringLiteral("%1 is no supply symbol.").arg(wanted));
        }
        fail(QStringLiteral("There is no supply symbol called %1: supply_symbols() lists them.").arg(wanted));
    }
    for (const board::SupplyKind& kind : board::suppliesOf(Settings::global())) {
        if (kind.name == name) {
            if (const auto symbol = usual(kind.symbol)) {
                return symbol;
            }
        }
    }
    return usual(board::isGround(name, {}) ? QStringLiteral("ground") : QStringLiteral("supply"));
}

PyMark supply(const PyBoardPage& page, const std::string& text, const py::object& at, const py::object& symbol, int turns, bool join) {
    if (q(text).trimmed().isEmpty()) {
        throw Error("A supply needs a name.");
    }
    const QString name = nameFrom(text);
    if (electrical::isBus(name)) {
        fail(QStringLiteral("%1 is the name of a bus, and a supply is one net.").arg(name));
    }
    const Point point = placeOn(page, at);
    const auto drawn = supplySymbol(page.board.board().design(), name, symbol);
    if (!drawn->supply) {
        fail(QStringLiteral("%1 is no supply symbol.").arg(drawn->name));
    }
    QUuid id;
    change(page, QStringLiteral("Supply"), join, [&](Design& design) {
        id = board::addSupply(design, page.id, {point, ((turns % 4) + 4) % 4}, name, *drawn);
        return true;
    });
    return {page, id};
}

PyMark noConnect(const PyBoardPage& page, const py::object& at) {
    const Point point = placeOn(page, at);
    const board::BoardDocument& document = page.board.board();
    const board::Meeting there = board::meetingAt(document.design(), document.drawn(), page.id, point);
    if (there.pin.isEmpty()) {
        throw Error("There is no pin at that place to be marked.");
    }
    if (!there.net.isNull()) {
        fail(QStringLiteral("Pin %1 is connected%2.").arg(there.pin, there.named ? QStringLiteral(" to %1").arg(there.name) : QString()));
    }
    for (const electrical::OpenMark& mark : page.get().openMarks) {
        if (mark.at == point) {
            return {page, mark.id};
        }
    }
    const QUuid id = QUuid::createUuid();
    change(page, QStringLiteral("Not Connected"), true, [&](Design& design) {
        design.circuit.pages[board::pageAt(design.circuit, page.id)].openMarks.append({id, point});
        return true;
    });
    return {page, id};
}

std::optional<PyMark> bus(const PyBoardPage& page, const py::args& points, const std::string& name, bool everywhere) {
    if (points.size() < 2) {
        throw Error("A bus needs two places or more.");
    }
    std::vector<Point> at;
    for (const py::handle& point : points) {
        at.push_back(onGrid(point));
    }
    const QString text = name.empty() ? QString() : nameFrom(name);
    if (!text.isEmpty() && !electrical::isBus(text)) {
        fail(QStringLiteral("%1 is the name of one net. A bus is written D[0..7], D[7..0] or I2C{SDA SCL}.").arg(text));
    }
    QUuid id;
    change(page, QStringLiteral("Bus"), false, [&](Design& design) {
        electrical::addBus(design.circuit.pages[board::pageAt(design.circuit, page.id)], at);
        if (!text.isEmpty()) {
            id = board::addLabel(design, page.id, at.back(), text, !everywhere);
        }
        return true;
    });
    return id.isNull() ? std::nullopt : std::optional(PyMark{page, id});
}

QUuid busIn(const PyBoardPage& page, const py::object& which) {
    if (py::isinstance<PyMark>(which)) {
        const auto mark = which.cast<PyMark>();
        if (mark.page.id != page.id || mark.visit([](const auto& m) { return kindOf(m); }) != "bus") {
            throw Error("That is not the name of a bus on this page.");
        }
        return mark.id;
    }
    const QString name = q(which.cast<std::string>()).trimmed();
    for (const electrical::Label& l : page.get().labels) {
        if (l.text == name && electrical::isBus(name)) {
            return l.id;
        }
    }
    fail(QStringLiteral("There is no bus called %1 on this page.").arg(name));
}

py::list joinBus(const PyBoardPage& page, const py::object& which, const PyBoardComponent& component, const py::object& start,
                 const py::object& pins, const std::vector<std::string>& signalNames, bool reversed) {
    const auto numberOf = [](const py::handle& h) { return q(py::str(h).cast<std::string>()); };
    board::BusJoin how{.page = page.id, .bus = busIn(page, which), .reversed = reversed};
    if (!pins.is_none()) {
        for (const py::handle& pin : pins) {
            how.pins << numberOf(pin);
        }
    }
    if (how.pins.isEmpty() && start.is_none()) {
        throw Error("Give one pin as start, or all of them as pins.");
    }
    how.start = start.is_none() ? QString() : numberOf(start);
    for (const std::string& name : signalNames) {
        how.signalNames << electrical::signalsOf(nameFrom(name));
    }
    const QString pin = how.pins.isEmpty() ? how.start : how.pins.front();
    const Design& design = page.board.board().design();
    for (const electrical::PlacedSymbol& s : page.get().symbols) {
        if (s.part == component.id && component.board == page.board &&
            std::ranges::any_of(design.symbols->pins(component.get().symbol, s.unit), [&](const electrical::Pin& p) { return p.number == pin; })) {
            how.symbol = s.id;
        }
    }
    if (how.symbol.isNull()) {
        fail(QStringLiteral("There is no pin %1.%2 on this page.").arg(component.get().reference, pin));
    }
    board::BusJoined done;
    change(page, QStringLiteral("Join Bus to Pins"), false, [&](Design& next) {
        done = board::joinBus(next, how);
        if (!done.problem.isEmpty()) {
            fail(done.problem);
        }
        return true;
    });
    py::list rows;
    for (const board::BusRow& row : done.rows) {
        rows.append(py::make_tuple(u8(row.signal), u8(row.pin), u8(row.kept)));
    }
    return rows;
}

const char* wordOf(board::NetPlace::Kind kind) {
    using enum board::NetPlace::Kind;
    return kind == Port     ? "port"
         : kind == Bus      ? "bus"
         : kind == Supply   ? "supply"
         : kind == BoxPin   ? "block pin"
         : kind == New      ? "new label"
                            : "label";
}

// Does it, or only says what it would do.
py::list renamed(const PyBoard& b, const QString& label, bool join, bool preview, const std::function<board::Renaming(Design&)>& how) {
    board::BoardDocument& document = b.board();
    Design trial = document.design();
    const board::Renaming plan = how(trial);
    if (!plan.problem.isEmpty()) {
        fail(plan.problem);
    }
    if (!preview) {
        if (!plan.effect.empty() && !join) {
            fail(QStringLiteral("%1 Give join=True if that is meant.").arg(plan.effect.text()));
        }
        document.transact(label, [&](Design& design) {
            design = trial;
            return true;
        });
    }
    py::list places;
    for (const board::NetPlace& place : plan.places) {
        const int page = board::pageAt(document.circuit(), place.page);
        places.append(py::make_tuple(u8(document.circuit().pages[page].name), wordOf(place.kind), u8(place.was), u8(place.now)));
    }
    return places;
}

} // namespace

void defineNets(py::module_& m, py::class_<PyBoard, PyDocument>& cls, py::class_<PyBoardPage>& page) {
    py::class_<PyMark>(m, "PageMark", "A name, a supply or a \"not connected\" mark on a page of a circuit.")
        .def_property_readonly("kind", [](const PyMark& k) { return k.visit([](const auto& x) { return kindOf(x); }); },
                               "\"label\", \"bus\" (the name of one), \"port\", \"supply\" or \"not connected\".")
        .def_property_readonly("text", [](const PyMark& k) { return u8(k.visit([](const auto& x) { return nameOf(x); })); },
                               "The name as it is written. Board.rename_net() changes it everywhere, rename() here alone.")
        .def_property_readonly("at", [](const PyMark& k) { return mm(k.visit([](const auto& x) { return placeOf(x); })); }, "(x, y) on its page.")
        .def_property_readonly("page", [](const PyMark& k) { return k.page; })
        .def_property_readonly("net", [](const PyMark& k) -> std::optional<std::string> {
            const board::BoardDocument& d = k.page.board.board();
            const board::Meeting there = board::meetingAt(d.design(), d.drawn(), k.page.id, k.visit([](const auto& x) { return placeOf(x); }));
            return there.net.isNull() ? std::nullopt : std::optional(u8(there.name));
        }, "The name of the net it stands on; None when it is on nothing, or on a bus.")
        .def_property("everywhere", [](const PyMark& k) {
            return k.visit([]<class T>(const T& x) {
                if constexpr (std::is_same_v<T, electrical::Label>) {
                    return x.port || !x.onPage;
                } else {
                    return std::is_same_v<T, electrical::Supply>;
                }
            });
        }, [](const PyMark& k, bool on) {
            change(k.page, QStringLiteral("Label"), false, [&](Design& design) {
                labelIn(design, k).onPage = !on;
                return true;
            });
        }, "Whether a label holds on all pages, or on its own alone.")
        .def("rename", [](const PyMark& k, const std::string& text, bool join) {
            const QString name = nameFrom(text);
            change(k.page, QStringLiteral("Label"), join, [&](Design& design) {
                Page& on = design.circuit.pages[board::pageAt(design.circuit, k.page.id)];
                if (const auto s = std::ranges::find(on.supplies, k.id, &electrical::Supply::id); s != on.supplies.end()) {
                    if (electrical::isBus(name)) {
                        fail(QStringLiteral("%1 is the name of a bus, and a supply is one net.").arg(name));
                    }
                    s->name = name;
                } else {
                    labelIn(design, k).text = name;
                }
                return true;
            });
        }, "text"_a, py::kw_only(), "join"_a = false, "Another name for this one alone: what is on it leaves its net.")
        .def("move", [](const PyMark& k, const py::object& at, bool join) {
            const Point to = placeOn(k.page, at);
            const Point by = to - k.visit([](const auto& x) { return placeOf(x); });
            change(k.page, QStringLiteral("Move"), join, [&](Design& design) {
                electrical::Stretched how;
                if (!board::moveWired(design, k.page.id, {k.id}, {by}, how)) {
                    fail(how.problem);
                }
                return true;
            });
        }, "at"_a, py::kw_only(), "join"_a = false,
           "Puts it elsewhere: (x, y) or a pin. Wires stay with a label or a mark that is taken away; a supply takes them along.")
        .def("remove", [](const PyMark& k) {
            k.visit([](const auto&) {});
            change(k.page, QStringLiteral("Delete"), true, [&](Design& design) { return board::erase(design, k.page.id, {k.id}); });
        })
        .def("__eq__", [](const PyMark& a, const PyMark& b) { return a.page.board == b.page.board && a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyMark& k) { return qHash(k.id); })
        .def("__repr__", [](const PyMark& k) {
            const std::string text = u8(k.visit([](const auto& x) { return nameOf(x); }));
            return "<PageMark " + k.visit([](const auto& x) { return kindOf(x); }) + (text.empty() ? "" : " " + text) + ">";
        });

    page.def("wire", &wire, "label"_a = "", "everywhere"_a = true, "join"_a = false,
             "Draws a wire between pins, e.g. page.wire('R1.2', 'U1.7'), with square corners around symbols. Give (x, y) places in mm for "
             "explicit corners or ends. Pure coordinate paths use straight segments. A crossing needs junction() to join. label: a name "
             "for it, as label() gives one.");
    page.def("label", &label, "text"_a, "at"_a, py::kw_only(), "everywhere"_a = true, "turns"_a = py::none(), "join"_a = false,
             "Names the wire or pin there: at is (x, y) or a pin such as \"R1.2\". Wires of one name are one net, on other pages too; "
             "with everywhere=False on this page alone, and the net is called \"Page 1/SDA\" then. A name with several signals, such as "
             "D[0..7] or I2C{SDA SCL}, belongs on a bus. "
             "turns: the way it is written, in quarter turns; without it away from the wire's end. Raises an error when it would join two "
             "nets that have names already, unless join=True. Returns the PageMark.")
        .def("supply", &supply, "name"_a, "at"_a, py::kw_only(), "symbol"_a = py::none(), "turns"_a = 0, "join"_a = false,
             "Puts a supply or ground there, on (x, y) or a pin: everything of its name is one net, all over the design. symbol: one of "
             "supply_symbols(), or a symbol as a dictionary with \"supply\": True; without it the one that supplies() has for the name.")
        .def("no_connect", &noConnect, "at"_a, "Marks a pin as open on purpose: (x, y), or \"U1.4\". One that is connected raises an error.")
        .def_property_readonly("marks", [](const PyBoardPage& p) {
            std::vector<PyMark> all;
            const Page& on = p.get();
            for (const auto& l : on.labels) all.push_back({p, l.id});
            for (const auto& s : on.supplies) all.push_back({p, s.id});
            for (const auto& o : on.openMarks) all.push_back({p, o.id});
            return all;
        }, "The labels, supplies and \"not connected\" marks on it.")
        .def("bus", &bus, py::kw_only(), "name"_a = "", "everywhere"_a = true,
             "Draws a bus, a thick line for several signals, through these places, e.g. page.bus((50, 20), (50, 60), name='D[0..7]'), and "
             "returns the PageMark of its name. Wires are not joined to it by touching it: they get the name of a signal, as "
             "join_bus() does.")
        .def("join_bus", &joinBus, "bus"_a, "component"_a, "start"_a = py::none(), py::kw_only(), "pins"_a = py::none(),
             "signals"_a = std::vector<std::string>(), "reverse"_a = false,
             "Joins a bus to the pins of a component, each by a wire with the name of its signal. bus: its name, or the PageMark. start: "
             "one of the pins; the others are found by name (SDA with I2C.SDA), by number (D0 to D7 with A8 to A15) or by their "
             "place. pins: all of them, in the order of the signals. reverse: the other way round. signals: only these. Pins in use "
             "are left alone. Returns a list of (signal, pin, why it was left alone or \"\").");

    cls.def("rename_net", [](const PyBoard& b, const std::string& name, const std::string& to, bool join, bool preview) {
           const auto& nets = b.board().circuit().nets;
           const auto net = std::ranges::find(nets, q(name), &board::Net::name);
           if (net == nets.end()) {
               fail(QStringLiteral("There is no net called %1.").arg(q(name)));
           }
           return renamed(b, QStringLiteral("Rename Net"), join, preview, [id = net->id, &to](Design& d) { return board::renameNet(d, id, q(to)); });
       }, "name"_a, "to"_a, py::kw_only(), "join"_a = false, "preview"_a = false,
          "Gives a net another name wherever it is written, and returns these places: (page, kind, before, now). It stays the same net, with "
          "its tracks and its class. A net without a name of its own gets a label. Raises an error when another net has that name, unless "
          "join=True. preview: only says what would change.")
        .def("rename_bus", [](const PyBoard& b, const std::string& name, const std::string& to, bool join, bool preview) {
            for (const Page& on : b.board().circuit().pages) {
                for (const electrical::Label& l : on.labels) {
                    if (l.text == q(name).trimmed() && electrical::isBus(l.text)) {
                        return renamed(b, QStringLiteral("Rename Bus"), join, preview,
                                       [&](Design& d) { return board::renameBus(d, QUuid(on.id), QUuid(l.id), q(to)); });
                    }
                }
            }
            fail(QStringLiteral("There is no bus called %1.").arg(q(name)));
        }, "name"_a, "to"_a, py::kw_only(), "join"_a = false, "preview"_a = false,
           "The same for all signals of a bus: to is a name with as many signals, or another stem (\"Q\" for D[0..7]).");

    m.def("bus_signals", [](const std::string& name) {
        std::vector<std::string> all;
        for (const QString& signal : electrical::signalsOf(q(name))) {
            all.push_back(u8(signal));
        }
        return all;
    }, "name"_a, "The signals a bus's name stands for: D[0..7] is D0 to D7, D[7..0] the same from the other end, I2C{SDA SCL} is I2C.SDA "
                 "and I2C.SCL, and commas put several together. Any other name stands for itself.");
    m.def("supplies", [] {
        std::vector<std::pair<std::string, std::string>> all;
        for (const board::SupplyKind& kind : board::suppliesOf(Settings::global())) {
            all.emplace_back(u8(kind.name), u8(kind.symbol));
        }
        return all;
    }, "Your list of supplies to place: (name, symbol).");
    m.def("set_supplies", [](const std::optional<std::vector<std::pair<std::string, std::string>>>& list) {
        QList<board::SupplyKind> kinds;
        const QStringList folders = board::symbolFolders(board::Libraries::global());
        for (const auto& [name, symbol] : list.value_or(std::vector<std::pair<std::string, std::string>>())) {
            if (!board::supplySymbol({}, folders, q(symbol))) {
                fail(QStringLiteral("There is no supply symbol called %1: supply_symbols() lists them.").arg(q(symbol)));
            }
            kinds.append({q(name), q(symbol)});
        }
        try {
            board::keepSupplies(Settings::global(), list ? kinds : board::usualSupplies());
        } catch (const std::runtime_error& e) {
            throw Error(e.what());
        }
    }, "supplies"_a, "Keeps another list of supplies: (name, symbol) for each, in this order. None: the usual ones again.");
    m.def("supply_symbols", [] {
        py::dict all;
        for (const auto& symbol : board::supplySymbols({}, board::symbolFolders(board::Libraries::global()))) {
            all[py::str(u8(symbol->name))] = u8(symbol->title);
        }
        return all;
    }, "The symbols a supply can have, those of your libraries among them: their names and titles.");
}

} // namespace bl::python
