#pragma once

// Circuits that are worked on after their board has been laid out: for the update of the layout, its tests and its benchmark.

#include "bench/LayoutFixture.h"
#include "board/LayoutUpdate.h"

#include <algorithm>
#include <iterator>
#include <set>

namespace bl::bench {

inline Footprint largerPads() { // for the same parts, with its pads further out
    Footprint f = twoPads();
    f.name = QStringLiteral("1206");
    f.pads[0].at.x = -1'500'000;
    f.pads[1].at.x = 1'500'000;
    f.pads[0].size = f.pads[1].size = {1'200'000, 1'700'000};
    const Point corners[]{{-2'300'000, -1'100'000}, {2'300'000, -1'100'000}, {2'300'000, 1'100'000}, {-2'300'000, 1'100'000}};
    for (int i = 0; i < 4; ++i) {
        f.prints.append({Layer{LayerKind::Silkscreen}, PrintLine{corners[i], corners[(i + 1) % 4], 120'000}});
        f.courtyard << corners[i];
    }
    f.prints.append({Layer{LayerKind::Silkscreen}, PrintText{{0, 1'900'000}, QStringLiteral("{reference}"), 800'000, 120'000}});
    return f;
}

// A board of as many parts, of which only the first ones have been placed.
inline Design withoutLast(int parts, int placed) {
    Design d = boardOf(parts);
    QSet<QUuid> late;
    for (qsizetype i = placed; i < d.circuit.components.size(); ++i) {
        late.insert(d.circuit.components.at(i).id);
    }
    d.layout.placements.removeIf([&](const Placement& p) { return late.contains(p.component); });
    dress(d);
    return d;
}

// Everything somebody does to a circuit, one at a time and at random: the same for the same start value.
class CircuitEdits {
public:
    explicit CircuitEdits(quint32 start) : m_random(start) {}

    enum class Edit { Add, Remove, Footprint, Shape, Value, Number, Swap, CutWire, Wire, Label, Unlabel, Count };

    // Makes the change, and settles the design. False: there was nothing to do it to.
    bool make(Design& d, Edit edit) {
        Circuit& c = d.circuit;
        const auto part = [&]() -> Component* { return c.components.isEmpty() ? nullptr : &c.components[m_random.bounded(static_cast<int>(c.components.size()))]; };
        const auto isSmall = [](const Component& one) { return one.symbol == QLatin1String("two"); };
        Page& page = c.pages[m_random.bounded(static_cast<int>(c.pages.size()))];
        switch (edit) {
        case Edit::Add: add(d, page); break;
        case Edit::Remove: {
            if (c.components.size() < 4) return false;
            const QUuid id = part()->id;
            c.components.removeIf([&](const Component& one) { return one.id == id; });
            for (Page& p : c.pages) {
                p.symbols.removeIf([&](const electrical::PlacedSymbol& s) { return s.part == id; });
            }
            break;
        }
        case Edit::Footprint: {
            Component* one = part();
            if (!one || !isSmall(*one)) return false;
            if (!d.footprints.contains(QStringLiteral("1206"))) d.keep(largerPads());
            one->footprint = one->footprint == QLatin1String("0603") ? QStringLiteral("1206") : QStringLiteral("0603");
            break;
        }
        case Edit::Shape: { // the library has another one of the same name
            board::Footprint f = *d.footprints.value(QStringLiteral("0603"));
            f.pads[0].size.y += m_random.bounded(2) == 0 ? 50'000 : -50'000;
            f.pads[0].size.y = std::clamp<Length>(f.pads[0].size.y, 500'000, 1'400'000);
            d.keep(f);
            break;
        }
        case Edit::Value: part()->value = QStringLiteral("%1k").arg(m_random.bounded(1, 99)); break;
        case Edit::Number: part()->reference = QStringLiteral("X%1").arg(++m_number); break;
        case Edit::Swap: std::swap(part()->reference, part()->reference); break;
        case Edit::CutWire:
            if (page.lines.isEmpty()) return false;
            page.lines.removeAt(m_random.bounded(static_cast<int>(page.lines.size())));
            break;
        case Edit::Wire: { // from a place where something is to another, joining whatever is there
            if (page.lines.size() < 2) return false;
            const Point a = page.lines.at(m_random.bounded(static_cast<int>(page.lines.size()))).to;
            const Point b = page.lines.at(m_random.bounded(static_cast<int>(page.lines.size()))).from;
            if (a == b) return false;
            page.lines.append({idOf(m_random), a, {b.x, a.y}});
            page.lines.append({idOf(m_random), {b.x, a.y}, b});
            page.lines.removeIf([](const electrical::Line& l) { return l.from == l.to; });
            break;
        }
        case Edit::Label:
            if (page.lines.isEmpty()) return false;
            page.labels.append({idOf(m_random), page.lines.at(m_random.bounded(static_cast<int>(page.lines.size()))).to, QStringLiteral("L%1").arg(m_random.bounded(40))});
            break;
        case Edit::Unlabel:
            if (page.labels.isEmpty()) return false;
            page.labels.removeAt(m_random.bounded(static_cast<int>(page.labels.size())));
            break;
        case Edit::Count: return false;
        }
        settle(d);
        return true;
    }
    Edit any() { return static_cast<Edit>(m_random.bounded(static_cast<int>(Edit::Count))); }
    int below(int n) { return m_random.bounded(n); }

    // A part of two pins, or a chip, at a free place of the page, with one pin on a wire of its own that has a name.
    void add(Design& d, Page& page) {
        const bool chip = m_random.bounded(5) == 0;
        Component c{.id = idOf(m_random), .reference = QStringLiteral("%1%2").arg(chip ? "U" : "R").arg(1000 + ++m_number), .value = QStringLiteral("1k"),
                    .symbol = chip ? QStringLiteral("chip") : QStringLiteral("two")};
        c.footprint = chip ? QStringLiteral("SO-16") : QStringLiteral("0603");
        const int row = 100 + 20 * (m_added / 6), column = 10 + 20 * (m_added % 6);
        ++m_added;
        page.symbols.append({idOf(m_random), c.id, 1, {on(column, row)}});
        const Point pin = on(column, row) + (chip ? on(3, 7) : on(1, 0)), end = pin + on(4, 0);
        page.lines.append({idOf(m_random), pin, end});
        page.labels.append({idOf(m_random), end, m_random.bounded(3) == 0 ? QStringLiteral("GND") : QStringLiteral("L%1").arg(m_random.bounded(40))});
        d.circuit.components.append(std::move(c));
    }

private:
    QRandomGenerator m_random;
    int m_number = 0, m_added = 0;
};

inline void addParts(Design& d, int count) {
    CircuitEdits edits(11);
    for (int i = 0; i < count; ++i) {
        edits.add(d, d.circuit.pages.back());
    }
    settle(d);
}

// An evening of work on the circuit of a board with 28 parts: something of every kind.
inline void workOn(Design& d) {
    addParts(d, 4);
    Circuit& c = d.circuit;
    const auto small = [&](int number) -> Component& { // the two-pin parts, in their order
        const auto it = std::ranges::find(c.components, QStringLiteral("R%1").arg(number), &Component::reference);
        return it == c.components.end() ? c.components.front() : *it;
    };
    d.keep(largerPads());
    for (const int number : {8, 13}) {
        small(number).footprint = QStringLiteral("1206");
    }
    small(3).value = QStringLiteral("4k7");
    small(16).value = QStringLiteral("100R");
    std::swap(small(5).reference, small(6).reference);
    for (const int number : {10, 20}) { // gone, with their symbols
        const QUuid id = small(number).id;
        c.components.removeIf([&](const Component& one) { return one.id == id; });
        for (Page& p : c.pages) {
            p.symbols.removeIf([&](const electrical::PlacedSymbol& s) { return s.part == id; });
        }
    }
    Page& page = c.pages.front();
    // A signal that has a track is parted at the second of its labels, and another one gets a name of its own.
    const auto hasTrack = [&](const QString& name) {
        const auto net = std::ranges::find(c.nets, name, &Net::name);
        return net != c.nets.end() && std::ranges::any_of(d.layout.tracks, [&](const Track& t) { return t.net == net->id; });
    };
    QSet<QString> seen;
    const auto parted = std::ranges::find_if(page.labels, [&](const electrical::Label& label) {
        const bool isSecond = seen.contains(label.text);
        seen.insert(label.text);
        return isSecond && hasTrack(label.text);
    });
    const QString name = parted == page.labels.end() ? QString() : parted->text;
    if (parted != page.labels.end()) parted->text = QStringLiteral("SENSE");
    for (electrical::Label& label : page.labels) {
        if (label.text == QLatin1String(name == QLatin1String("B1") ? "B2" : "B1")) label.text = QStringLiteral("CLOCK");
    }
    settle(d);
}

// A large board whose circuit has been worked on since: 2,000 parts, 50,000 tracks, and what sixty edits have left different.
struct UpdateBoard {
    Design design = boardOf(2000);

    explicit UpdateBoard(int tracks = 50'000) {
        route(design, tracks);
        dress(design);
        settle(design);
        CircuitEdits edits(7);
        for (int i = 0; i < 60; ++i) {
            edits.make(design, edits.any());
        }
    }

    // What is wrong with a board after its update, or nothing: every part of the circuit is there, and only copper is left to ask of.
    static QString wrong(const Design& updated) {
        qsizetype parts = 0;
        for (const Placement& p : updated.layout.placements) {
            parts += board::component(updated.circuit, p.component) != nullptr;
        }
        if (parts != updated.circuit.components.size()) {
            return QStringLiteral("%1 parts of %2 are on the board").arg(parts).arg(updated.circuit.components.size());
        }
        for (const board::LayoutDifference& one : board::compareWithCircuit(updated).list) {
            if (one.kind != board::LayoutDifference::Kind::Copper || one.ready == board::LayoutDifference::Ready::Yes) {
                return QStringLiteral("Left to do: %1").arg(one.text);
            }
        }
        return {};
    }
};

} // namespace bl::bench
