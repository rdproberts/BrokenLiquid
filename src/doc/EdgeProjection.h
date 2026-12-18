#pragma once

#include "doc/PartModel.h"

namespace bl::doc {
int convertEdge(sketch::Sketch& s, const gp_Ax3& plane, const TopoDS_Edge& edge, double pixel);

// The first projection assigns curve ids. Subsequent ones move the same curves and their Fix anchors.
QString projectEdges(SketchFeature& target, ExternalReference& ref, const std::vector<TopoDS_Edge>& edges);
} // namespace bl::doc
