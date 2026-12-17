#pragma once

#include "kernel/Naming.h"

namespace bl::kernel {

struct SplitTool {
    gp_Ax3 plane;
    std::vector<TopoDS_Edge> edges;
    std::vector<int> ids;
    std::string key;
    TopoDS_Shape cutter; // finite sheet or solid instead of a plane or sketch
};

std::vector<NamedShape> trimPieces(const NamedShape& body, const SplitTool& tool);

// A miss returns no pieces and no error, as another body may still be cut.
std::vector<NamedShape> splitBody(const NamedShape& body, const SplitTool& tool, std::string& error);
NamedShape splitFaces(const NamedShape& body, const std::vector<TopoDS_Face>& faces,
                      const SplitTool& tool, std::string& error);
NamedShape scaleBody(const NamedShape& body, const gp_Pnt& centre, double x, double y, double z,
                     std::string& error);

} // namespace bl::kernel
