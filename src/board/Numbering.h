#pragma once

// References by rule: "R1", "C12". A part gets one when it is placed, and all can be numbered again by where they stand.
// A reference is a name and never says which part is meant, so numbering changes nothing but names.

#include "board/Design.h"

#include <vector>

namespace bl::board {

int startOf(const Circuit& circuit, const QUuid& page); // the first number of parts on this page
// The letters of its reference, "R" of "R12", or those of its symbol while it has no number. Empty: the reference is a name of
// somebody's own, such as "MAINS", which stays as it is.
QString prefixOf(const Design& design, const Component& component);

// One real part, with the reference it has and the one it gets.
struct Renumbered {
    QUuid component;
    Path path;
    int page = -1; // the first it is drawn on; -1: none
    QString before, after;
    bool kept = false; // because it is locked, or a name of somebody's own

    bool changes() const { return before != after; }
};
enum class Renumber {
    New, // those that were placed since the last time, that have no number, or one that another part has too
    All,
};
// What numbering by the circuit's rule would do, in the order the parts are numbered. Locked ones keep theirs, and no number is
// given twice. A block that is used several times has other references in each use.
std::vector<Renumbered> renumbered(const Design& design, Renumber which);
void renumber(Circuit& circuit, const std::vector<Renumbered>& parts); // as worked out for this circuit

// Gives a part the reference somebody typed. Of a part in a block it is the one of the block's first use; the others keep theirs.
void rename(Circuit& circuit, const QUuid& component, const QString& reference);

QStringList doubledReferences(const Circuit& circuit); // those that several parts have, in their order
// What is wrong with the reference of a part, in words, by the part.
QHash<QUuid, QString> referenceProblems(const Circuit& circuit);

} // namespace bl::board
