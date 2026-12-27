#pragma once

#include "kernel/Features.h"

namespace bl::kernel {

struct Section {
    TopoDS_Wire wire;
    std::vector<std::pair<TopoDS_Edge, std::string>> edges;
};

// A named section retains the sketch curve or model edge behind each side.
Section surfaceSection(const std::vector<TopoDS_Edge>& edges, const std::vector<std::string>& names);

NamedShape planarSurface(const TopoDS_Wire& loop, const std::string& key);
NamedShape extrudedSurface(const Section& profile, const gp_Dir& normal, double depth, double back,
                           const TopoDS_Face& limit, const std::string& key);
NamedShape revolvedSurface(const Section& profile, const gp_Ax1& axis, double degrees, const std::string& key);
NamedShape sweptSurface(const Section& profile, const TopoDS_Wire& path, const std::optional<gp_Ax2>& fixed,
                        const std::string& key);
NamedShape loftedSurface(const std::vector<Section>& sections, bool ruled, const std::string& key,
                         const std::vector<TopoDS_Wire>& rails = {});
NamedShape offsetSurface(const TopoDS_Face& face, double distance, const std::string& key);
// Whether the face, moved by `distance` to the side it faces, gets as far as its centre of curvature somewhere:
// it would fold over there.
bool bendsTooMuch(const TopoDS_Face& face, double distance);
NamedShape ruledSurface(const TopoDS_Edge& edge, const TopoDS_Face& support, bool tangent,
                        const std::optional<gp_Dir>& direction, double length, const std::string& key);

// `opposite`, for two open rails: joins the start of one to the end of the other, by the directions of their curves; or
// (false) start to start. Without it the pairs of ends that are nearer.
NamedShape fillSurface(std::vector<TopoDS_Edge> edges, const std::vector<TopoDS_Face>& supports,
                       const std::vector<gp_Pnt>& points, const std::vector<TopoDS_Edge>& guides,
                       bool boundary, const std::string& key, std::optional<bool> opposite = {});
// How far apart the ends of two rails are in all, joined start to start and start to end; nothing for closed ones.
std::optional<std::array<double, 2>> railSpans(const TopoDS_Edge& a, const TopoDS_Edge& b);
// `strict`: refuses sheets that overlap or cross, or whose edges are farther apart somewhere than the tolerance.
NamedShape knit(const std::vector<NamedShape>& sheets, double tolerance, bool solid, bool strict = false);
NamedShape untrim(const TopoDS_Face& face, bool holesOnly, const std::string& key);
NamedShape extend(const NamedShape& sheet, const std::vector<TopoDS_Edge>& edges, double distance,
                  bool linear, const std::string& key);
NamedShape thicken(const NamedShape& sheet, double thickness, bool both, const std::string& key);

} // namespace bl::kernel
