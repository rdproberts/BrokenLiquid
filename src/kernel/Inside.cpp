#include "kernel/Inside.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepBndLib.hxx>
#include <BRepClass3d_SolidClassifier.hxx>
#include <IntCurvesFace_Intersector.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <gp_Lin.hxx>

#include <algorithm>
#include <array>
#include <cmath>
#include <limits>

namespace bl::kernel {

Inside::Inside(const TopoDS_Shape& solids) : m_solids(solids) {
    for (TopExp_Explorer solid(solids, TopAbs_SOLID); solid.More(); solid.Next()) {
        for (TopExp_Explorer it(solid.Current(), TopAbs_FACE); it.More(); it.Next()) {
            Part part;
            part.face = TopoDS::Face(it.Current());
            if (part.face.Orientation() == TopAbs_INTERNAL || part.face.Orientation() == TopAbs_EXTERNAL) {
                continue;
            }
            BRepBndLib::Add(part.face, part.box);
            part.box.Enlarge(1e-6);
            part.plain = BRepAdaptor_Surface(part.face, false).GetType() < GeomAbs_BezierSurface;
            m_box.Add(part.box);
            m_faces.push_back(std::move(part));
        }
    }
}

Inside::~Inside() = default;
Inside::Inside(Inside&&) noexcept = default;
Inside& Inside::operator=(Inside&&) noexcept = default;

TopAbs_State Inside::at(const gp_Pnt& point, double tolerance) {
    if (m_faces.empty() || m_box.IsOut(Bnd_Box(point, point.Translated(gp_Vec(tolerance, tolerance, tolerance))))) {
        return TopAbs_OUT;
    }
    // Askew, so that a ray seldom runs along a face; those that meet few faces not yet ready come first.
    static const std::array<gp_Dir, 10> kWays{gp_Dir(0.9, 0.31, 0.17),  gp_Dir(-0.87, 0.23, 0.29), gp_Dir(0.21, 0.93, -0.27),
                                              gp_Dir(-0.19, -0.89, 0.33), gp_Dir(0.27, -0.16, 0.91), gp_Dir(0.13, 0.34, -0.88),
                                              gp_Dir(0.61, 0.57, 0.53), gp_Dir(-0.59, 0.51, -0.63), gp_Dir(0.47, -0.67, -0.55),
                                              gp_Dir(-0.63, -0.49, 0.61)};
    struct Ray {
        gp_Lin line;
        std::vector<Part*> meets;
        int unready = 0;
    };
    std::array<Ray, kWays.size()> rays;
    for (std::size_t i = 0; i < rays.size(); ++i) {
        rays[i].line = gp_Lin(point, kWays[i]);
        for (Part& f : m_faces) {
            if (!f.box.IsOut(rays[i].line)) {
                rays[i].meets.push_back(&f);
                rays[i].unready += f.plain || f.meet ? 0 : 1;
            }
        }
    }
    std::ranges::stable_sort(rays, {}, &Ray::unready);
    int in = 0, out = 0;
    for (Ray& ray : rays) { // two that agree decide
        double nearest = std::numeric_limits<double>::max();
        bool clear = true, leaves = false;
        for (Part* f : ray.meets) {
            if (!f->meet) {
                f->meet = std::make_unique<IntCurvesFace_Intersector>(f->face, 1e-9);
            }
            f->meet->Perform(ray.line, -tolerance, std::numeric_limits<double>::max());
            if (!f->meet->IsDone()) {
                clear = false;
                break;
            }
            for (int i = 1; i <= f->meet->NbPnt(); ++i) {
                const double w = f->meet->WParameter(i);
                if (std::abs(w) <= tolerance) {
                    return TopAbs_ON;
                }
                if (w < nearest) {
                    nearest = w;
                    clear = f->meet->State(i) == TopAbs_IN && f->meet->Transition(i) != IntCurveSurface_Tangent;
                    leaves = f->meet->Transition(i) == IntCurveSurface_Out;
                }
            }
        }
        if (clear && ++(leaves ? in : out) == 2) {
            return leaves ? TopAbs_IN : TopAbs_OUT;
        }
    }
    BRepClass3d_SolidClassifier whole(m_solids, point, tolerance);
    return whole.State();
}

} // namespace bl::kernel
