#pragma once

// A circuit without a fault, of any size, and the mistakes people make in one: for the electrical check, its benchmark and its
// picture. Every pin has a short wire with the name of its net.

#include "bench/NetFixture.h"
#include "board/CircuitCheck.h"

namespace bl::bench {

class CheckedCircuit {
public:
    Design design = newDesign({}, drawing::DraftingStandard::Iso);

    // `quads`: chips of four gates in a row, each gate driving the next. Seven parts or so go with each three of them.
    explicit CheckedCircuit(int quads = 2) {
        design.keep(Footprint{.name = QStringLiteral("Any")});
        design.keep(busChip());
        design.circuit.pages.front().name = QStringLiteral("Supply");
        const QUuid plug = part("connector-02", "J1", "9 V", on(14, 92)), fuse = part("fuse", "F1", "500 mA", on(30, 93));
        supply("GND", plug, "2");
        net("IN", plug, "1"), net("IN", fuse, "1"), supply("+9V", fuse, "2");
        const QUuid regulator = part("regulator", "U1", "5 V", on(52, 93));
        supply("+9V", regulator, "1"), supply("GND", regulator, "2"), supply("+5V", regulator, "3");
        for (int i = 0; i < 2; ++i) {
            const QUuid c = part("capacitor", QStringLiteral("C%1").arg(i + 1), "1u", on(80 + 22 * i, 93));
            supply(i ? "+5V" : "+9V", c, "1"), supply("GND", c, "2");
        }
        const QUuid header = part("connector-04", "J2", "Sensor", on(14, 70));
        net("SDA", header, "1"), net("SCL", header, "2"), mark(header, "3"), supply("GND", header, "4");
        for (int i = 0; i < 2; ++i) {
            const QUuid r = part("resistor", QStringLiteral("R%1").arg(i + 1), "4k7", on(38, 72 - 6 * i));
            supply("+5V", r, "1"), net(i ? "SCL" : "SDA", r, "2");
        }
        const QUuid button = part("push-button", "S1", "Start", on(66, 72)), pull = part("resistor", "R3", "10k", on(66, 66));
        supply("GND", button, "1"), net("S0", button, "2"), supply("+5V", pull, "1"), net("S0", pull, "2");
        const QUuid lamp = part("led", "D1", "red", on(94, 72)), drop = part("resistor", "R4", "1k", on(94, 66));
        net(QStringLiteral("S%1").arg(4 * quads), drop, "1"), net("LAMP", drop, "2"), net("LAMP", lamp, "2"), supply("GND", lamp, "1");
        const QUuid one = part("bus-chip", "U2", "Master", on(20, 36)), other = part("bus-chip", "U3", "Slave", on(60, 36));
        for (int i = 0; i < 16; ++i) {
            const QString name = (i < 8 ? "D%1" : "A%1");
            net(name.arg(i % 8), one, QString::number(i + 1)), net(name.arg(i % 8), other, QString::number(i + 1));
        }
        for (int i = 0; i < 2; ++i) {
            page().lines.append({QUuid::createUuid(), on(86, 40 - 6 * i), on(100, 40 - 6 * i), true});
            page().labels.append({.id = QUuid::createUuid(), .at = on(86, 40 - 6 * i), .text = i ? "A[0..7]" : "D[0..7]"});
        }
        for (int k = 0; k < quads; ++k) {
            if (k % 3 == 0) {
                addPage(design, QStringLiteral("Gates %1").arg(k / 3 + 1));
                m_page = static_cast<int>(design.circuit.pages.size()) - 1;
            }
            const int y = 92 - 34 * (k % 3);
            const QString reference = QStringLiteral("U%1").arg(k + 4);
            QUuid quad;
            const char* const pins[4][3]{{"1", "2", "3"}, {"4", "5", "6"}, {"9", "10", "8"}, {"12", "13", "11"}};
            for (int g = 0; g < 4; ++g) {
                quad = part("gate-nand-quad", reference, "74HC00", on(16 + 26 * g, y), g + 1, quad);
                net(QStringLiteral("S%1").arg(4 * k + g), quad, pins[g][0]);
                supply("+5V", quad, pins[g][1]);
                net(QStringLiteral("S%1").arg(4 * k + g + 1), quad, pins[g][2]);
            }
            part("gate-nand-quad", reference, "74HC00", on(122, y), 5, quad);
            supply("+5V", quad, "14"), supply("GND", quad, "7");
            const QUuid c = part("capacitor", QStringLiteral("C%1").arg(k + 3), "100n", on(140, y));
            supply("+5V", c, "1"), supply("GND", c, "2");
        }
        settle(design);
    }

    QUuid part(const char* symbol, const QString& reference, const QString& value, Point at, int unit = 1, QUuid known = {}) {
        const QString name = QLatin1String(symbol);
        if (!design.symbols->find(name)) {
            design.keep(*electrical::standardSymbols().find(name));
        }
        if (known.isNull()) {
            known = QUuid::createUuid();
            design.circuit.components.append({.id = known, .reference = reference, .value = value, .symbol = name, .footprint = QStringLiteral("Any")});
            m_symbolOf.insert(known, name);
        }
        page().symbols.append({QUuid::createUuid(), known, unit, {at}});
        for (const Pin& pin : design.symbols->pins(name, unit)) {
            m_ends.insert({known, pin.number}, {page().symbols.last().pose.apply(pin.at), pin.side});
        }
        return known;
    }
    void net(const QString& name, const QUuid& part, const QString& number) {
        page().labels.append({.id = QUuid::createUuid(), .at = stub(part, number), .text = name});
    }
    void supply(const QString& name, const QUuid& part, const QString& number) {
        const char* const symbol = name == QLatin1String("GND") ? "ground" : "supply";
        if (!design.symbols->find(QLatin1String(symbol))) {
            design.keep(*electrical::standardSymbols().find(QLatin1String(symbol)));
        }
        page().supplies.append({QUuid::createUuid(), name, QLatin1String(symbol), {stub(part, number)}});
    }
    void mark(const QUuid& part, const QString& number) { page().openMarks.append({QUuid::createUuid(), m_ends.value({part, number}).first}); }

private:
    Page& page() { return design.circuit.pages[m_page]; }
    Point stub(const QUuid& part, const QString& number) { // a wire of one grid step from the pin
        const auto [at, side] = m_ends.value({part, number});
        const Point to = at + (side == electrical::Side::Left ? on(-1, 0) : side == electrical::Side::Right ? on(1, 0) : side == electrical::Side::Top ? on(0, 1) : on(0, -1));
        page().lines.append({QUuid::createUuid(), at, to});
        return to;
    }

    int m_page = 0;
    QHash<std::pair<QUuid, QString>, std::pair<Point, electrical::Side>> m_ends;
    QHash<QUuid, QString> m_symbolOf;
};

// Something wrong in such a circuit, and what the check has to say of it.
struct Mistake {
    CircuitFault fault;
    const char* what;
    std::function<QUuid(Design&, QRandomGenerator&)> make; // the part, label or mark it is about
};

inline std::vector<Mistake> mistakes() {
    const auto pick = [](auto& list, QRandomGenerator& random) -> auto& { return list[random.bounded(static_cast<int>(list.size()))]; };
    // Where this pin meets its wire, and what stands at the other end.
    struct Pinned {
        Page* page = nullptr;
        Point at, end;
        QUuid component;
    };
    const auto pinOf = [](Design& d, const QUuid& part, const QString& number) {
        Pinned out{.component = part};
        for (Page& page : d.circuit.pages) {
            for (const electrical::PlacedSymbol& s : std::as_const(page.symbols)) {
                for (const Pin& pin : s.part == part ? d.symbols->pins(component(d.circuit, part)->symbol, s.unit) : std::span<const Pin>()) {
                    if (pin.number == number) {
                        out.page = &page;
                        out.at = out.end = s.pose.apply(pin.at);
                    }
                }
            }
        }
        for (const electrical::Line& l : std::as_const(out.page->lines)) {
            if (l.from == out.at) {
                out.end = l.to;
            }
        }
        return out;
    };
    const auto cut = [](const Pinned& pin) { // the wire with its name
        pin.page->lines.removeIf([&](const electrical::Line& l) { return l.from == pin.at; });
        pin.page->labels.removeIf([&](const electrical::Label& l) { return l.at == pin.end; });
        pin.page->supplies.removeIf([&](const electrical::Supply& s) { return s.pose.at == pin.end; });
    };
    const auto called = [](Design& d, const QString& reference) { return std::ranges::find(d.circuit.components, reference, &Component::reference)->id; };
    const auto quad = [=](Design& d, QRandomGenerator& random) {
        QList<QUuid> all;
        for (const Component& c : std::as_const(d.circuit.components)) {
            if (c.symbol == QLatin1String("gate-nand-quad")) {
                all << c.id;
            }
        }
        return pick(all, random);
    };
    const auto label = [](const Pinned& pin) -> electrical::Label& { return *std::ranges::find(pin.page->labels, pin.end, &electrical::Label::at); };
    const auto source = [](const Pinned& pin) -> electrical::Supply& { return *std::ranges::find(pin.page->supplies, pin.end, [](const electrical::Supply& s) { return s.pose.at; }); };
    const auto input = [](QRandomGenerator& random) { return QStringList{"1", "4", "9", "12"}.at(random.bounded(4)); };
    const auto output = [](QRandomGenerator& random) { return QStringList{"3", "6", "8", "11"}.at(random.bounded(4)); };
    using Random = QRandomGenerator;
    return {
        {CircuitFault::PinsClash, "two outputs are joined", [=](Design& d, Random& random) {
            const QUuid part = quad(d, random);
            const auto pin = pinOf(d, part, output(random));
            label(pin).text = label(pin).text == QLatin1String("S1") ? "S2" : "S1"; // the output of another gate
            return part;
        }},
        {CircuitFault::PinsClash, "a supply pin lies on ground", [=](Design& d, Random& random) {
            const QUuid part = quad(d, random);
            auto& s = source(pinOf(d, part, "14"));
            s.name = "GND", s.symbol = "ground";
            return part;
        }},
        {CircuitFault::PinsClash, "an output lies on a supply that is fed", [=](Design& d, Random& random) {
            const QUuid part = quad(d, random);
            const auto pin = pinOf(d, part, output(random));
            pin.page->supplies.append({QUuid::createUuid(), "+5V", "supply", {pin.end}});
            return part;
        }},
        {CircuitFault::SuppliesMeet, "two supplies are joined", [=](Design& d, Random& random) {
            const auto pin = pinOf(d, quad(d, random), "14");
            pin.page->supplies.append({QUuid::createUuid(), "+9V", "supply", {pin.end}});
            return QUuid();
        }},
        {CircuitFault::SupplyOpen, "a supply has a name nothing else has", [=](Design& d, Random& random) {
            const QUuid part = quad(d, random);
            source(pinOf(d, part, "14")).name = "+12V";
            return part;
        }},
        {CircuitFault::SupplyOpen, "a supply pin is open", [=](Design& d, Random& random) {
            const QUuid part = quad(d, random);
            cut(pinOf(d, part, random.bounded(2) ? "14" : "7"));
            return part;
        }},
        {CircuitFault::InputOpen, "an input is open", [=](Design& d, Random& random) {
            const QUuid part = quad(d, random);
            cut(pinOf(d, part, input(random)));
            return part;
        }},
        {CircuitFault::InputOpen, "only inputs are on a net", [=](Design& d, Random& random) {
            const QUuid part = quad(d, random);
            const auto pins = QStringList{"1", "2"};
            for (const QString& number : pins) {
                const auto pin = pinOf(d, part, number);
                cut(pin);
                pin.page->lines.append({QUuid::createUuid(), pin.at, pin.end});
                pin.page->labels.append({.id = QUuid::createUuid(), .at = pin.end, .text = "HOLD"});
            }
            return part;
        }},
        {CircuitFault::MarkInUse, "a connected pin is marked as not connected", [=](Design& d, Random& random) {
            const auto pin = pinOf(d, quad(d, random), input(random));
            pin.page->openMarks.append({QUuid::createUuid(), pin.at});
            return pin.page->openMarks.last().id;
        }},
        {CircuitFault::PieceMissing, "a piece of a chip is not placed", [=](Design& d, Random& random) {
            const QUuid part = quad(d, random);
            const int unit = 1 + random.bounded(5);
            for (Page& page : d.circuit.pages) {
                page.symbols.removeIf([&](const electrical::PlacedSymbol& s) { return s.part == part && s.unit == unit; });
            }
            return part;
        }},
        {CircuitFault::Reference, "two parts have one reference", [=](Design& d, Random& random) {
            auto& c = pick(d.circuit.components, random);
            c.reference = c.reference == QLatin1String("R1") ? "R2" : "R1";
            return QUuid();
        }},
        {CircuitFault::OnePin, "a wire has a name nothing else has", [=](Design& d, Random& random) {
            const QUuid part = quad(d, random);
            label(pinOf(d, part, output(random))).text = "NOWHERE";
            return part;
        }},
        {CircuitFault::PinOpen, "a mark was forgotten", [=](Design& d, Random&) {
            d.circuit.pages.front().openMarks.clear();
            return called(d, "J2");
        }},
        {CircuitFault::PinOpen, "a part is connected at one end only", [=](Design& d, Random& random) {
            const QUuid part = called(d, QStringLiteral("R%1").arg(1 + random.bounded(4)));
            cut(pinOf(d, part, random.bounded(2) ? "1" : "2"));
            return part;
        }},
        {CircuitFault::NamesAlike, "a name has a slip in it", [=](Design& d, Random& random) {
            auto& one = label(pinOf(d, called(d, "J2"), "1"));
            one.text = QStringList{"sda", "SAD", "SDAA", "SNA", "DA", "SDQ"}.at(random.bounded(6));
            if (one.text == QLatin1String("DA")) { // too short to tell
                one.text = "SDDA";
            }
            return QUuid(); // which of the two is the slip nobody can tell
        }},
        {CircuitFault::BusGap, "a signal of a bus is used nowhere", [=](Design& d, Random& random) {
            const QString number = QString::number(1 + random.bounded(16));
            cut(pinOf(d, called(d, "U2"), number));
            cut(pinOf(d, called(d, "U3"), number));
            return QUuid();
        }},
        {CircuitFault::NoSymbol, "the symbol of a part is gone", [=](Design& d, Random& random) {
            auto& c = pick(d.circuit.components, random);
            c.symbol = "gone";
            return c.id;
        }},
        {CircuitFault::NoFootprint, "a part has no footprint", [=](Design& d, Random& random) {
            auto& c = pick(d.circuit.components, random);
            c.footprint = random.bounded(2) ? "gone" : "";
            return c.id;
        }},
        {CircuitFault::NoValue, "a part has no value", [=](Design& d, Random& random) {
            auto& c = pick(d.circuit.components, random);
            c.value.clear();
            return c.id;
        }},
        {CircuitFault::Drawing, "a label stands on nothing", [=](Design& d, Random& random) {
            auto& page = pick(d.circuit.pages, random);
            page.labels.append({.id = QUuid::createUuid(), .at = on(1, 1 + random.bounded(9)), .text = "S1"});
            return page.labels.last().id;
        }},
    };
}

} // namespace bl::bench
