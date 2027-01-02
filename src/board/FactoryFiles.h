#pragma once

// The files a factory makes a board from: a picture of each layer and the holes. Everything is taken from the layout as its own
// view has it, in the coordinates of one origin for all files, seen from above.
//
// Of a layer, filled regions come first, as a hole in one wipes out what was drawn there before; then lines, then pads.

#include "board/Design.h"
#include "fabrication/Gerber.h"
#include "fabrication/Production.h"

#include <QDateTime>
#include <QStringList>

#include <functional>

namespace bl::board {

class BoardDocument;

// How the files are called, and in which order they come.
struct FileNames {
    QString id, title; // for settings, and for people
    QString example;
};
QList<FileNames> fileNames(); // the first is the usual one

struct FactoryOptions {
    QString names;               // the id of one of fileNames(); empty: the first
    QString board;               // what all names begin with; empty: "board"
    std::optional<Point> origin; // 0, 0 in all files; none: that of the layout
    QDateTime made;              // for the files and for {date} on the board; not valid: none in the files, today on the board
};

struct FactoryLayer {
    Layer layer;
    fabrication::gerber::Layer picture;
};
struct FactoryData {
    std::vector<FactoryLayer> layers; // from above through the board, without empty print and paste; the outline last
    std::vector<fabrication::DrillHit> holes;
};
struct FactoryFile {
    QString name;
    QByteArray bytes;
    std::optional<Layer> layer; // none: holes
};

// Why there can be no files, and what to do about it; empty: there can. An area that is out of date is known to the document:
// see CopperFill::whyNotReady().
QString whyNoFiles(const Design& design);

// These throw std::runtime_error with the reason when whyNoFiles() has one.
FactoryData factoryData(const Design& design, const FactoryOptions& options = {});
std::vector<FactoryFile> factoryFiles(const Design& design, const FactoryOptions& options = {});

// Into a folder that is there. Asks the document first whether its copper is as it should be. All of them or none: before one is in its
// place, all are written beside it, read back and compared with the layout (FileCheck.h), which throws with what is different.
// `progress` is asked now and then, with how much of that is done; false: stop, and write none. Returns their paths.
QStringList writeFactoryFiles(BoardDocument& document, const QString& folder, FactoryOptions options = {}, const std::function<bool(int done, int total)>& progress = {});

// For the other writers of fabrication/Production.h.
std::vector<fabrication::Placement> placementsOf(const Design& design); // in board coordinates, without what is not fitted
// Pads and vias. References and pin numbers the format has no room for get short ones of their own, and so do pads without a number.
std::vector<fabrication::TestPoint> testPointsOf(const Design& design, const FactoryOptions& options = {});

} // namespace bl::board
