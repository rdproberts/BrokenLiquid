#pragma once

#include "electrical/Project.h"

namespace bl {
namespace assembly {
class PartCache;
}
namespace doc {
class DocumentBase;
}
namespace drawing {
struct DrawingModel;
}
namespace electrical {

using ReportRows = std::vector<QStringList>;
using Lengths = QHash<QUuid, double>; // cut mm, by wire. Missing is unknown, never zero.
QStringList presets();
QStringList fields(const QString& source);
ReportSpec reportSpec(const Project& p, const QString& name);
void checkReport(const ReportSpec& spec);
void saveReport(Project& p, const QString& name, const ReportSpec& spec);
// From the harness parts: those that are open as they are now, the others from their files through `parts`.
Lengths cutLengths(const Project& p, assembly::PartCache& parts, const std::vector<doc::DocumentBase*>& open);
ReportRows reportRows(const Project& p, const ReportSpec& spec, const Lengths& lengths);
QByteArray reportCsv(const ReportRows& rows);
void writeReport(const ReportRows& rows, const QString& path);
drawing::DrawingModel reportSheets(const ReportRows& rows, const QString& title, const Units& units,
                                   int pageRows);
} // namespace electrical
} // namespace bl
