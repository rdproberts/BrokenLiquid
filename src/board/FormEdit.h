#pragma once

// What people do with the form of a board, each as one step of its undo history: the same for the window and for Python.

#include "board/BoardDocument.h"
#include "board/LayoutEdit.h"

namespace bl::board {

// Of the outline and of holes among these, a list for each kind, as propertiesOf() has them for the rest of the layout.
std::vector<QList<Property>> formProperties(const Design& design, const QSet<QUuid>& ids);
bool isFormProperty(const QString& key); // which setFormProperty() sets; those of keep-outs are the layout's
bool setFormProperty(BoardDocument& board, const QSet<QUuid>& ids, const QString& key, const QVariant& value, QString* why);

// These give false, and the reason, when nothing was changed.

// Takes a sketch in as the outline, in place of the one there is, and the keep-outs that came with it.
bool startForm(BoardDocument& board, const QString& label, const FormStart& start, QString* why);
// Several of `changes` are made together or not at all.
bool changeHoles(BoardDocument& board, const QMap<QUuid, HoleChange>& changes, QString* why);
// Adds a keep-out with this sketch, or changes the one with its id: then without a sketch the lines stay. Null: it is not there.
QUuid putKeepOut(BoardDocument& board, const KeepOut& keepOut, const std::shared_ptr<sketch::Sketch>& sketch, QString* why);
// Takes keep-outs with their sketches, holes with their lines, and the whole outline out of the design. Others are left alone.
bool removeFromForm(BoardDocument& board, const QSet<QUuid>& ids, QString* why);

// Why a keep-out cannot be like that; empty: it can.
QString problemWith(const KeepOut& keepOut);
// Which side of the board it is on: "both", "top", "bottom", or "inner" for layers inside alone.
QString sideOf(const KeepOut& keepOut);
void setSide(KeepOut& keepOut, const QString& side);

} // namespace bl::board
