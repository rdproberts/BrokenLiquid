#pragma once

#include "doc/PartModel.h"

namespace bl::doc {
int convertEdge(sketch::Sketch& s, const gp_Ax3& plane, const TopoDS_Edge& edge, double pixel);

// The first projection assigns curve ids. Subsequent ones move the same curves and their Fix anchors; `now` are the
// edges by name, which become the reference's: a curve whose edge is not among them goes, a new edge gets a new curve,
// and one whose curve was deleted from the sketch stays out. A null edge could not be found: its curve stays put.
QString projectEdges(SketchFeature& target, ExternalReference& ref, const std::vector<TopoDS_Edge>& edges,
                     const std::vector<kernel::EdgeRef>& now);

// Where two straight edges met, directly or with a rounded corner between them, they meet again after one of them moved
// and the other was held: both are made longer or shorter, and the rounding keeps its radius. `before`: how it was.
void closeCorners(sketch::Sketch& now, const sketch::Sketch& before);

// The outline of a flat face, its holes included, as a sketch in the face's own axes, X along its longest straight
// edge; empty when the face is not flat.
sketch::Sketch outlineOf(const TopoDS_Face& face);
} // namespace bl::doc
