#pragma once

#include "kernel/Naming.h"
#include "sketch/Sketch.h"

namespace bl::kernel {

enum class RibSide { Both, First, Second };

struct RibSizes {
    double thickness = 2.0;
    double draft = 0.0; // degrees of flare on each side towards the support
    RibSide side = RibSide::Both;
    bool normal = false;
    bool reverse = false;
    bool web = false;

    bool operator==(const RibSizes&) const = default;
};

// The part of the wall from the open sketch up to the bodies it meets.
NamedShape rib(const sketch::Sketch& sketch, const gp_Ax3& plane, const RibSizes& sizes,
               const std::vector<const NamedShape*>& bodies, const std::string& key, std::string& error);

// A cap for one flat face. Negative heights make a cutting tool inside the body.
NamedShape dome(const NamedShape& body, const TopoDS_Face& face, double height, bool continuous,
                const std::string& key, std::string& error);

} // namespace bl::kernel
