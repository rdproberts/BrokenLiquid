#pragma once

#include "web/Model.h"

#include <QString>

#include <cstddef>

namespace bl::doc { struct PartModel; }
namespace bl::assembly { struct AssemblyModel; }

namespace bl::exchange {

web::Model snapshot(const doc::PartModel& part);
web::Model snapshot(const assembly::AssemblyModel& assembly);

// What a shared file has in it.
struct Shared {
    std::size_t bodies = 0;    // as they are placed
    std::size_t shapes = 0;    // different ones among them, each stored once
};

// Empty on success. Only the local file is written.
QString share(const doc::PartModel& part, const QString& path, Shared* shared = nullptr);
QString share(const assembly::AssemblyModel& assembly, const QString& path, Shared* shared = nullptr);

} // namespace bl::exchange
