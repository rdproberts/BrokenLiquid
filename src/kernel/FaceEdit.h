#pragma once

#include "kernel/Naming.h"

#include <stdexcept>
#include <string>
#include <utility>

namespace bl::kernel {

enum class FaceEditKind { Push, Offset, Move, Replace, Delete };

struct FaceChange {
    FaceEditKind kind = FaceEditKind::Push;
    double distance = 0;
    gp_Trsf motion;
    TopoDS_Face replacement;
    bool heal = true;
    bool tangent = false; // Push: the rounds that run smoothly into the face go with it
};

// An edit that would cost the body another face: the face's name.
struct FaceInTheWay : std::runtime_error {
    FaceInTheWay(const char* what, std::string faceName) : std::runtime_error(what), name(std::move(faceName)) {}
    std::string name;
};

NamedShape editFaces(const NamedShape& body, const std::vector<TopoDS_Face>& faces,
                     const FaceChange& change, const std::string& key);

} // namespace bl::kernel
