#pragma once

// Board design files (.blpcb): the same ZIP container as parts (ADR 0008) with
//   manifest.json    format, document type "board", schema version, app version
//   circuit.json     components, blocks, pages, nets
//   layout.json      layers, where the parts stand, copper, drawings, keep-outs
//   parts.json       the copies of components, symbols and footprints the design uses
//   bodies/...       and of their 3D models, each as its own file
//   settings.json    the file's id, its units, and how its pages are drawn
//   rules.json       distances and widths, by class and layer
//   copper.json      what the copper areas are filled with, and what that was worked out from (Filling.h)
// or all of it as one text file, for version control (ADR 0017). That one goes without the copper, which can be worked out: it
// would be another long list after every edit.

#include "board/Design.h"

#include <QByteArray>

#include <optional>

namespace bl::board {

inline constexpr int kDesignSchema = 1; // while boards are a preview the format may change without a migration
inline constexpr const char* kDesignExtension = "blpcb";

// Writes safely (see doc::writeArchive).
// `thumbnail`: a small picture for file lists (PNG), if there is one; not in a text file.
bool saveDesign(const Design& design, const QString& path, QString* error = nullptr, const QByteArray& thumbnail = {},
                bool plainText = false);

struct LoadedDesign {
    bool ok = false;
    bool plainText = false;
    QString error;
    Design design; // its nets are those of the file: settle() works them out
};
LoadedDesign loadDesign(const QString& path);

// The design as a text file has it, for the clipboard.
QByteArray plainTextOf(const Design& design);
std::optional<Design> designFrom(const QByteArray& text); // nothing: this is no design

} // namespace bl::board
