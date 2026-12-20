#pragma once

#include "web/Model.h"

#include <QString>

namespace bl::doc { struct PartModel; }
namespace bl::assembly { struct AssemblyModel; }

namespace bl::exchange {

web::Model snapshot(const doc::PartModel& part);
web::Model snapshot(const assembly::AssemblyModel& assembly);

// Empty on success. Only the local file is written.
QString share(const doc::PartModel& part, const QString& path);
QString share(const assembly::AssemblyModel& assembly, const QString& path);

} // namespace bl::exchange
