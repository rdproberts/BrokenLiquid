#include "render/OcctViewer.h"

#include <AIS_Shape.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <Graphic3d_CLight.hxx>
#include <Graphic3d_CView.hxx>
#include <Graphic3d_CubeMapSeparate.hxx>
#include <Graphic3d_GraphicDriver.hxx>
#include <Graphic3d_MaterialAspect.hxx>
#include <Graphic3d_PBRMaterial.hxx>
#include <Image_PixMap.hxx>

#include <QImage>
#include <QSaveFile>
#include <QScopeGuard>

#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

namespace bl::render {
namespace {

gp_Pnt point(const doc::Triple& a) { return {a[0], a[1], a[2]}; }
gp_Dir direction(const doc::Triple& a) { return {a[0], a[1], a[2]}; }
doc::Triple triple(const gp_XYZ& v) { return {v.X(), v.Y(), v.Z()}; }

// A sky and two softboxes in linear light. Generate all six sides from
// directions so the luminance agrees along the joins. The view reads a cube
// map with the world's Z as its up (its sides are (y, z, x) of the world),
// while models here have Y up: work in world directions, Y up.
Handle(Graphic3d_CubeMap) environment(const QString& name) {
    constexpr int n = 128;
    NCollection_Array1<Handle(Image_PixMap)> faces(0, 5);
    const bool dark = name == "dark", sky = name == "outdoor";
    for (int side = 0; side < 6; ++side) {
        auto& image = faces(side);
        image = new Image_PixMap;
        if (!image->InitZero(Image_Format_RGBF, n, n)) {
            throw Standard_Failure("Cannot allocate the environment map.");
        }
        for (int y = 0; y < n; ++y) {
            for (int x = 0; x < n; ++x) {
                const double u = (2. * x + 1) / n - 1, v = (2. * y + 1) / n - 1;
                const gp_Dir dirs[] = {{1, -v, -u}, {-1, -v, u}, {u, 1, v}, {u, -1, -v}, {u, -v, 1}, {-u, -v, -1}};
                const auto& c = dirs[side];
                const gp_Dir d(c.Z(), c.X(), c.Y()); // in the world
                const double h = (d.Y() + 1) * 0.5;
                const double key = std::pow(std::max(0., d.Dot(gp_Dir(1, 3, 2))), sky ? 350 : 25);
                const double rim = std::pow(std::max(0., d.Dot(gp_Dir(-3, 1, -1))), 50);
                const double base = dark ? 0.012 + 0.04 * h : 0.14 + 0.55 * h;
                const double boost = (sky ? 12 : 3) * key + (dark ? 2 : 1) * rim;
                const double blue = sky ? h * h * 0.36 : 0.02;
                auto* rgb = reinterpret_cast<float*>(image->ChangeRow(y)) + 3 * x;
                rgb[0] = static_cast<float>(std::max(0., base + boost - blue));
                rgb[1] = static_cast<float>(base + boost - blue * 0.4);
                rgb[2] = static_cast<float>(base + boost + blue);
            }
        }
    }
    return new Graphic3d_CubeMapSeparate(faces);
}

void tracing(Graphic3d_RenderingParams& p, int samples) {
    p.Method = Graphic3d_RM_RAYTRACING;
    p.NbMsaaSamples = 0;
    p.IsAntialiasingEnabled = false;
    p.IsGlobalIlluminationEnabled = true;
    p.IsReflectionEnabled = true;
    p.IsTransparentShadowEnabled = true;
    p.IsShadowEnabled = true;
    p.RaytracingDepth = 6;
    p.SamplesPerPixel = samples;
}

} // namespace

doc::Camera OcctViewer::camera(const QString& name) const {
    const auto& c = m_view->Camera();
    return {name, triple(c->Eye().XYZ()), triple(c->Center().XYZ()), triple(c->Up().XYZ()),
            c->Scale(), c->FOVy(), !c->IsOrthographic()};
}

void OcctViewer::applyScene(const doc::Scene& scene) {
    if (!m_glReady || scene == m_scene) {
        return;
    }
    const bool plain = scene.environment == "engineering";
    const bool pbr = !plain || !scene.finishes.empty() || scene.ground;
    m_view->SetShadingModel(pbr ? Graphic3d_TypeOfShadingModel_Pbr : Graphic3d_TypeOfShadingModel_Phong);
    if (scene.environment != m_scene.environment) {
        auto& params = m_view->ChangeRenderingParams();
        params.UseEnvironmentMapBackground = !plain;
        if (plain) {
            m_view->SetImageBasedLighting(false);
            m_view->SetBgGradientColors(Quantity_Color(0.905, 0.93, 0.956, Quantity_TOC_RGB),
                                        Quantity_Color(0.485, 0.565, 0.652, Quantity_TOC_RGB),
                                        Aspect_GradientFillMethod_Vertical, false);
        } else {
            params.PbrEnvPow2Size = 7;
            params.PbrEnvBakingDiffNbSamples = 128;
            params.PbrEnvBakingSpecNbSamples = 64;
            // Off first: after a path-traced frame the view no longer bakes a new map
            // while the old one is on, and metals go on reflecting the previous lighting.
            m_view->SetImageBasedLighting(false);
            m_view->SetBackgroundCubeMap(environment(scene.environment), true, false);
            m_view->SetImageBasedLighting(true);
        }
    }
    // The viewer's own lights are meant for its usual shading. A physically based one takes in all of their
    // light, and paint and metal come out far too bright: blue as cyan, steel as white.
    const bool soft = plain && pbr && scene.lights.empty();
    if (m_scene.lights != scene.lights || m_scene.ground != scene.ground || soft != m_softLights) {
        m_softLights = soft;
        const bool tracingSuns = !m_standIns.empty();
        traceSuns(false);
        // One at a time: the viewer's SetLightOff() for all lights throws once a view exists
        // ("the light is global"), while this form drops the light from the viewer first.
        const auto active = m_viewer->ActiveLights();
        for (const auto& light : active) {
            m_viewer->SetLightOff(light);
        }
        for (const auto& light : m_lights) {
            m_viewer->DelLight(light);
        }
        m_lights.clear();
        if (soft) {
            Handle(Graphic3d_CLight) ambient = new Graphic3d_CLight(Graphic3d_TOLS_AMBIENT);
            ambient->SetIntensity(0.5f);
            Handle(Graphic3d_CLight) head = new Graphic3d_CLight(Graphic3d_TOLS_DIRECTIONAL);
            head->SetHeadlight(true);
            head->SetDirection(gp_Dir(0.3, -0.5, -1)); // from above the left shoulder: faces differ
            head->SetIntensity(1.9f); // a matt face gives back a third (1 / pi): with it the top has its colour
            for (const auto& light : {ambient, head}) {
                light->SetColor(Quantity_NOC_WHITE);
                m_viewer->AddLight(light);
                m_viewer->SetLightOn(light);
                m_lights.push_back(light);
            }
        } else if (scene.lights.empty()) {
            m_viewer->SetLightOn();
        } else {
            // The view scales the light it takes from the environment by the ambient light, so
            // the scene's own lights keep one: without it metals, which only reflect, turn black.
            Handle(Graphic3d_CLight) ambient = new Graphic3d_CLight(Graphic3d_TOLS_AMBIENT);
            ambient->SetColor(Quantity_NOC_WHITE);
            m_viewer->AddLight(ambient);
            m_viewer->SetLightOn(ambient);
            m_lights.push_back(ambient);
        }
        for (const auto& l : scene.lights) {
            const bool spot = l.type == "spot", sun = l.type == "directional";
            Handle(Graphic3d_CLight) light = new Graphic3d_CLight(
                sun ? Graphic3d_TOLS_DIRECTIONAL : spot ? Graphic3d_TOLS_SPOT : Graphic3d_TOLS_POSITIONAL);
            light->SetColor(Quantity_Color(l.color.redF(), l.color.greenF(), l.color.blueF(), Quantity_TOC_sRGB));
            light->SetIntensity(static_cast<float>(l.intensity));
            if (!sun) {
                light->SetPosition(point(l.position));
            }
            if (sun || spot) {
                light->SetDirection(direction(l.direction));
                light->SetCastShadows(scene.ground);
            }
            if (spot) {
                light->SetAngle(static_cast<float>(l.angle * std::numbers::pi / 180));
            }
            m_viewer->AddLight(light);
            m_viewer->SetLightOn(light);
            m_lights.push_back(light);
        }
        for (const auto& light : m_view->ActiveLights()) {
            if (light->Type() == Graphic3d_TOLS_DIRECTIONAL) {
                light->SetCastShadows(scene.ground);
            }
        }
        if (tracingSuns) {
            traceSuns(true);
        }
    }
    if (const auto* c = scene.activeCamera(); c && (scene.camera != m_scene.camera || scene.cameras != m_scene.cameras)) {
        auto cam = m_view->Camera();
        cam->SetProjectionType(c->perspective ? Graphic3d_Camera::Projection_Perspective
                                              : Graphic3d_Camera::Projection_Orthographic);
        cam->SetEyeAndCenter(point(c->eye), point(c->target));
        cam->SetUp(direction(c->up));
        cam->OrthogonalizeUp();
        cam->SetFOVy(c->fov);
        if (!c->perspective) {
            cam->SetScale(c->scale);
        }
        m_view->ZFitAll();
    }
    m_scene = scene;
    redraw();
}

void OcctViewer::updateGround() {
    if (!m_ground.IsNull()) {
        m_context->Remove(m_ground, false);
        m_ground.Nullify();
    }
    if (!m_glReady || !m_scene.ground) {
        return;
    }
    const auto bounds = m_view->View()->MinMaxValues();
    if (bounds.IsVoid() || bounds.IsOpen()) {
        return;
    }
    double x, y, z, x1, y1, z1;
    bounds.Get(x, y, z, x1, y1, z1);
    // Finite, so the view's depth range takes it in: an infinite ground is clipped to the
    // model's depth and disappears. Large enough to catch the shadows.
    const double radius = std::max({x1 - x, y1 - y, z1 - z, 1.}) * 1.5;
    const gp_Pln floor(gp_Pnt((x+x1)/2, y - radius * 1e-5, (z+z1)/2), gp::DY()); // Y is up
    m_ground = new AIS_Shape(BRepBuilderAPI_MakeFace(floor, -radius, radius, -radius, radius).Face());
    // A matt floor; the default material is a metal, which mirrors the scene in the trace.
    const Quantity_Color floorColor(m_scene.environment == "dark" ? Quantity_NOC_GRAY20 : Quantity_NOC_GRAY75);
    Graphic3d_PBRMaterial pbr;
    pbr.SetColor(floorColor);
    pbr.SetMetallic(0.f);
    pbr.SetRoughness(0.85f);
    Graphic3d_MaterialAspect material(Graphic3d_NameOfMaterial_UserDefined);
    material.SetColor(floorColor);
    material.SetPBRMaterial(pbr);
    material.SetBSDF(Graphic3d_BSDF::CreateMetallicRoughness(pbr));
    m_ground->SetMaterial(material);
    m_ground->SetColor(floorColor);
    m_context->Display(m_ground, AIS_Shaded, -1, false);
}

// The path tracer takes no light from directional lights: while it runs, a point light far
// away against each one's direction stands in for it. The view keeps the directional ones
// otherwise, as only they cast its shadows.
void OcctViewer::traceSuns(bool on) {
    if (!on) {
        for (const auto& light : m_standIns) {
            m_viewer->SetLightOff(light);
            m_viewer->DelLight(light);
        }
        m_standIns.clear();
        for (const auto& light : m_suns) {
            m_viewer->SetLightOn(light);
        }
        m_suns.clear();
        return;
    }
    if (!m_standIns.empty() || !m_suns.empty()) {
        return;
    }
    gp_Pnt centre;
    double size = 1000;
    if (const auto bounds = m_view->View()->MinMaxValues(); !bounds.IsVoid() && !bounds.IsOpen()) {
        double x, y, z, x1, y1, z1;
        bounds.Get(x, y, z, x1, y1, z1);
        centre = gp_Pnt((x + x1) / 2, (y + y1) / 2, (z + z1) / 2);
        size = std::max({x1 - x, y1 - y, z1 - z, 1.});
    }
    const auto active = m_viewer->ActiveLights();
    for (const auto& light : active) {
        if (light->Type() != Graphic3d_TOLS_DIRECTIONAL) {
            continue;
        }
        const gp_Dir d = light->IsHeadlight() ? m_view->Camera()->Direction() : light->Direction();
        Handle(Graphic3d_CLight) standIn = new Graphic3d_CLight(Graphic3d_TOLS_POSITIONAL);
        standIn->SetColor(light->Color());
        standIn->SetIntensity(light->Intensity());
        standIn->SetPosition(centre.Translated(gp_Vec(d) * (-100 * size)));
        m_viewer->SetLightOff(light);
        m_suns.push_back(light);
        m_viewer->AddLight(standIn);
        m_viewer->SetLightOn(standIn);
        m_standIns.push_back(standIn);
    }
}

QString OcctViewer::startTracing(int samples) {
    if (const auto why = doc::validate(doc::ImageSettings{1, 1, samples}); !why.isEmpty()) {
        return why;
    }
    if (!m_glReady || !m_viewer->Driver()->InquireLimit(Graphic3d_TypeOfLimit_HasRayTracing)) {
        return tr("Path tracing needs an open 3D view and a graphics driver that supports ray tracing.");
    }
    stopTracing();
    m_beforeTrace = m_view->RenderingParams();
    m_view->TriedronErase();
    tracing(m_view->ChangeRenderingParams(), samples);
    traceSuns(true);
    m_samples = samples;
    m_frame = 0;
    redraw();
    return {};
}

void OcctViewer::stopTracing() {
    if (m_beforeTrace) {
        traceSuns(false);
        m_view->ChangeRenderingParams() = *m_beforeTrace;
        m_view->TriedronDisplay(Aspect_TOTP_LEFT_LOWER, Quantity_NOC_GRAY40, 0.09, V3d_ZBUFFER);
        m_beforeTrace.reset();
        m_samples = 0;
        redraw();
    }
}

// Keep one framebuffer and camera for the whole accumulation. Recreating either
// between samples would restart the path tracer.
QString OcctViewer::renderImage(const QString& path, const doc::ImageSettings& settings) {
    if (const auto why = doc::validate(settings); !why.isEmpty()) {
        return why;
    }
    if (!m_glReady || !m_viewer->Driver()->InquireLimit(Graphic3d_TypeOfLimit_HasRayTracing)) {
        return tr("Open a 3D view on a graphics driver with ray tracing to render an image.");
    }
    const int w = settings.width, h = settings.height;
    makeCurrent();
    const auto release = qScopeGuard([&] { doneCurrent(); });
    try {
        const auto view = m_view->View();
        const auto previous = view->FBO();
        auto target = view->FBOCreate(w, h);
        if (target.IsNull()) {
            return tr("The image is too large for the graphics driver. Try a smaller size.");
        }
        const auto before = m_view->RenderingParams();
        const Handle(Graphic3d_Camera) camera = new Graphic3d_Camera(m_view->Camera());
        const auto restore = qScopeGuard([&] {
            view->SetFBO(previous);
            view->FBORelease(target);
            m_view->Camera()->Copy(camera);
            m_view->ChangeRenderingParams() = before;
            if (!m_beforeTrace) {
                traceSuns(false);
                m_view->TriedronDisplay(Aspect_TOTP_LEFT_LOWER, Quantity_NOC_GRAY40, 0.09, V3d_ZBUFFER);
            }
            redraw();
        });
        m_view->TriedronErase();
        const gp_XYZ window = m_view->Camera()->ViewDimensions();
        m_view->Camera()->SetAspect(double(w) / h);
        if (settings.fit == doc::ImageFit::Model) {
            fitView();
        } else if (settings.fit == doc::ImageFit::View) { // all that the window shows, in an image of another shape too
            const gp_XYZ image = m_view->Camera()->ViewDimensions();
            if (const double wider = std::max(window.X() / image.X(), window.Y() / image.Y()); wider > 1.0) {
                m_view->Camera()->SetScale(m_view->Camera()->Scale() * wider);
            }
        }
        Image_PixMap depth, pixels;
        if (settings.transparent) {
            // The background mask: depth from a plain rasterised frame of the same size.
            auto& raster = m_view->ChangeRenderingParams();
            raster.Method = Graphic3d_RM_RASTERIZATION;
            raster.NbMsaaSamples = 0;
            // Overlay layers clear the depth before they draw, which would leave none of the
            // model's: keep it for this frame.
            NCollection_Sequence<int> layers;
            m_viewer->GetAllZLayers(layers);
            std::vector<std::pair<int, Graphic3d_ZLayerSettings>> cleared;
            for (const int layer : layers) {
                auto layerSettings = m_viewer->ZLayerSettings(layer);
                if (layerSettings.ToClearDepth()) {
                    cleared.emplace_back(layer, layerSettings);
                    layerSettings.SetClearDepth(false);
                    m_viewer->SetZLayerSettings(layer, layerSettings);
                }
            }
            const auto restoreLayers = qScopeGuard([&] {
                for (const auto& [layer, layerSettings] : cleared) {
                    m_viewer->SetZLayerSettings(layer, layerSettings);
                }
            });
            V3d_ImageDumpOptions dump;
            dump.Width = w;
            dump.Height = h;
            dump.BufferType = Graphic3d_BT_Depth;
            if (!depth.InitZero(Image_Format_GrayF, w, h) || !m_view->ToPixMap(depth, dump)) {
                return tr("The graphics driver could not read the background mask.");
            }
        }
        view->SetFBO(target);
        m_view->Camera()->SetAspect(double(w) / h);
        auto& params = m_view->ChangeRenderingParams();
        tracing(params, settings.samples);
        traceSuns(true);
        for (int i = 0; i < settings.samples; ++i) {
            m_view->Redraw();
            emit renderProgress(i + 1, settings.samples);
        }
        if (!pixels.InitZero(Image_Format_RGBA, w, h) || !view->BufferDump(pixels, Graphic3d_BT_RGBA)) {
            return tr("The graphics driver could not read the rendered image.");
        }
        QImage result(w, h, QImage::Format_RGBA8888);
        if (result.isNull()) {
            return tr("There is not enough memory for this image. Try a smaller size.");
        }
        for (int y = 0; y < h; ++y) {
            auto* row = result.scanLine(y);
            std::copy_n(pixels.Row(y), 4 * w, row);
            for (int x = 0; x < w; ++x) {
                row[4 * x + 3] = settings.transparent && depth.Value<float>(y, x) >= 1.f ? 0 : 255;
            }
        }
        QSaveFile out(path);
        if (!out.open(QIODevice::WriteOnly) || !result.save(&out, "PNG") || !out.commit()) {
            return tr("Cannot save the PNG. %1").arg(out.errorString());
        }
    } catch (const Standard_Failure& e) {
        return tr("Rendering failed. %1").arg(QString::fromUtf8(e.what()));
    }
    return {};
}

} // namespace bl::render
