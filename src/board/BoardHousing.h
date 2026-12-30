#pragma once

#include "assembly/AssemblyModel.h"
#include "doc/BoardFit.h"
#include "doc/Document.h"

namespace bl::board {

// Apply in the housing document so a list edit is one undo step.
// Supply a feature id and keep it when replacing the list.
QString fitHousing(doc::Document& housing, const assembly::AssemblyModel& assembly, QUuid source,
                   QUuid board, doc::Feature feature, bool replace);

} // namespace bl::board
