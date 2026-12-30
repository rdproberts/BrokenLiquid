#pragma once

#include "board/BoardImport.h"
#include "board/Idf.h"

namespace bl::board {

bool isIdf(const QString& path);
QString pairedLibrary(const QString& path);
void readIdf(doc::BoardShape& board, const idf::Files& files, Progress progress);
idf::Design toIdf(const doc::BoardShape& board, idf::Unit unit);
void exportIdf(const doc::BoardShape& board, const QString& path, bool thou);

// Resolve sketch references when needed. The sketch can be on a face of
// the board itself, so it need not exist yet when the solid is rebuilt.
doc::BoardShape resolvedBoard(const doc::PartModel& part, const QUuid& feature);
doc::BoardShape outlineOfSketch(const sketch::Sketch& sketch);
void editAreas(doc::Document& part, const QUuid& feature, std::vector<doc::BoardShape::Area> areas, bool show);
struct OutlineOptions {
    planar::Point origin{};
    QStringList layers{"OUTLINE", "CUTOUTS", "HOLES", "KEEP_OUTS"};
};
QByteArray outlineDxf(const doc::BoardShape& board, const OutlineOptions& options = {});
QByteArray outlineDxf(sketch::Sketch sketch, const OutlineOptions& options = {});
void saveOutline(const QByteArray& data, const QString& path);

} // namespace bl::board
