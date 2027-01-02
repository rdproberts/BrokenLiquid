#pragma once

#include "assembly/AssemblyExchange.h"
#include "board/Design.h"

namespace bl::board {

struct FinishOptions {
    bool parts = true;
    bool copper = false;
    bool plated = true;
    double minHeight = 0; // mm above its side
};

assembly::AssemblyExport finishedBoard(const Design& design, bool mesh, const FinishOptions& options = {});
assembly::AssemblyExport finishedAssembly(const assembly::AssemblyModel& model, bool mesh, bool exploded,
                                          const FinishOptions& options = {});
kernel::ExportResult exportBoard(const Design& design, const std::filesystem::path& path,
                                 kernel::ExportFormat format, const FinishOptions& finish = {},
                                 const kernel::ExportOptions& options = {});

} // namespace bl::board
