#pragma once

#include "core/Expression.h"
#include "doc/PartModel.h"

namespace bl::doc {

const Configuration* configuration(const PartModel& model, const QString& name);
QStringList configurationColumns(const PartModel& model);
QString validateConfigurations(const PartModel& model, const std::vector<Configuration>& rows);
void recordConfigurationEdits(PartModel& model, const PartModel& previous);
// Cells of a variable given another name go with it; the names of the configurations that have such cells.
QStringList followRenamedVariables(PartModel& model, const PartModel& previous);
// The first row that works in `previous` and not in `model`, with why; empty: none.
QString configurationBroken(const PartModel& model, const PartModel& previous);
void restoreBase(PartModel& model);
void applyConfiguration(PartModel& model);
void renameConfigurationTargets(PartModel& model, const QString& from, const QString& to, expr::Named what);
bool readConfigurations(const PartModel& model, const QString& path, std::vector<Configuration>& rows,
                        QString& error);
bool writeConfigurations(const std::vector<Configuration>& rows, const QString& path, QString& error);

} // namespace bl::doc
