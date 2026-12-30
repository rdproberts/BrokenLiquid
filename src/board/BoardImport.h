#pragma once

#include "doc/BoardShape.h"
#include "doc/Document.h"

#include <QStringList>

#include <set>

namespace bl::assembly {
struct AssemblyModel;
}

namespace bl::board {

using Snapshot = std::shared_ptr<const doc::BoardShape>;
using Progress = std::function<void(int, int)>;
using Assemblies = std::vector<const assembly::AssemblyModel*>;

// The preview owns the exact data to be applied. Never read the file again on Apply.
Snapshot fromFile(const QString& path, const doc::BoardOptions& options = {}, Progress progress = {});
Snapshot previewReload(const doc::PartModel& part, const QUuid& feature, const Assemblies& open = {},
                       Progress progress = {}, int plate = 0);
QString sourceStatus(const doc::BoardShape& board);
QStringList messages(const doc::BoardShape& board);
const doc::Feature& linkedBoard(const doc::PartModel& part, const QUuid& feature = {});
// `wish`, or with a number when it is taken: names of holes and parts are names of faces, so each is there once.
std::string distinctName(std::set<std::string>& used, const std::string& wish);
QUuid applyBoard(doc::Document& part, Snapshot board, const QUuid& replace = {});
QString newBoardFile(const QString& source);
void saveBoardPart(Snapshot board, const QString& target);

} // namespace bl::board
