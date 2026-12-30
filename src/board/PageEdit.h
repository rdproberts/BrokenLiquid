#pragma once

// Editing what is drawn on the pages of a design: things are named by their ids, the texts of symbols by theirs
// (electrical::textId). What only concerns the page is in electrical/PageEdit.h.

#include "board/Design.h"
#include "electrical/PageBuses.h"
#include "electrical/PageEdit.h"

#include <optional>

namespace bl::board {

int pageAt(const Circuit& circuit, const QUuid& page); // its place, or -1

// A symbol's text: whose it is, and which.
struct SymbolText {
    QUuid symbol;
    QString field; // "reference", "value" or the name of another
};
std::optional<SymbolText> textOf(const Design& design, const Page& page, const QUuid& id);
QSet<QUuid> withTexts(const Design& design, const Page& page, QSet<QUuid> ids); // and the texts of the symbols among them

// Turns, mirrors and moves them. A text goes along with its symbol; one without it is only moved, and stays there from then on.
bool transform(Design& design, const QUuid& page, const QSet<QUuid>& ids, const electrical::Pose& by);
// Labels and "not connected" marks alone: these are moved off their wires and pins, and leave the wires as they are.
bool onlyNames(const Page& page, const QSet<QUuid>& ids);
// A live edit also stretches attached wires. A refused edit leaves the design alone, and `how` says why.
bool moveWired(Design& design, const QUuid& page, const QSet<QUuid>& ids, const electrical::Pose& by,
               electrical::Stretched& how, std::optional<Point> grip = {});
electrical::PinsOf pinsIn(const Design& design); // of the symbols on its pages, as long as it stays where it is
electrical::WireSpace wireSpace(const Design& design, const Page& page);
Point middleOf(const Design& design, const QUuid& page, const QSet<QUuid>& ids); // to turn them about
// Takes them away, and the components that are drawn nowhere then. Texts go back to where their symbol has them.
bool erase(Design& design, const QUuid& page, const QSet<QUuid>& ids);

// A design of one page with these things on it, and all they are made of: what is copied, and what is put down.
Design excerpt(const Design& design, const QUuid& page, const QSet<QUuid>& ids);
// Puts an excerpt on a page, with new ids. Its components get their own reference again where that is free, otherwise the next
// free one. The box of a block this design does not have, or that would hold itself, stays away. The ids it has now.
QList<QUuid> paste(Design& design, const QUuid& page, const Design& from, const electrical::Pose& by);

Design newDesign(const Units& units, drawing::DraftingStandard standard); // with one empty page
QUuid addPage(Design& design, const QString& name); // like the last one, at the end
bool movePage(Circuit& circuit, const QUuid& page, int to); // to this place

} // namespace bl::board
