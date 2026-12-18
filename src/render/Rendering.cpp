#include "render/OcctViewer.h"

#include <AIS_Shape.hxx>
#include <BRepBuilderAPI_MakeFace.hxx>
#include <Graphic3d_CLight.hxx>
#include <Graphic3d_CView.hxx>
#include <Graphic3d_CubeMapSeparate.hxx>
#include <Graphic3d_GraphicDriver.hxx>
#include <Image_PixMap.hxx>

#include <QImage>
#include <QSaveFile>
#include <QScopeGuard>

#include <algorithm>
#include <cmath>
#include <numbers>

namespace bl::render {
namespace {

gp_Pnt point(const doc::Triple& a) { return {a[0], a[1], a[2]}; }
gp_Dir direction(const doc::Triple& a) { return {a[0], a[1], a[2]}; }
doc::Triple triple(const gp_XYZ& v) { return {v.X(), v.Y(), v.Z()}; }

// A sky and two softboxes in linear light. Generate all six sides from
// directions so the luminance agrees along the joins.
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
                const auto& d = dirs[side];
                const double h = (d.Z() + 1) * 0.5;
                const double key = std::pow(std::max(0., d.Dot(gp_Dir(1, -2, 3))), sky ? 350 : 25);
                const double rim = std::pow(std::max(0., d.Dot(gp_Dir(-3, 1, 1))), 50);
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
            m_view->SetBackgroundCubeMap(environment(scene.environment), true, false);
            m_view->SetImageBasedLighting(true);
        }
    }
    if (m_scene.lights != scene.lights || m_scene.ground != scene.ground) {
        m_viewer->SetLightOff();
        for (const auto& light : m_lights) {
            m_viewer->DelLight(light);
        }
        m_lights.clear();
        if (scene.lights.empty()) {
            m_viewer->SetLightOn();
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
    const double radius = std::max({x1 - x, y1 - y, z1 - z, 1.}) * 4;
    const gp_Pln floor(gp_Pnt((x+x1)/2, (y+y1)/2, z - radius * 1e-5), gp::DZ());
    m_ground = new AIS_Shape(BRepBuilderAPI_MakeFace(floor, -radius, radius, -radius, radius).Face());
    m_ground->SetColor(m_scene.environment == "dark" ? Quantity_NOC_GRAY20 : Quantity_NOC_GRAY75);
    m_ground->SetInfiniteState(true);
    m_context->Display(m_ground, AIS_Shaded, -1, false);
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
    m_samples = samples;
    m_frame = 0;
    redraw();
    return {};
}

void OcctViewer::stopTracing() {
    if (m_beforeTrace) {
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
        const double aspect = m_view->Camera()->Aspect();
        const auto restore = qScopeGuard([&] {
            view->SetFBO(previous);
            view->FBORelease(target);
            m_view->Camera()->SetAspect(aspect);
            m_view->ChangeRenderingParams() = before;
            if (!m_beforeTrace) {
                m_view->TriedronDisplay(Aspect_TOTP_LEFT_LOWER, Quantity_NOC_GRAY40, 0.09, V3d_ZBUFFER);
            }
            redraw();
        });
        view->SetFBO(target);
        m_view->TriedronErase();
        m_view->Camera()->SetAspect(double(w) / h);
        auto& params = m_view->ChangeRenderingParams();
        Image_PixMap depth, pixels;
        if (settings.transparent) {
            params.Method = Graphic3d_RM_RASTERIZATION;
            params.NbMsaaSamples = 0;
            m_view->Redraw();
            if (!depth.InitZero(Image_Format_GrayF, w, h) || !view->BufferDump(depth, Graphic3d_BT_Depth)) {
                return tr("The graphics driver could not read the background mask.");
            }
        }
        tracing(params, settings.samples);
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
