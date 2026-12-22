#pragma once

#include <TopoDS_Face.hxx>

namespace bl::kernel {

// The face on a cylinder, cone, sphere or torus instead of a surface that is one but was made by turning or
// extruding a curve, as in IGES files. The library offsets, extends and joins only the real ones reliably.
// `face` itself when it is not one of these.
TopoDS_Face analytic(const TopoDS_Face& face);

} // namespace bl::kernel
