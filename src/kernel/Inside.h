#pragma once

#include <Bnd_Box.hxx>
#include <TopAbs_State.hxx>
#include <TopoDS_Face.hxx>
#include <TopoDS_Shape.hxx>
#include <gp_Pnt.hxx>

#include <memory>
#include <vector>

class IntCurvesFace_Intersector;

namespace bl::kernel {

// Tells whether points lie in solids. The library's own classifier first gets every face ready to be met, which
// takes half a second for a body with a few modelled threads; this one only those that a ray from the point meets.
class Inside {
public:
    explicit Inside(const TopoDS_Shape& solids);
    ~Inside();
    Inside(Inside&&) noexcept;
    Inside& operator=(Inside&&) noexcept;

    // In, out or (within `tolerance`) on the surface.
    TopAbs_State at(const gp_Pnt& point, double tolerance = 1e-7);

private:
    struct Part {
        TopoDS_Face face;
        Bnd_Box box;
        bool plain = true; // a plane, cylinder, cone, sphere or torus
        std::unique_ptr<IntCurvesFace_Intersector> meet;
    };
    TopoDS_Shape m_solids;
    Bnd_Box m_box;
    std::vector<Part> m_faces;
};

} // namespace bl::kernel
