#pragma once

#include <AIS_InteractiveObject.hxx>
#include <Graphic3d_ArrayOfSegments.hxx>
#include <Graphic3d_AspectLine3d.hxx>
#include <Graphic3d_Group.hxx>
#include <Prs3d_Presentation.hxx>
#include <Quantity_Color.hxx>
#include <gp.hxx>

#include <QColor>

#include <vector>

namespace bl::ui {

inline const gp_Dir routeAxes[] = {gp::DX(), gp::DY(), gp::DZ()};

// Lines and crosses over the model while a route is edited. No solid is made or meshed for them.
class RouteStrokes : public AIS_InteractiveObject {
    DEFINE_STANDARD_RTTI_INLINE(RouteStrokes, AIS_InteractiveObject)
public:
    struct Stroke {
        QColor colour;
        float width;
        std::vector<gp_Pnt> lines;
        void line(gp_Pnt a, gp_Pnt b) {
            lines.push_back(a);
            lines.push_back(b);
        }
        void cross(gp_Pnt p, double r) {
            for (const auto& axis : routeAxes)
                line(p.Translated(gp_Vec(axis) * r), p.Translated(gp_Vec(axis) * -r));
        }
    };
    std::vector<Stroke> strokes;
    bool AcceptDisplayMode(int mode) const override { return mode == 0; }

private:
    void Compute(const Handle(PrsMgr_PresentationManager) &, const Handle(Prs3d_Presentation) & prs,
                 int) override {
        for (const auto& s : strokes) {
            if (s.lines.empty())
                continue;
            Handle(Graphic3d_ArrayOfSegments) lines = new Graphic3d_ArrayOfSegments(int(s.lines.size()));
            for (const auto& p : s.lines)
                lines->AddVertex(p);
            auto group = prs->NewGroup();
            const Quantity_Color ink(s.colour.redF(), s.colour.greenF(), s.colour.blueF(), Quantity_TOC_sRGB);
            group->SetGroupPrimitivesAspect(new Graphic3d_AspectLine3d(ink, Aspect_TOL_SOLID, s.width));
            group->AddPrimitiveArray(lines);
        }
    }
    void ComputeSelection(const Handle(SelectMgr_Selection) &, int) override {}
};

} // namespace bl::ui
