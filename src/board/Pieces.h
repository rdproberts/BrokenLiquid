#pragma once

// Parts that are drawn in several pieces: the four gates of a chip, and its supply pins as a fifth. One symbol on a page is one
// piece. The pins of a piece that is not drawn are joined to nothing, so it matters which are missing.

#include "board/Design.h"

#include <vector>

namespace bl::board {

struct SymbolPiece {
    QUuid component;
    int unit = 1;
    QUuid page, symbol; // null: not placed yet

    bool isPlaced() const { return !symbol.isNull(); }
};

std::vector<SymbolPiece> piecesOf(const Design& design, const QUuid& component); // in their order; none: no such symbol
QList<int> freePieces(const Design& design, const QUuid& component);       // not placed yet
// The parts of several pieces of which some are not placed, in the circuit's order.
std::vector<std::pair<QUuid, QList<int>>> waitingPieces(const Design& design);
QUuid blockOf(const Design& design, const QUuid& component); // it is drawn in; null: the circuit itself
// "U1C", or "U1E Supply" where the piece has a name. A part of one piece is called by its reference.
QString nameOf(const Design& design, const Component& component, int unit);
// Whether wires meet the same pins of either: they can take each other's place.
bool alike(const electrical::SymbolUnit& one, const electrical::SymbolUnit& other);
// Whether a component of the same symbol, part, value and footprint could just as well be `other`.
bool sameKind(const Component& component, const Component& other);

// The pieces that the one drawn by this symbol can change places with, of its own part first, then of others of its kind. One that is not placed yet is
// taken instead.
std::vector<SymbolPiece> swapsFor(const Design& design, const QUuid& symbol);
struct Swapped {
    QString problem;      // why it cannot be; empty: done
    QStringList leftOver; // parts of which nothing is drawn any more, so that they are gone
};
Swapped swapPieces(Design& design, const QUuid& symbol, const SymbolPiece& with);

} // namespace bl::board
