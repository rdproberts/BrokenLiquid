#pragma once

#include "planar/Area.h"

#include <map>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace bl::fabrication::read {

using planar::Area;
using planar::Length;
using planar::Point;
using Attributes = std::map<std::string, std::vector<std::string>>;

struct Edge {
    Point start, end;
    std::optional<Point> centre; // equal ends with a centre describe a complete circle
    bool clockwise = false;
};

struct Shape {
    enum Kind { Flash, Stroke, Region } kind = Flash;
    int tool = 0;
    bool clear = false;
    Point at; // flash or drill centre
    std::shared_ptr<const Area> mask; // transformed aperture centred on its own origin
    Length diameter = 0; // circular stroke or drill
    Edge edge;
    std::vector<std::vector<Edge>> contours;
    Attributes attributes;
    std::optional<bool> plated;
    bool fromBlock = false;

    Area polygons() const;
};

struct Plot {
    Attributes file;
    std::vector<Shape> shapes; // plot order after expanding blocks and repeats
    std::vector<std::string> unknown;
    std::vector<std::string> legacy;
    Length step = 0; // about the smallest step its numbers can take
    Area polygons() const;
};

// Throws std::runtime_error for malformed input. Check unknown before using a
// partial picture for comparison. File polarity is metadata, not an infinite fill.
Plot gerber(std::string_view input);

} // namespace bl::fabrication::read
