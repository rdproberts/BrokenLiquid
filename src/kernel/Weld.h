#pragma once

#include "kernel/Naming.h"
#include "sketch/Sketch.h"

#include <gp_Ax3.hxx>
#include <gp_Pln.hxx>

namespace bl::kernel {

struct StockSection {
    std::string name, shape; // data from the section catalogue, or an embedded sketch
    double width = 0, height = 0, wall = 0, flange = 0;
    std::string sketch;

    bool operator==(const StockSection&) const = default;
};

enum class JointStyle { Mitre, First, Second, Separate };

struct Stock {
    StockSection section;
    std::string key;
    gp_Ax3 frame; // at the start of the path, Z along the path
    gp_Pnt end;
    gp_Pln ends[2]; // outward normals
    double x = 0, y = 0; // locating point in section coordinates
    double length = 0, angles[2]{};
    gp_Ax1 bend;
    double sweep = 0; // radians, zero for straight stock
    bool turned = false; // runs against the line it was drawn as
    std::vector<gp_Pln> more[2]; // further cuts at an end, where several members meet
    double from = 0, to = 0; // where the material starts and stops: mm along the frame, or radians about the bend
    bool flat[2]{true, true}; // the end is still where `ends` says
    TopoDS_Shape made; // the shape it describes; another one means that it was worked on
};

sketch::Sketch sectionSketch(const StockSection& section);
void joinStock(std::vector<Stock>& members, JointStyle style, double gap);
NamedShape makeStock(Stock& stock);
// The stock of a moved, turned, mirrored or evenly scaled body, now `shape`.
Stock movedStock(const Stock& stock, const gp_Trsf& move, const TopoDS_Shape& shape);
// After a cut: the length and the ends that `shape` still has. Holes and notches leave them as they were.
Stock workedStock(const Stock& stock, const TopoDS_Shape& shape);
gp_Pln trimPlane(const Stock& member, int end, const Stock& target);
NamedShape endCap(const Stock& stock, int end, double thickness, double inset,
                   double chamfer, const std::string& key);
NamedShape gusset(const Stock& a, const Stock& b, double size, double thickness, double position,
                  double clip, const std::string& key);

} // namespace bl::kernel
