#include "board/Pieces.h"

#include <QObject>
#include <QSet>

#include <algorithm>

namespace bl::board {
namespace {

using electrical::PlacedSymbol;
using electrical::SymbolUnit;

struct Found {
    qsizetype page = -1, index = -1;
};
Found find(const Circuit& circuit, const QUuid& symbol) {
    for (qsizetype p = 0; p < circuit.pages.size(); ++p) {
        const auto& symbols = circuit.pages.at(p).symbols;
        if (const auto it = std::ranges::find(symbols, symbol, &PlacedSymbol::id); it != symbols.end()) {
            return {p, it - symbols.begin()};
        }
    }
    return {};
}

const SymbolUnit* unitOf(const Design& design, const Component& component, int unit) {
    const electrical::Symbol* symbol = design.symbols->find(component.symbol);
    return symbol && unit >= 1 && unit <= symbol->units.size() ? &symbol->units.at(unit - 1) : nullptr;
}

// Data sheets number the pins of each gate: 1A, 2A.
QString withoutNumbers(QString name) { return name.removeIf([](QChar c) { return c.isDigit(); }); }

} // namespace

std::vector<SymbolPiece> piecesOf(const Design& design, const QUuid& id) {
    const Component* c = component(design.circuit, id);
    const electrical::Symbol* symbol = c ? design.symbols->find(c->symbol) : nullptr;
    std::vector<SymbolPiece> all;
    for (int unit = 1; symbol && unit <= symbol->units.size(); ++unit) {
        all.push_back({id, unit, {}, {}});
    }
    for (const Page& page : design.circuit.pages) {
        for (const PlacedSymbol& s : page.symbols) {
            if (s.part == id && s.unit >= 1 && s.unit <= static_cast<int>(all.size()) && !all[s.unit - 1].isPlaced()) {
                all[s.unit - 1].page = page.id, all[s.unit - 1].symbol = s.id;
            }
        }
    }
    return all;
}

QList<int> freePieces(const Design& design, const QUuid& component) {
    QList<int> units;
    for (const SymbolPiece& piece : piecesOf(design, component)) {
        if (!piece.isPlaced()) {
            units << piece.unit;
        }
    }
    return units;
}

std::vector<std::pair<QUuid, QList<int>>> waitingPieces(const Design& design) {
    QHash<QUuid, QSet<int>> drawn;
    for (const Page& page : design.circuit.pages) {
        for (const PlacedSymbol& s : page.symbols) {
            drawn[s.part].insert(s.unit);
        }
    }
    std::vector<std::pair<QUuid, QList<int>>> all;
    for (const Component& c : design.circuit.components) {
        const electrical::Symbol* symbol = design.symbols->find(c.symbol);
        if (!symbol || symbol->units.size() < 2) {
            continue;
        }
        QList<int> units;
        const QSet<int> have = drawn.value(c.id);
        for (int unit = 1; unit <= symbol->units.size(); ++unit) {
            if (!have.contains(unit)) {
                units << unit;
            }
        }
        if (!units.isEmpty()) {
            all.emplace_back(c.id, units);
        }
    }
    return all;
}

QUuid blockOf(const Design& design, const QUuid& component) {
    for (const Page& page : design.circuit.pages) {
        if (std::ranges::find(page.symbols, component, &PlacedSymbol::part) != page.symbols.end()) {
            return page.block;
        }
    }
    return {};
}

QString nameOf(const Design& design, const Component& component, int unit) {
    const electrical::Symbol* symbol = design.symbols->find(component.symbol);
    if (!symbol || symbol->units.size() < 2) {
        return component.reference;
    }
    const SymbolUnit* piece = unitOf(design, component, unit);
    const QString name = component.reference + electrical::unitLetters(unit);
    return piece && !piece->name.isEmpty() && piece->name != electrical::unitLetters(unit) ? name + QLatin1Char(' ') + piece->name : name;
}

bool alike(const SymbolUnit& one, const SymbolUnit& other) {
    return one.pins.size() == other.pins.size() && std::ranges::all_of(one.pins, [&](const Pin& pin) {
               const auto it = std::ranges::find(other.pins, pin.at, &Pin::at);
               return it != other.pins.end() && it->kind == pin.kind && it->shape == pin.shape && withoutNumbers(it->name) == withoutNumbers(pin.name);
           });
}

bool sameKind(const Component& component, const Component& other) {
    return component.symbol == other.symbol && component.part == other.part && component.value == other.value && component.footprint == other.footprint &&
           component.partNumber == other.partNumber;
}

std::vector<SymbolPiece> swapsFor(const Design& design, const QUuid& symbol) {
    const Found here = find(design.circuit, symbol);
    if (here.page < 0) {
        return {};
    }
    const Page& page = design.circuit.pages.at(here.page);
    const PlacedSymbol& s = page.symbols.at(here.index);
    const Component* own = component(design.circuit, s.part);
    const SymbolUnit* unit = own ? unitOf(design, *own, s.unit) : nullptr;
    if (!unit || design.symbols->find(own->symbol)->units.size() < 2) {
        return {};
    }
    QHash<QUuid, QUuid> blocks; // of the pages
    for (const Page& p : design.circuit.pages) {
        blocks.insert(p.id, p.block);
    }
    std::vector<SymbolPiece> mine, others;
    for (const Component& c : design.circuit.components) {
        if (!sameKind(c, *own)) {
            continue;
        }
        const std::vector<SymbolPiece> pieces = piecesOf(design, c.id);
        const bool elsewhere = c.id != own->id && std::ranges::any_of(pieces, [&](const SymbolPiece& p) { return p.isPlaced() && blocks.value(p.page) != page.block; });
        for (const SymbolPiece& piece : pieces) {
            if (piece.symbol != s.id && !elsewhere && alike(*unit, *unitOf(design, c, piece.unit))) {
                (c.id == own->id ? mine : others).push_back(piece);
            }
        }
    }
    mine.insert(mine.end(), others.begin(), others.end());
    return mine;
}

Swapped swapPieces(Design& design, const QUuid& symbol, const SymbolPiece& with) {
    Circuit& circuit = design.circuit;
    const Found here = find(circuit, symbol);
    const Component* other = component(circuit, with.component);
    const Component* own = here.page < 0 ? nullptr : component(circuit, circuit.pages.at(here.page).symbols.at(here.index).part);
    if (!own || !other) {
        return {QObject::tr("That is not in the circuit."), {}};
    }
    const int unit = circuit.pages.at(here.page).symbols.at(here.index).unit;
    if (own->id == other->id && unit == with.unit) {
        return {QObject::tr("That is the same piece."), {}};
    }
    if (!sameKind(*own, *other)) { // the same symbol is not enough: a gate would become one of another chip
        return {QObject::tr("%1 and %2 are different components.").arg(own->reference, other->reference), {}};
    }
    const SymbolUnit *one = unitOf(design, *own, unit), *two = unitOf(design, *other, with.unit);
    if (!one || !two || !alike(*one, *two)) {
        return {QObject::tr("%1 and %2 have different pins, so wires would not meet them.")
                    .arg(nameOf(design, *own, unit), nameOf(design, *other, with.unit)),
                {}};
    }
    Found there; // where that one is drawn, if it is
    for (const SymbolPiece& piece : piecesOf(design, other->id)) {
        if (piece.isPlaced() && piece.unit == with.unit) {
            there = find(circuit, piece.symbol);
        }
        if (own->id != other->id && piece.isPlaced()) {
            const auto page = std::ranges::find(circuit.pages, piece.page, &Page::id);
            if (page->block != circuit.pages.at(here.page).block) {
                return {QObject::tr("%1 is drawn in another block.").arg(other->reference), {}};
            }
        }
    }
    const QUuid mine = own->id, theirs = other->id;
    PlacedSymbol& a = circuit.pages[here.page].symbols[here.index];
    a.part = theirs, a.unit = with.unit;
    Swapped done;
    if (there.page >= 0) {
        PlacedSymbol& b = circuit.pages[there.page].symbols[there.index];
        b.part = mine, b.unit = unit;
    } else if (mine != theirs) {
        const bool drawn = std::ranges::any_of(std::as_const(circuit.pages), [&](const Page& page) {
            return std::ranges::any_of(page.symbols, [&](const PlacedSymbol& s) { return s.part == mine; });
        });
        if (!drawn) {
            done.leftOver << component(circuit, mine)->reference;
            circuit.components.removeIf([&](const Component& c) { return c.id == mine; });
        }
    }
    return done;
}

} // namespace bl::board
