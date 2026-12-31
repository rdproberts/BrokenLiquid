#pragma once

// Taking a part of a circuit along: to another place, to another page, or into another design. What is copied is a design of its
// own, so it can be put into the clipboard as a file of a design is, and is complete wherever it is put down: components, symbols,
// footprints and 3D bodies come with it, and the pages of the blocks whose boxes are among it.
//
// Where it is put down, what the design has already is used and not brought twice. Where something else there has the same name,
// both stay as they are: the copy brings its own under another name, and `notes` says so.

#include "board/PageEdit.h"

namespace bl::board {

// A design whose first page has these things on it, with all they are made of. Pages of blocks follow.
Design excerpt(const Design& design, const QUuid& page, const QSet<QUuid>& ids);
// These symbols with the wires, junctions, names and supplies that join them and nothing else on the page.
QSet<QUuid> withWires(const Design& design, const Page& page, const QSet<QUuid>& symbols);

struct PasteOptions {
    electrical::Pose by;
    // Its nets get names of their own: SDA is SDA_2 then, D[0..7] is D_2_[0..7] with D_2_0 to D_2_7, and a third copy has a 3.
    // Otherwise a name for all pages joins the net that is called so. Supplies are always the same.
    bool newNames = false;
};
struct Pasted {
    QList<QUuid> items;             // what is on the page now, by its ids
    QHash<QUuid, QUuid> components; // the new ones, by those they are copies of
    QMap<QString, QString> renamed; // signals, with new names
    QStringList notes;              // what is not as somebody may expect, in sentences
};
// Puts an excerpt on a page, with new ids. Its components get their own reference again where that is free, otherwise the next
// free one. The box of a block that would hold itself stays away.
Pasted pasteCircuit(Design& design, const QUuid& page, const Design& from, const PasteOptions& how);
QList<QUuid> paste(Design& design, const QUuid& page, const Design& from, const electrical::Pose& by); // the same; the ids

// What became of the nets of a copy, once the nets of both designs are worked out: which nets of the page it is on now joined
// them, and which of its own are one now. In sentences; empty: it stands for itself.
QStringList joinedBy(const Design& before, const Design& after, const Design& from, const Pasted& pasted);

} // namespace bl::board
