#pragma once

// The supplies and grounds a person places by one key: names, each with the symbol it is drawn with. Everybody has a list of
// their own, which starts with the usual ones; the symbols are ours and those of their libraries.

#include "board/Library.h"

namespace bl::board {

struct SupplyKind {
    QString name, symbol; // "+3V3", "supply"

    bool operator==(const SupplyKind&) const = default;
};

QList<SupplyKind> usualSupplies();
QList<SupplyKind> suppliesOf(const Settings& settings); // this person's
// Keeps them. The usual ones again are not written, so that new ones come with the program. Throws std::runtime_error for one
// without a name, or a name that would be a bus.
void keepSupplies(Settings& settings, const QList<SupplyKind>& kinds);
// The person's list, and what else is on the pages of this design.
QList<SupplyKind> suppliesFor(const Design& design, const Settings& settings);
bool isGround(const QString& name, const QString& symbol); // hangs below its wire

// All symbols that stand for a supply: ours, those in these library folders, and the design's. One of a name; the design's win,
// as they are what is drawn already.
std::vector<std::shared_ptr<const electrical::Symbol>> supplySymbols(const Design& design, const QStringList& folders);
QStringList symbolFolders(const Libraries& libraries); // all but the program's own
std::shared_ptr<const electrical::Symbol> supplySymbol(const Design& design, const QStringList& folders, const QString& name); // or null

} // namespace bl::board
