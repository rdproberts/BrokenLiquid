#pragma once

#include <TopoDS_Edge.hxx>
#include <TopoDS_Shape.hxx>
#include <TopoDS_Wire.hxx>

#include <string>
#include <vector>

namespace bl::kernel {

// Rails of a loft: curves that touch each of its profiles and that its sides follow in between. The way there is made
// of sections in between the profiles, moved onto the rails: where two rails are at corners with straight sides
// between them the sides stay straight, elsewhere the section gives way smoothly from one rail to the next.
//
// The sections to loft through, profiles included, each with `steps` stretches to the next profile. Empty with
// `error` if a rail misses a profile, or two rails cross. The edges of all sections match one to one, in order.
std::vector<TopoDS_Wire> sectionsAlong(const std::vector<TopoDS_Wire>& profiles, const std::vector<TopoDS_Wire>& rails,
                                       int steps, std::string* error);

// The largest distance of the rails, between the first and the last profile, from a loft along them.
double railGap(const TopoDS_Shape& loft, const std::vector<TopoDS_Wire>& profiles, const std::vector<TopoDS_Wire>& rails);

// For each edge of `wire`, the index of the one of `edges` it lies on, or -1.
std::vector<int> liesOn(const TopoDS_Wire& wire, const std::vector<TopoDS_Edge>& edges);

} // namespace bl::kernel
