#pragma once

#include "kernel/Naming.h"

namespace bl::kernel {

enum class FaceEditKind { Push, Offset, Move, Replace, Delete };

struct FaceChange {
    FaceEditKind kind = FaceEditKind::Push;
    double distance = 0;
    gp_Trsf motion;
    TopoDS_Face replacement;
    bool heal = true;
};

NamedShape editFaces(const NamedShape& body, const std::vector<TopoDS_Face>& faces,
                     const FaceChange& change, const std::string& key);

} // namespace bl::kernel
