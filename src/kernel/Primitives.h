#pragma once

#include "kernel/Naming.h"

#include <TopoDS_Wire.hxx>
#include <gp_Ax2.hxx>

#include <span>

namespace bl::kernel {

enum class PrimitiveKind { Box, Cylinder, Sphere, Cone, Torus, Spring, Pipe };

// Diameters of rings and coils are measured to the centre of the tube or wire.
struct PrimitiveSizes {
    PrimitiveKind kind = PrimitiveKind::Box;
    double width = 40.0, depth = 30.0, height = 20.0;
    double diameter = 20.0;
    double bottomDiameter = 30.0, topDiameter = 0.0;
    double ringDiameter = 30.0, tubeDiameter = 6.0;
    double coilDiameter = 20.0, wireDiameter = 2.0, pitch = 5.0, turns = 5.0;
    bool leftHand = false;
    double outerDiameter = 10.0, wall = 0.0; // zero gives a solid rod

    bool operator==(const PrimitiveSizes&) const = default;
};

// One list of the sizes for the panel, equations and files.
struct PrimitiveDimension {
    const char* name;
    const char* label;
    double PrimitiveSizes::*value;
    bool allowZero = false;
};
std::span<const PrimitiveDimension> primitiveDimensions(PrimitiveKind kind);

// Check the sizes even when the feature is suppressed and has no shape to build.
std::string primitiveSizeError(const PrimitiveSizes& sizes);

// The base is centred on the frame, or the whole solid for a sphere or torus.
// A pipe follows the supplied wire, with its section normal to the path.
// `coiled`: a pipe's path is a helix or spiral, whose turns the caller has checked stay clear of
// each other; it is swept as a spring's wire is.
NamedShape primitive(const PrimitiveSizes& sizes, const gp_Ax2& frame, const TopoDS_Wire& path,
                     const std::string& feature, std::string* error, bool coiled = false);

} // namespace bl::kernel
