// Browser-only presentation. Geometry and picking stay in model millimetres.
#include "Model.h"

#include <AIS_ColoredShape.hxx>
#include <AIS_InteractiveContext.hxx>
#include <BRepBndLib.hxx>
#include <Bnd_Box.hxx>
#include <Graphic3d_ClipPlane.hxx>
#include <NCollection_IndexedMap.hxx>
#include <OpenGl_GraphicDriver.hxx>
#include <Prs3d_LineAspect.hxx>
#include <Prs3d_ShadingAspect.hxx>
#include <StdSelect_BRepOwner.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>
#include <V3d_DirectionalLight.hxx>
#include <V3d_View.hxx>
#include <V3d_Viewer.hxx>
#include <Wasm_Window.hxx>

#include <emscripten/bind.h>

#include <algorithm>
#include <cmath>
#include <stdexcept>

namespace bl::web {
namespace {

using emscripten::val;

Quantity_Color colorOf(const Finish& f) {
    return Quantity_Color(f.rgb[0], f.rgb[1], f.rgb[2], Quantity_TOC_sRGB);
}

// Metals scatter little light, so their base colour is dimmed and their highlight takes that
// colour. A white highlight on top of the full colour turned a metal face square to the camera
// light white.
Quantity_Color shadedOf(const Finish& f) {
    return Quantity_Color(colorOf(f).Rgb() * (1 - 0.35f * f.metalness));
}

Graphic3d_MaterialAspect surface(const Finish& f, bool transparent) {
    Graphic3d_MaterialAspect m(Graphic3d_NameOfMaterial_Plastified);
    m.SetShininess(1 - f.roughness);
    const auto highlight =
        NCollection_Vec3<float>(0.15f * (1 - f.metalness)) + colorOf(f).Rgb() * (0.6f * f.metalness);
    m.SetSpecularColor(Quantity_Color(highlight));
    auto pbr = m.PBRMaterial();
    pbr.SetColor(colorOf(f));
    pbr.SetMetallic(f.metalness);
    pbr.SetRoughness(f.roughness);
    m.SetPBRMaterial(pbr);
    m.SetTransparency(std::max(f.transparency, transparent ? 0.65f : 0.f));
    return m;
}

class Viewer {
    occ::handle<Wasm_Window> window;
    occ::handle<V3d_View> view;
    occ::handle<AIS_InteractiveContext> context;
    occ::handle<Graphic3d_ClipPlane> clip;
    std::vector<occ::handle<AIS_ColoredShape>> objects;

    Model model;
    Bnd_Box bounds;
    TopoDS_Shape first;
    gp_Pln base;

    void draw(int i) {
        const Node& node = model.nodes[i];
        const auto& body = model.bodies.at(node.body);
        bool transparent = false;
        for (int j = i; j >= 0; j = model.nodes[j].parent) {
            transparent |= model.nodes[j].transparent;
        }
        const auto shape = model.placed(i);
        BRepBndLib::Add(shape, bounds);
        auto& object = objects[i];
        object = new AIS_ColoredShape(shape);
        const auto mat = surface(body.material, transparent);
        object->SetMaterial(mat);
        object->SetColor(shadedOf(body.material));
        object->SetTransparency(mat.Transparency());
        object->Attributes()->SetFaceBoundaryDraw(true);
        if (!body.faces.empty()) {
            NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
            TopExp::MapShapes(shape, TopAbs_FACE, faces);
            for (const auto& [index, finish] : body.faces) {
                const auto& face = faces.FindKey(index);
                const auto look = surface(finish, transparent);
                object->SetCustomColor(face, shadedOf(finish));
                object->SetCustomTransparency(face, look.Transparency());
                auto drawer = object->CustomAspects(face);
                drawer->ShadingAspect()->SetMaterial(look);
                drawer->SetOwnMaterial();
            }
        }
        context->Display(object, AIS_Shaded, -1, false);
    }

public:
    void start() {
        window = new Wasm_Window("#canvas");
        occ::handle<OpenGl_GraphicDriver> driver = new OpenGl_GraphicDriver(nullptr);
        occ::handle<V3d_Viewer> viewer = new V3d_Viewer(driver);
        viewer->SetDefaultLights();
        occ::handle<V3d_DirectionalLight> key = new V3d_DirectionalLight(gp_Dir(0.4, -1, -0.5));
        key->SetIntensity(0.55f);
        viewer->AddLight(key);
        viewer->SetLightOn();
        view = viewer->CreateView();
        view->SetImmediateUpdate(false);
        view->SetWindow(window);
        view->SetBackgroundColor(Quantity_Color(0.93, 0.95, 0.97, Quantity_TOC_sRGB));
        view->SetShadingModel(Graphic3d_TypeOfShadingModel_Phong);
        view->ChangeRenderingParams().NbMsaaSamples = 4; // smooth silhouettes and face boundaries
        context = new AIS_InteractiveContext(viewer);
        context->DefaultDrawer()->SetFaceBoundaryAspect(
            new Prs3d_LineAspect(Quantity_Color(0.1, 0.15, 0.2, Quantity_TOC_sRGB), Aspect_TOL_SOLID, 1));
        auto selected = context->HighlightStyle(Prs3d_TypeOfHighlight_LocalSelected);
        selected->SetColor(Quantity_Color(0.12, 0.44, 0.85, Quantity_TOC_sRGB));
        selected->SetZLayer(Graphic3d_ZLayerId_Top);
        selected->SetDisplayMode(AIS_Shaded);
        auto hover = context->HighlightStyle(Prs3d_TypeOfHighlight_LocalDynamic);
        hover->SetColor(Quantity_Color(0.13, 0.76, 0.9, Quantity_TOC_sRGB));
        hover->SetDisplayMode(AIS_Shaded);
        context->SetPixelTolerance(6);
        clip = new Graphic3d_ClipPlane();
        clip->SetCapping(true);
        clip->SetCappingColor(Quantity_Color(0.98, 0.59, 0.19, Quantity_TOC_sRGB));
        clip->SetOn(false);
        view->AddClipPlane(clip);
        resize();
    }

    void resize() {
        window->DoResize();
        view->MustBeResized();
        view->Redraw();
    }

    val open(const std::string& bytes) {
        auto next = decode(bytes);
        context->RemoveAll(false);
        model = std::move(next);
        clip->SetOn(false);
        first.Nullify();
        bounds.SetVoid();
        objects.assign(model.nodes.size(), {});

        val tree = val::array();
        for (int i = 0; i < int(model.nodes.size()); ++i) {
            const Node& n = model.nodes[i];
            val item = val::object();
            item.set("name", n.name);
            item.set("parent", n.parent);
            item.set("body", n.body);
            tree.call<void>("push", item);
            if (n.body >= 0) {
                draw(i);
            }
        }
        orient(0);
        return tree;
    }

    void fit() {
        view->FitAll(0.08, false);
        view->ZFitAll();
        view->Redraw();
    }

    void orient(int i) {
        static const gp_Dir directions[] = {{1, 1, 1}, {0, 0, 1}, {0, 0, -1}, {-1, 0, 0}, {1, 0, 0},
                                            {0, 1, 0}, {0, -1, 0}, {0.9, 0.53, 1}, {0.62, 0.42, 1}};
        const auto d = directions[std::clamp(i, 0, 8)];
        view->SetProj(d.X(), d.Y(), d.Z());
        if (i == 5 || i == 6) {
            view->SetUp(0, 0, i == 5 ? -1 : 1);
        } else {
            view->SetUp(0, 1, 0);
        }
        fit();
    }

    void pickMode(int mode, bool keep = false) {
        if (!keep) {
            first.Nullify();
            context->ClearSelected(false);
        }
        context->ClearDetected(false);
        context->Deactivate();
        const TopAbs_ShapeEnum types[] = {TopAbs_FACE, TopAbs_EDGE, TopAbs_VERTEX};
        if (mode > 0) {
            const auto kind = types[std::min(mode, 3) - 1];
            // The context loads displayed objects into the selector on first use.
            context->Activate(AIS_Shape::SelectionMode(kind));
        }
        view->Redraw();
    }

    void show(int index, bool on, int mode) {
        std::vector<bool> branch(objects.size());
        branch.at(index) = true;
        for (size_t i = index; i < objects.size(); ++i) {
            const int parent = model.nodes[i].parent;
            if (parent >= 0 && branch[parent]) {
                branch[i] = true;
            }
            if (branch[i] && !objects[i].IsNull()) {
                if (on) {
                    context->Display(objects[i], AIS_Shaded, -1, false);
                } else {
                    context->Erase(objects[i], false);
                }
            }
        }
        pickMode(mode);
    }

    std::string pick(int x, int y, bool section) {
        context->MoveTo(x, y, view, false);
        const auto owner = occ::handle<StdSelect_BRepOwner>::DownCast(context->DetectedOwner());
        if (owner.IsNull() || !owner->HasShape()) {
            return "Pick geometry on a visible body.";
        }
        const auto hit = owner->Shape();
        if (section) {
            base = sectionPlane(-1, hit, 0);
            return {};
        }
        const bool start = first.IsNull();
        context->SelectDetected(start ? AIS_SelectionScheme_Replace : AIS_SelectionScheme_Add);
        view->Redraw();
        if (start) {
            first = hit;
            return measure(first, {}, model.units);
        }
        const auto a = first;
        first.Nullify();
        return measure(a, hit, model.units);
    }

    val range(int axis) {
        if (axis >= 0) {
            base = sectionPlane(axis, {}, 0);
        }
        const auto lo = bounds.CornerMin(), hi = bounds.CornerMax();
        double min = 1e100, max = -1e100;
        for (int i = 0; i < 8; ++i) {
            const gp_Pnt corner(i & 1 ? hi.X() : lo.X(), i & 2 ? hi.Y() : lo.Y(), i & 4 ? hi.Z() : lo.Z());
            const auto d = gp_Vec(base.Location(), corner).Dot(gp_Vec(base.Axis().Direction()));
            min = std::min(min, d);
            max = std::max(max, d);
        }
        val result = val::object();
        result.set("min", min);
        result.set("max", max);
        return result;
    }

    std::string slice(bool enabled, double offset, bool flip) {
        auto plane = base.Translated(gp_Vec(base.Axis().Direction()) * offset);
        if (flip) {
            plane.SetAxis(gp_Ax1(plane.Location(), plane.Axis().Direction().Reversed()));
        }
        clip->SetEquation(plane);
        clip->SetOn(enabled);
        view->Redraw();
        return units::formatLength(offset, model.units);
    }

    void rotate(int x, int y, bool start) {
        if (start) {
            view->StartRotation(x, y);
        } else {
            view->Rotation(x, y);
            view->Redraw();
        }
    }
    void pan(int x, int y) {
        view->Pan(x, -y);
        view->Redraw();
    }
    void zoom(double factor) {
        view->SetZoom(factor);
        view->Redraw();
    }
    void hover(int x, int y) { context->MoveTo(x, y, view, true); }
};

EMSCRIPTEN_BINDINGS(viewer) {
    emscripten::class_<Viewer>("Viewer")
        .constructor<>()
        .function("start", &Viewer::start)
        .function("resize", &Viewer::resize)
        .function("open", &Viewer::open)
        .function("fit", &Viewer::fit)
        .function("orient", &Viewer::orient)
        .function("show", &Viewer::show)
        .function("pickMode", &Viewer::pickMode)
        .function("pick", &Viewer::pick)
        .function("range", &Viewer::range)
        .function("slice", &Viewer::slice)
        .function("rotate", &Viewer::rotate)
        .function("pan", &Viewer::pan)
        .function("zoom", &Viewer::zoom)
        .function("hover", &Viewer::hover);
}

} // namespace
} // namespace bl::web
