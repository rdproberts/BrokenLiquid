#pragma once

// JSON forms shared by the native files (parts and assemblies): points and the face and edge
// references of persistent naming (ADR 0003).

#include "kernel/Naming.h"

#include <gp_XYZ.hxx>

#include <QString>

#include <nlohmann/json.hpp>

#include <string>

namespace bl::doc {

nlohmann::json xyz(const gp_XYZ& v); // [x, y, z]
gp_XYZ toXyz(const nlohmann::json& j);

// Where in `j` a number is not finite ("components / 2 / placement"), empty when all are: JSON has no
// way to write one, so the file could not be read again.
std::string notFinite(const nlohmann::json& j);
// Refuses to save such a model: true when it is fine, else `error` says what to do.
bool allFinite(const nlohmann::json& model, QString* error);

nlohmann::json faceRefJson(const kernel::FaceRef& ref);
kernel::FaceRef faceRefFrom(const nlohmann::json& j);

nlohmann::json edgeRefJson(const kernel::EdgeRef& ref);
kernel::EdgeRef edgeRefFrom(const nlohmann::json& j);

} // namespace bl::doc
