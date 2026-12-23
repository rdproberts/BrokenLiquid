#pragma once

// Emboss and engrave (PLAN.md §12.1): a sketch's regions (shapes or text) laid on a face of the
// model and raised from it or cut into it. On a cylinder they wrap round it, lengths along the
// sketch kept; on a flat face they land where the sketch normal carries them.

#include "kernel/Features.h"

#include <string>

namespace bl::kernel {

// What a shape of this height on the face adds, or takes away, when all of it is on the face.
double embossVolume(const Profile& profile, const TopoDS_Face& face, double height);

// The solid an emboss adds (height > 0) or an engraving cuts (height < 0, as deep as -height): the
// profile's faces laid on `face` (flat and parallel to the sketch, or a cylinder whose axis lies
// along the sketch plane) and thickened out of the material or into it. It reaches a little into
// the material (or out of it) so the boolean that follows meets no face flush: `reach` times as far
// as usual, 0 only for a flat face. Every face is named "<feature>/Emboss". Null, with `error` set,
// when the face or sketch does not suit.
NamedShape embossTool(const Profile& profile, const gp_Ax3& sketchPlane, const TopoDS_Face& face, double height,
                      const std::string& feature, std::string& error, double reach = 1.0);

} // namespace bl::kernel
