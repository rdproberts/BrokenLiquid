#include "ui/board/BoardPrints.h"

#include "core/Settings.h"

#include <Graphic3d_ArrayOfTriangles.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_Presentation.hxx>
#include <Prs3d_ShadingAspect.hxx>
#include <SelectMgr_Selection.hxx>
#include <Standard_Type.hxx>

namespace bl::ui {
namespace {

constexpr const char* kCopper = "view.boardCopper";
constexpr const char* kPrint = "view.boardPrint";
constexpr const char* kAreas = "view.boardAreas";

class PrintObject : public AIS_InteractiveObject {
    DEFINE_STANDARD_RTTI_INLINE(PrintObject, AIS_InteractiveObject)
public:
    PrintObject(doc::PartModel::PlacedPrint print, const PrintShown& shown, bool always = false) : m_print(std::move(print)), m_shown(shown), m_always(always) {}

    bool AcceptDisplayMode(const int mode) const override { return mode == 0 || mode == 1; }

private:
    // In lines alone there is nothing of it to be seen.
    void Compute(const Handle(PrsMgr_PresentationManager)&, const Handle(Prs3d_Presentation)& prs, const int mode) override {
        if (mode != 1 && !m_always) {
            return;
        }
        for (const doc::PrintLayer& layer : m_print.print->layers()) {
            if (!(layer.kind == doc::PrintLayer::Kind::Print ? m_shown.print : m_shown.copper) || layer.shape.triangles.empty()) {
                continue;
            }
            Handle(Prs3d_ShadingAspect) look = new Prs3d_ShadingAspect();
            look->SetColor(Quantity_Color(layer.color.redF(), layer.color.greenF(), layer.color.blueF(), Quantity_TOC_sRGB));
            look->Aspect()->SetFaceCulling(Graphic3d_TypeOfBackfacingModel_DoubleSided);
            const Handle(Graphic3d_Group) group = prs->NewGroup();
            group->SetGroupPrimitivesAspect(look->Aspect());
            const gp_Dir up = gp_Dir(0, 0, layer.bottom ? -1 : 1).Transformed(m_print.at);
            Handle(Graphic3d_ArrayOfTriangles) triangles = new Graphic3d_ArrayOfTriangles(static_cast<int>(layer.shape.corners.size()),
                                                                                          static_cast<int>(layer.shape.triangles.size()), true);
            for (const auto& [x, y] : layer.shape.corners) {
                triangles->AddVertex(gp_Pnt(x, y, layer.z).Transformed(m_print.at), up);
            }
            const auto& corners = layer.shape.triangles; // counter-clockwise from above; the light falls on the side they go round so
            for (std::size_t i = 0; i + 2 < corners.size(); i += 3) {
                triangles->AddEdges(static_cast<int>(corners[i]) + 1, static_cast<int>(corners[i + (layer.bottom ? 2 : 1)]) + 1,
                                    static_cast<int>(corners[i + (layer.bottom ? 1 : 2)]) + 1);
            }
            group->AddPrimitiveArray(triangles);
        }
    }
    void ComputeSelection(const Handle(SelectMgr_Selection)&, const int) override {}

    doc::PartModel::PlacedPrint m_print;
    PrintShown m_shown;
    bool m_always;
};

} // namespace

PrintShown printShown() {
    const Settings& settings = Settings::global();
    return {settings.get<bool>(kCopper, true), settings.get<bool>(kPrint, true), settings.get<bool>(kAreas, false)};
}

void showPrint(const PrintShown& shown) {
    Settings::global().set(kCopper, shown.copper);
    Settings::global().set(kPrint, shown.print);
    Settings::global().set(kAreas, shown.areas);
}

std::vector<Handle(AIS_InteractiveObject)> boardPrints(const doc::PartModel& model, const PrintShown& shown) {
    std::vector<Handle(AIS_InteractiveObject)> out;
    if (shown.copper || shown.print) {
        for (const auto& print : model.prints) {
            out.push_back(new PrintObject(print, shown));
        }
    }
    return out;
}

Handle(AIS_InteractiveObject) litPrint(std::vector<doc::PrintLayer> layers) {
    doc::PartModel::PlacedPrint print;
    print.print = std::make_shared<doc::BoardPrint>([layers = std::move(layers)] { return layers; });
    return new PrintObject(std::move(print), {}, true);
}

} // namespace bl::ui
