#pragma once

#include "kernel/Naming.h"

namespace bl::kernel {

enum class PlasticKind { Lip, Hook, Groove, Boss };
enum class LipMode { Pair, LipOnly, GrooveOnly };

struct PlasticSizes {
    PlasticKind kind = PlasticKind::Lip;
    LipMode mode = LipMode::LipOnly;
    bool outside = false;
    double width = 1.5, height = 2, clearance = 0.2;
    double length = 12, root = 2, tip = 1, catchDepth = 1.5, catchAngle = 45, direction = 0;
    double diameter = 8, draft = 1, fillet = 0.5, pinHeight = 3;
    int ribs = 0;
    double ribThickness = 1, ribHeight = 4, ribLength = 5;
    bool toWalls = false, pin = false;

    bool operator==(const PlasticSizes&) const = default;
};

// The picked face sets the parting plane. The lip grows out of it, the
// matching cut goes into the other half (or into this half for GrooveOnly).
NamedShape lipTool(const TopoDS_Face& face, const std::vector<TopoDS_Edge>& chain,
                   const PlasticSizes& sizes, bool cutter, const std::string& key);

// Local X points towards the catch, Z out of the support face. A clearance
// offsets every side of the hook section for the matching pocket.
NamedShape hookTool(const gp_Ax3& axes, const PlasticSizes& sizes, double clearance,
                    const std::string& key);
NamedShape mountingBoss(const NamedShape& body, const gp_Ax3& axes, const PlasticSizes& sizes,
                        double coreDiameter, const std::string& key);

} // namespace bl::kernel
