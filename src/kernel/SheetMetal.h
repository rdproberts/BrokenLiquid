#pragma once

#include "kernel/Naming.h"

#include <TopoDS_Wire.hxx>

namespace bl::kernel {

enum class SheetKind { Base, Edge, Mitre, Tab, Bend, Hem, Jog, Corner, Flat, Unfold, Fold, Convert };
enum class FlangePosition { Inside, Outside, BendOutside };
enum class SheetRelief { Rectangle, Round, Tear };
enum class HemType { Closed, Open, Teardrop, Rolled };
enum class CornerType { Open, ButtFirst, ButtSecond, Overlap };

struct SheetRules {
    double thickness = 1, radius = 1, kFactor = 0.42;
    SheetRelief relief = SheetRelief::Rectangle;
    double reliefWidth = 1, reliefDepth = 2;

    bool operator==(const SheetRules&) const = default;
};

struct SheetOptions {
    SheetKind kind = SheetKind::Base;
    FlangePosition position = FlangePosition::BendOutside;
    HemType hem = HemType::Open;
    CornerType corner = CornerType::Open;
    double depth = 20, length = 15, angle = 90, height = 5;
    double radius = 0; // zero follows the rules
    double start = 0, end = 0, gap = 0.5;
    bool reverse = false, fixedOther = false;

    bool operator==(const SheetOptions&) const = default;
};

// A pair of cylindrical skins on the current body, in radians and mm.
// The axis follows the inner surface. Its normal at the start fixes the angular origin.
struct SheetBend {
    FaceRef inner, outer;
    gp_Ax1 axis;
    gp_Dir start;
    double angle, radius, thickness, kFactor;
    double allowance() const { return angle * (radius + kFactor * thickness); }
};

struct BendLine {
    SheetBend bend;
    gp_Pnt a, b;
    bool up;
};

struct FlatPattern {
    NamedShape blank;
    TopoDS_Shape folded; // the body it was made of
    gp_Ax3 axes;
    double grain = 0; // degrees from X in the plane of the fixed face
    std::vector<BendLine> lines;
};

// Each step records the two rigid regions and the bend between them.
// Refolding walks this stack backwards, including cuts made on the flat.
struct UnfoldStep {
    NamedShape before, after, moving;
    SheetBend bend;
    double width;
    gp_Trsf move;
};

FlatPattern develop(const NamedShape& body, const SheetRules& rules, const FaceRef& fixed,
                    const std::vector<FaceRef>& selected, std::vector<UnfoldStep>* history = nullptr);
NamedShape refold(NamedShape sheet, const std::vector<UnfoldStep>& history);
NamedShape convertSheet(const NamedShape& source, const TopoDS_Face& fixed,
                        const std::vector<TopoDS_Edge>& rips, const SheetRules& rules,
                        double gap, const std::string& key);

void checkRules(const SheetRules& rules);
std::vector<SheetBend> sheetBends(const NamedShape& body, const SheetRules& rules);
NamedShape roundProfile(NamedShape plate, gp_Dir depth, const SheetRules& rules, const std::string& key);
NamedShape sheetEdges(const NamedShape& body, const std::vector<TopoDS_Edge>& edges,
                      const TopoDS_Wire& profile, const gp_Ax3& plane, const SheetRules& rules,
                      const SheetOptions& options, const std::string& key);
NamedShape bendSheet(const NamedShape& body, const TopoDS_Wire& line, const gp_Ax3& plane,
                     const SheetRules& rules, const SheetOptions& options, const std::string& key);

} // namespace bl::kernel
