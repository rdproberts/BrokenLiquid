#pragma once

#include "core/Units.h"
#include "kernel/Measure.h"

#include <gp_Pln.hxx>
#include <gp_Trsf.hxx>

#include <array>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace bl::web {

// A snapshot contains only displayed geometry. Repeated components share definitions.
struct Finish {
    std::array<float, 3> rgb{0.72f, 0.76f, 0.81f}; // sRGB
    float metalness = 0, roughness = 0.45f, transparency = 0;
    bool operator==(const Finish&) const = default;
};

struct Body {
    TopoDS_Shape shape;
    Finish material;
    std::vector<std::pair<int, Finish>> faces; // one-based in the stored shape
};

struct Node {
    std::string name;
    int parent = -1;
    int body = -1; // -1 for a component
    gp_Trsf local;
    bool transparent = false;
};

struct Model {
    Units units;
    std::vector<Body> bodies;
    std::vector<Node> nodes;
    gp_Trsf world(int index) const;
    TopoDS_Shape placed(int index) const;
};

inline constexpr size_t maxBytes = 128 * 1024 * 1024;
std::string encode(const Model& model);
Model decode(std::string_view bytes); // throws on a damaged file or unsupported version
std::string measure(const TopoDS_Shape& first, const TopoDS_Shape& second, const Units& units);
gp_Pln sectionPlane(int axis, const TopoDS_Shape& face, double offset);
TopoDS_Shape section(const TopoDS_Shape& shape, const gp_Pln& plane);

} // namespace bl::web
