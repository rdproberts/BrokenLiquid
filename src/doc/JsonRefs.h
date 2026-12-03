#pragma once

// JSON forms shared by the native files (parts and assemblies): points and the face and edge
// references of persistent naming (ADR 0003).

#include "kernel/Naming.h"

#include <gp_XYZ.hxx>

#include <nlohmann/json.hpp>

namespace bl::doc {

nlohmann::json xyz(const gp_XYZ& v); // [x, y, z]
gp_XYZ toXyz(const nlohmann::json& j);

nlohmann::json faceRefJson(const kernel::FaceRef& ref);
kernel::FaceRef faceRefFrom(const nlohmann::json& j);

nlohmann::json edgeRefJson(const kernel::EdgeRef& ref);
kernel::EdgeRef edgeRefFrom(const nlohmann::json& j);

} // namespace bl::doc
