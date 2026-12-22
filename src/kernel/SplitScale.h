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

// What a cut remembers of each piece it made, so that the piece keeps its number when the cut is made
// again: numbers follow the order along the cutter the first time only.
struct PieceMark {
    std::string of;                  // what was cut: a body, or a face by its name
    int number = 0;                  // from 1, among the pieces of that
    int overall = 0;                 // for the caller: the piece's number in a cut of several bodies
    std::vector<std::uint32_t> beside; // hashes of the names of what is round it
    gp_Pnt centre;
    double size = 0.0;               // volume or area

    // A result, not an input: features are the same feature whatever their pieces were.
    bool operator==(const PieceMark&) const { return true; }
};
using PieceMarks = std::vector<PieceMark>;

// The pieces in the order of their numbers (marks[i].number is that of the i-th, of `tool.key`). `marks`
// has those of the last time and gets those of now.
std::vector<NamedShape> trimPieces(const NamedShape& body, const SplitTool& tool, PieceMarks& marks);

// A miss returns no pieces and no error, as another body may still be cut.
std::vector<NamedShape> splitBody(const NamedShape& body, const SplitTool& tool, PieceMarks& marks, std::string& error);
NamedShape splitFaces(const NamedShape& body, const std::vector<TopoDS_Face>& faces,
                      const SplitTool& tool, PieceMarks& marks, std::string& error);
NamedShape scaleBody(const NamedShape& body, const gp_Pnt& centre, double x, double y, double z,
                     std::string& error);

} // namespace bl::kernel
