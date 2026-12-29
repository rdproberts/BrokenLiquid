#ifdef __APPLE__
// Qt includes Apple's gl3.h, which declares functions the library's own header declares too, two of them
// with other types. Nothing here needs it: the library's goes first, and gl3.h is taken as included.
#include <OpenGl_GlFunctions.hxx>
#define __gl3_h_
#define GL_DO_NOT_WARN_IF_MULTI_GL_VERSION_HEADERS_INCLUDED
#endif

#include "render/OcctViewer.h"

#include <AIS_RubberBand.hxx>
#include <AIS_Shape.hxx>
#include <BRepMesh_IncrementalMesh.hxx>
#include <Graphic3d_MaterialAspect.hxx>
#include <Graphic3d_Texture2D.hxx>
#include <Graphic3d_TextureParams.hxx>
#include <Image_PixMap.hxx>
#include <Aspect_DisplayConnection.hxx>
#include <Aspect_NeutralWindow.hxx>
#include <Graphic3d_Camera.hxx>
#include <NCollection_IndexedDataMap.hxx>
#include <NCollection_List.hxx>
#include <OpenGl_Context.hxx>
#include <OpenGl_FrameBuffer.hxx>
#include <OpenGl_GraphicDriver.hxx>
#include <OpenGl_View.hxx>
#include <OpenGl_Window.hxx>
#include <Prs3d_Drawer.hxx>
#include <Prs3d_LineAspect.hxx>
#include <Prs3d_ShadingAspect.hxx>
#include <Quantity_Color.hxx>
#include <SelectMgr_Selection.hxx>
#include <SelectMgr_SensitiveEntity.hxx>
#include <Standard_Failure.hxx>
#include <gp_Trsf.hxx>
#include <StdSelect_BRepOwner.hxx>

#include <spdlog/spdlog.h>

#include <QApplication>
#include <QMouseEvent>
#include <QNativeGestureEvent>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QSurfaceFormat>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <numbers>
#include <utility>

#include "kernel/Mesher.h"
#include "render/NativeWindow.h"

namespace bl::render {
namespace {

// Wraps the FBO that QOpenGLWidget renders into. Qt's FBO uses GL_RGBA8 (not sRGB), so OCCT must
// apply gamma correction itself. Same technique as OCCT's samples/qt/OcctQtViewer.
class QtFrameBuffer : public OpenGl_FrameBuffer {
    DEFINE_STANDARD_RTTI_INLINE(QtFrameBuffer, OpenGl_FrameBuffer)
public:
    void BindBuffer(const Handle(OpenGl_Context)& ctx) override {
        OpenGl_FrameBuffer::BindBuffer(ctx);
        ctx->SetFrameBufferSRGB(true, false);
    }
    void BindDrawBuffer(const Handle(OpenGl_Context)& ctx) override {
        OpenGl_FrameBuffer::BindDrawBuffer(ctx);
        ctx->SetFrameBufferSRGB(true, false);
    }
    void BindReadBuffer(const Handle(OpenGl_Context)& ctx) override { OpenGl_FrameBuffer::BindReadBuffer(ctx); }
};

// The hatch of cut faces: lines at 45 degrees over the part's own colour, a little darker so that the cut
// stands out from faces of the same colour. (The library's hatch styles leave holes between the dots.)
Handle(Graphic3d_Texture2D) hatchTexture() {
    constexpr int kSize = 128; // one line for each repeat of the picture
    Handle(Image_PixMap) image = new Image_PixMap();
    image->InitTrash(Image_Format_RGB, kSize, kSize);
    for (int y = 0; y < kSize; ++y) {
        for (int x = 0; x < kSize; ++x) {
            const double along = static_cast<double>((x + y) % kSize) / kSize; // across the line, 0 to 1
            const double line = std::clamp((0.09 - std::abs(along - 0.5)) * 40.0, 0.0, 1.0);
            const float tone = static_cast<float>(0.86 - 0.5 * line);
            image->SetPixelColor(x, y, Quantity_ColorRGBA(tone, tone, tone, 1.0f));
        }
    }
    Handle(Graphic3d_Texture2D) texture = new Graphic3d_Texture2D(image);
    texture->EnableRepeat();
    texture->EnableModulate();
    texture->SetMipmapsGeneration(true);
    texture->GetParams()->SetFilter(Graphic3d_TOTF_TRILINEAR);
    texture->GetParams()->SetAnisoFilter(Graphic3d_LOTA_MIDDLE);
    return texture;
}

Handle(OpenGl_Context) glContextOf(const Handle(V3d_View)& view) {
    Handle(OpenGl_View) glView = Handle(OpenGl_View)::DownCast(view->View());
    return glView->GlWindow()->GetGlContext();
}

Aspect_Drawable currentNativeWindow(QWidget* widget) {
#ifdef _WIN32
    // QOpenGLWidget renders through the top-level window; use the one the current WGL context belongs to.
    Q_UNUSED(widget);
    return reinterpret_cast<Aspect_Drawable>(currentGlWindow());
#else
    return static_cast<Aspect_Drawable>(widget->winId());
#endif
}

// The OpenGL context Qt has made current, as the viewer takes it; null when there is none it can use.
Aspect_RenderingContext currentRenderingContext() {
#if defined(_WIN32) || defined(__APPLE__)
    Handle(OpenGl_Context) wrapped = new OpenGl_Context();
    return wrapped->Init(true) ? wrapped->RenderingContext() : nullptr;
#else
    // Not through OpenGl_Context::Init: it asks X11 about the surface that is current as if that were a window.
    // Qt's is none at this point, and the answer is then read from memory nobody wrote: a crash, or not.
    const QOpenGLContext* const context = QOpenGLContext::currentContext();
    const auto* const glx = context ? context->nativeInterface<QNativeInterface::QGLXContext>() : nullptr;
    return glx ? reinterpret_cast<Aspect_RenderingContext>(glx->nativeContext()) : nullptr;
#endif
}

// macOS has OpenGL up to 4.1, and past 2.1 the core profile only, without wide lines: there the patched
// library draws them as strips (cmake/ports/opencascade). BL_GL_CORE=1 is for trying that elsewhere.
bool usesCoreProfile() {
#ifdef __APPLE__
    return true;
#else
    return qEnvironmentVariableIntValue("BL_GL_CORE") != 0;
#endif
}

Aspect_VKeyMouse toVKeys(Qt::MouseButtons buttons) {
    Aspect_VKeyMouse keys = Aspect_VKeyMouse_NONE;
    if (buttons & Qt::LeftButton) {
        keys |= Aspect_VKeyMouse_LeftButton;
    }
    if (buttons & Qt::MiddleButton) {
        keys |= Aspect_VKeyMouse_MiddleButton;
    }
    if (buttons & Qt::RightButton) {
        keys |= Aspect_VKeyMouse_RightButton;
    }
    return keys;
}

Aspect_VKeyFlags toVFlags(Qt::KeyboardModifiers mods) {
    Aspect_VKeyFlags flags = Aspect_VKeyFlags_NONE;
    if (mods & Qt::ShiftModifier) {
        flags |= Aspect_VKeyFlags_SHIFT;
    }
    if (mods & Qt::ControlModifier) {
        flags |= Aspect_VKeyFlags_CTRL;
    }
    if (mods & Qt::AltModifier) {
        flags |= Aspect_VKeyFlags_ALT;
    }
    return flags;
}

Quantity_Color toOcct(const QColor& c) {
    return Quantity_Color(c.redF(), c.greenF(), c.blueF(), Quantity_TOC_sRGB);
}

Quantity_Color hex(const char* rgb) { return toOcct(QColor(QString::fromLatin1(rgb))); }

} // namespace

OcctViewer::OcctViewer(QWidget* parent) : QOpenGLWidget(parent) {
    Handle(Aspect_DisplayConnection) display = new Aspect_DisplayConnection();
    Handle(OpenGl_GraphicDriver) driver = new OpenGl_GraphicDriver(display, false);
    driver->ChangeOptions().buffersNoSwap = true;      // Qt swaps buffers
    driver->ChangeOptions().buffersOpaqueAlpha = true; // don't write alpha into Qt's FBO
    driver->ChangeOptions().useSystemBuffer = false;   // always render offscreen

    m_viewer = new V3d_Viewer(driver);
    m_viewer->SetDefaultLights();
    m_viewer->SetLightOn();

    m_context = new AIS_InteractiveContext(m_viewer);
    // Shapes are triangulated for display by the meshing the presentations ask for; by default it
    // meshes one face after another. In parallel, a fillet preview's faces on a large body show in
    // about 15 ms instead of 80.
    BRepMesh_IncrementalMesh::SetParallelDefault(true);
    kernel::triangulateForDisplay();
    m_view = m_viewer->CreateView();
    m_view->SetImmediateUpdate(false);
    m_view->ChangeRenderingParams().NbMsaaSamples = 4;
    m_view->ChangeRenderingParams().IsAntialiasingEnabled = true;

    configureLook();
    configureNavigation();

    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);
    setUpdateBehavior(QOpenGLWidget::NoPartialUpdate);
    setMinimumSize(200, 200);

    QSurfaceFormat format;
    format.setDepthBufferSize(24);
    format.setStencilBufferSize(8);
    if (usesCoreProfile()) {
        format.setVersion(4, 1);
        format.setProfile(QSurfaceFormat::CoreProfile);
    } else {
        // Compatibility, not core: core profiles reject line widths above 1 px, and sketch geometry
        // and highlighted edges need thicker lines.
        format.setVersion(4, 5);
        format.setProfile(QSurfaceFormat::CompatibilityProfile);
    }
    setFormat(format);
}

OcctViewer::~OcctViewer() {
    // Release OCCT GL resources while Qt's context is current.
    makeCurrent();
    Handle(Aspect_DisplayConnection) display = m_viewer->Driver()->GetDisplayConnection();
    m_context->RemoveAll(false);
    m_context.Nullify();
    m_view->Remove();
    m_view.Nullify();
    m_viewer.Nullify();
    doneCurrent();
    display.Nullify();
}

void OcctViewer::configureLook() {
    // Background: light grey-blue gradient (familiar CAD look); themes override via setBackgroundGradient.
    m_view->SetBgGradientColors(hex("#F4F7FA"), hex("#B9C6D3"), Aspect_GradientFillMethod_Vertical, false);
    m_view->SetShadingModel(Graphic3d_TypeOfShadingModel_Phong);
    m_view->TriedronDisplay(Aspect_TOTP_LEFT_LOWER, Quantity_NOC_GRAY40, 0.09, V3d_ZBUFFER);

    const Handle(Prs3d_Drawer)& drawer = m_context->DefaultDrawer();
    drawer->SetFaceBoundaryDraw(true);
    drawer->SetFaceBoundaryAspect(new Prs3d_LineAspect(hex("#1A1F26"), Aspect_TOL_SOLID, 1.0));
    drawer->SetDeviationAngle(0.2); // ~11 degrees: smoother curved faces than the default
    drawer->ShadingAspect()->SetColor(hex("#B8C2CE"));
    drawer->ShadingAspect()->SetMaterial(Graphic3d_NameOfMaterial_Plastified);
    drawer->SetTypeOfHLR(Prs3d_TOH_PolyAlgo);
    setLineColors(false);

    // Hover = accent cyan, selection = deep blue.
    const Quantity_Color hover = hex("#22C3E6");
    const Quantity_Color selected = hex("#1E6FD9");
    m_context->HighlightStyle(Prs3d_TypeOfHighlight_Dynamic)->SetColor(hover);
    m_context->HighlightStyle(Prs3d_TypeOfHighlight_LocalDynamic)->SetColor(hover);
    m_context->HighlightStyle(Prs3d_TypeOfHighlight_Selected)->SetColor(selected);
    m_context->HighlightStyle(Prs3d_TypeOfHighlight_LocalSelected)->SetColor(selected);
    // Draw selected faces in the Top layer (depth inherited) so they win over the coincident
    // shaded face instead of z-fighting with it; hidden faces stay hidden.
    m_context->HighlightStyle(Prs3d_TypeOfHighlight_Selected)->SetZLayer(Graphic3d_ZLayerId_Top);
    m_context->HighlightStyle(Prs3d_TypeOfHighlight_LocalSelected)->SetZLayer(Graphic3d_ZLayerId_Top);
    // Picked faces highlight filled, not just their outline (display mode 1 = shaded).
    m_context->HighlightStyle(Prs3d_TypeOfHighlight_LocalSelected)->SetDisplayMode(AIS_Shaded);
    m_context->HighlightStyle(Prs3d_TypeOfHighlight_LocalDynamic)->SetDisplayMode(AIS_Shaded);
    m_context->SetPixelTolerance(4);
}

void OcctViewer::setLineColors(bool onDark) {
    // Edges without a shaded face behind them (Wireframe and the hidden line styles) have to stand out
    // from the background.
    const Quantity_Color seen = hex(onDark ? "#DCE3EA" : "#1A1F26");
    const Quantity_Color hidden = hex(onDark ? "#8C9AAA" : "#6B7787");
    const Handle(Prs3d_Drawer)& drawer = m_context->DefaultDrawer();
    drawer->SetWireAspect(new Prs3d_LineAspect(seen, Aspect_TOL_SOLID, 1.0));
    drawer->SetLineAspect(new Prs3d_LineAspect(seen, Aspect_TOL_SOLID, 1.0));
    drawer->SetSeenLineAspect(new Prs3d_LineAspect(seen, Aspect_TOL_SOLID, 1.0));
    drawer->SetFreeBoundaryAspect(new Prs3d_LineAspect(seen, Aspect_TOL_SOLID, 1.0));
    drawer->SetUnFreeBoundaryAspect(new Prs3d_LineAspect(seen, Aspect_TOL_SOLID, 1.0));
    drawer->SetHiddenLineAspect(new Prs3d_LineAspect(hidden, Aspect_TOL_DASH, 1.0));
}

void OcctViewer::configureNavigation() {
    // Buttons and modifier flags are separate enums in OCCT; the gesture map key is their bit union.
    auto key = [](unsigned int button, unsigned int flags = Aspect_VKeyFlags_NONE) { return button | flags; };
    auto& gestures = ChangeMouseGestureMap();
    gestures.Clear();
    for (const NavigationBinding& b : bindingsOf(m_scheme)) {
        gestures.Bind(key(toVKeys(b.button), toVFlags(b.modifiers)), b.gesture == ViewGesture::Turn   ? AIS_MouseGesture_RotateOrbit
                                                                     : b.gesture == ViewGesture::Move ? AIS_MouseGesture_Pan
                                                                                                      : AIS_MouseGesture_Zoom);
    }
    gestures.Bind(key(Aspect_VKeyMouse_LeftButton), AIS_MouseGesture_SelectRectangle);
    gestures.Bind(key(Aspect_VKeyMouse_LeftButton, Aspect_VKeyFlags_CTRL), AIS_MouseGesture_SelectRectangle);

    SetRotationMode(AIS_RotationMode_BndBoxActive);
    SetNavigationMode(AIS_NavigationMode_Orbit);
}

NCollection_Vec2<int> OcctViewer::toPixels(const QPointF& logical) const {
    const qreal ratio = devicePixelRatioF();
    return NCollection_Vec2<int>(static_cast<int>(logical.x() * ratio), static_cast<int>(logical.y() * ratio));
}

void OcctViewer::initializeGL() {
    const qreal ratio = devicePixelRatioF();
    const NCollection_Vec2<int> size(static_cast<int>(width() * ratio), static_cast<int>(height() * ratio));
    const Aspect_Drawable native = currentNativeWindow(this);

    const Aspect_RenderingContext rendering = currentRenderingContext();
    if (!rendering) {
        m_glInfo = QStringLiteral("OpenGL context could not be wrapped by the geometry kernel.");
        spdlog::error("no OpenGL context the viewer can use");
        emit glFailed(m_glInfo);
        return;
    }

    Handle(Aspect_NeutralWindow) window = Handle(Aspect_NeutralWindow)::DownCast(m_view->Window());
    const bool firstTime = window.IsNull();
    if (firstTime) {
        window = new Aspect_NeutralWindow();
        window->SetVirtual(true);
    }
    window->SetNativeHandle(native);
    window->SetSize(size.x(), size.y());
#ifdef __APPLE__
    // Lines and texts as thick and large as elsewhere on a screen with two pixels to the point.
    m_view->ChangeRenderingParams().Resolution = static_cast<unsigned int>(std::lround(Graphic3d_RenderingParams::THE_DEFAULT_RESOLUTION * ratio));
#endif
    m_view->SetWindow(window, rendering);

    NCollection_IndexedDataMap<TCollection_AsciiString, TCollection_AsciiString> info;
    m_view->DiagnosticInformation(info, Graphic3d_DiagnosticInfo_Basic);
    QStringList lines;
    for (NCollection_IndexedDataMap<TCollection_AsciiString, TCollection_AsciiString>::Iterator it(info); it.More(); it.Next()) {
        lines << QStringLiteral("%1: %2").arg(QString::fromUtf8(it.Key().ToCString()),
                                               QString::fromUtf8(it.Value().ToCString()));
    }
    m_glInfo = lines.join(QLatin1Char('\n'));
    if (firstTime) {
        spdlog::info("OpenGL initialised:\n{}", m_glInfo.toStdString());
    }
    m_glReady = true;
    emit glReady(m_glInfo);
}

void OcctViewer::paintGL() {
    if (!m_glReady || m_view->Window().IsNull()) {
        return;
    }
    const Aspect_Drawable native = currentNativeWindow(this);
    if (m_view->Window()->NativeHandle() != native) {
        // Qt recreated the window (e.g. moved to another screen) - rebind.
        initializeGL();
        return;
    }

    Handle(OpenGl_Context) glCtx = glContextOf(m_view);
    Handle(OpenGl_FrameBuffer) fbo = glCtx->DefaultFrameBuffer();
    if (fbo.IsNull()) {
        fbo = new QtFrameBuffer();
        glCtx->SetDefaultFrameBuffer(fbo);
    }
    if (!fbo->InitWrapper(glCtx)) {
        spdlog::error("default FBO wrapper creation failed");
        emit glFailed(QStringLiteral("Could not attach the 3D view to the window's frame buffer."));
        m_glReady = false;
        return;
    }

    NCollection_Vec2<int> oldSize;
    const NCollection_Vec2<int> newSize = fbo->GetVPSize();
    Handle(Aspect_NeutralWindow) window = Handle(Aspect_NeutralWindow)::DownCast(m_view->Window());
    window->Size(oldSize.x(), oldSize.y());
    if (newSize != oldSize) {
        window->SetSize(newSize.x(), newSize.y());
        m_view->MustBeResized();
        m_view->Invalidate();
    }

    spaceHatch();
    try {
        m_view->InvalidateImmediate();
        FlushViewEvents(m_context, m_view, true);
        if (m_frame < m_samples) {
            emit renderProgress(++m_frame, m_samples);
            if (m_frame < m_samples) {
                redraw();
            }
        }
    } catch (const Standard_Failure& f) {
        spdlog::error("render error: {}", f.what());
    }

    // Pixel-sized overlay graphics (arrows, glyph offsets) follow zoom and orientation changes.
    const double scale = m_view->Camera()->Scale();
    const gp_Dir direction = m_view->Camera()->Direction();
    if (m_input && (std::abs(scale - m_lastScale) > 1e-9 * std::max(1.0, scale) || !direction.IsEqual(m_lastDirection, 1e-9))) {
        QMetaObject::invokeMethod(this, [this] {
            if (m_input) {
                m_input->viewChanged();
            }
        }, Qt::QueuedConnection);
    }
    m_lastScale = scale;
    m_lastDirection = direction;

    if (!m_firstFrameSent) {
        m_firstFrameSent = true;
        emit firstFrame();
    }
}

void OcctViewer::updateView() { update(); }

std::vector<double> OcctViewer::timeFrames(int frames, double degrees) {
    std::vector<double> seconds;
    if (!m_glReady || m_view->Window().IsNull()) {
        return seconds;
    }
    makeCurrent();
    QOpenGLFunctions* gl = QOpenGLContext::currentContext()->functions();
    gl->glFinish();
    for (int i = 0; i < frames; ++i) {
        const auto start = std::chrono::steady_clock::now();
        if (degrees != 0.0) {
            const Handle(Graphic3d_Camera)& camera = m_view->Camera();
            gp_Trsf turn;
            turn.SetRotation(gp_Ax1(camera->Center(), camera->Up()), degrees * std::numbers::pi / 180.0);
            camera->Transform(turn);
        }
        m_view->Invalidate();
        paintGL();
        gl->glFinish();
        seconds.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count());
    }
    doneCurrent();
    update(); // and show the last one
    return seconds;
}

void OcctViewer::redraw() {
    // Programmatic changes (display, highlight, clipping) need a full redraw; input handling
    // only needs the immediate layer, which updateView() covers.
    m_view->Invalidate();
    update();
}

void OcctViewer::handleViewRedraw(const Handle(AIS_InteractiveContext)& ctx, const Handle(V3d_View)& view) {
    AIS_ViewController::handleViewRedraw(ctx, view);
    if (myToAskNextFrame) {
        updateView(); // animation in progress (e.g. smooth zoom)
    }
}

void OcctViewer::OnSelectionChanged(const Handle(AIS_InteractiveContext)& ctx, const Handle(V3d_View)&) {
    emit selectionChanged(ctx->NbSelected());
}

gp_Pnt OcctViewer::GravityPoint(const Handle(AIS_InteractiveContext)& ctx, const Handle(V3d_View)& view) {
    return m_turnAbout ? *m_turnAbout : AIS_ViewController::GravityPoint(ctx, view);
}

void OcctViewer::handleSelectionPoly(const Handle(AIS_InteractiveContext)& ctx, const Handle(V3d_View)& view) {
    auto& points = myGL.Selection.Points;
    if (myGL.Selection.Tool == AIS_ViewSelectionTool_RubberBand && points.Length() >= 2) {
        // The base class takes what the rectangle crosses when it was drawn upwards. Here the direction
        // that counts is left or right, so the rectangle is handed over with its corners swapped.
        const bool crossing = points.Last().x() < points.First().x();
        if (crossing != (points.First().y() > points.Last().y())) {
            std::swap(points.ChangeFirst().y(), points.ChangeLast().y());
        }
        const Quantity_Color color = crossing ? Quantity_Color(0.15, 0.62, 0.35, Quantity_TOC_sRGB) : Quantity_Color(0.13, 0.45, 0.85, Quantity_TOC_sRGB);
        myRubberBand->SetLineColor(color);
        myRubberBand->SetFilling(color, 0.85);
        myRubberBand->SetLineType(crossing ? Aspect_TOL_DASH : Aspect_TOL_SOLID);
    }
    AIS_ViewController::handleSelectionPoly(ctx, view);
}

// --- Input ---------------------------------------------------------------------------------------

void OcctViewer::setNavigation(NavigationScheme scheme) {
    m_scheme = scheme;
    m_heldRight.reset();
    if (!m_zoomAreaArmed) {
        configureNavigation();
    }
}

Qt::MouseButtons OcctViewer::viewButtons(Qt::MouseButtons held) const {
    if (m_navigating) {
        return held & m_navigationButton;
    }
    if (m_heldRight || (m_input && m_input->ownsButtons())) {
        return Qt::NoButton;
    }
    return held;
}

void OcctViewer::startNavigation(Qt::MouseButton button, ViewGesture gesture, const QPointF& at, Qt::KeyboardModifiers modifiers) {
    m_navigating = true;
    m_navigationButton = button;
    m_navigationGesture = gesture;
    m_navigationPress = at;
    m_menuPress.reset();
    pushViewState(); // a turn, move or zoom starts: remember where we were
    if (UpdateMouseButtons(toPixels(at), toVKeys(button), toVFlags(modifiers), false)) {
        updateView();
    }
}

void OcctViewer::mousePressEvent(QMouseEvent* event) {
    QOpenGLWidget::mousePressEvent(event);
    const ViewGesture gesture =
        m_navigating || m_heldRight ? ViewGesture::None : gestureFor(m_scheme, event->button(), event->modifiers());
    if (gesture != ViewGesture::None && event->button() == Qt::RightButton) {
        // It turns or zooms once it moves; if it does not, it is a right click as ever.
        m_heldRight = HeldPress{event->position(), event->globalPosition(), event->modifiers(), gesture};
        return;
    }
    if (gesture != ViewGesture::None) {
        startNavigation(event->button(), gesture, event->position(), event->modifiers());
        return;
    }
    if (m_input && !m_navigating && event->button() != Qt::MiddleButton) {
        setFocus(Qt::MouseFocusReason);
        if (m_input->mousePress(event)) {
            return;
        }
    }
    m_menuPress.reset();
    if (event->button() == Qt::RightButton && event->buttons() == Qt::RightButton) {
        m_menuPress = event->position();
    }
    if (UpdateMouseButtons(toPixels(event->position()), toVKeys(viewButtons(event->buttons())), toVFlags(event->modifiers()), false)) {
        updateView();
    }
}

void OcctViewer::mouseDoubleClickEvent(QMouseEvent* event) {
    if (m_input && event->button() == Qt::LeftButton && m_input->mouseDoubleClick(event)) {
        return;
    }
    QOpenGLWidget::mouseDoubleClickEvent(event);
}

void OcctViewer::mouseReleaseEvent(QMouseEvent* event) {
    QOpenGLWidget::mouseReleaseEvent(event);
    if (m_heldRight && event->button() == Qt::RightButton) {
        // It did not move: the press the input handler or the menu would have had.
        const HeldPress held = *std::exchange(m_heldRight, std::nullopt);
        QMouseEvent press(QEvent::MouseButtonPress, held.at, held.global, Qt::RightButton, Qt::RightButton, held.modifiers);
        bool taken = false;
        if (m_input) {
            setFocus(Qt::MouseFocusReason);
            taken = m_input->mousePress(&press);
        }
        if (!taken && event->buttons() == Qt::NoButton) {
            m_menuPress = held.at;
        }
    }
    if (event->button() == Qt::RightButton && m_menuPress) {
        const QPointF moved = event->position() - *std::exchange(m_menuPress, std::nullopt);
        if (moved.manhattanLength() < QApplication::startDragDistance()) {
            // Later: the menu stays open for as long as the user likes.
            QTimer::singleShot(0, this, [this, global = event->globalPosition().toPoint(), pos = event->position()] {
                emit contextMenuRequested(global, pos);
            });
        }
    }
    if (m_input && !m_navigating && event->button() != Qt::MiddleButton && m_input->mouseRelease(event)) {
        return;
    }
    if (UpdateMouseButtons(toPixels(event->position()), toVKeys(viewButtons(event->buttons())), toVFlags(event->modifiers()), false)) {
        updateView();
    }
    if (event->button() == Qt::LeftButton && m_zoomAreaArmed) {
        m_zoomAreaArmed = false;
        configureNavigation(); // left drag selects again
        unsetCursor();
    }
    if (m_navigating && event->button() == m_navigationButton) {
        m_navigating = false;
        // A click of the button that turns (not the right one, whose click is the menu's).
        if ((event->position() - m_navigationPress).manhattanLength() < QApplication::startDragDistance() &&
            m_navigationGesture == ViewGesture::Turn && m_navigationButton != Qt::RightButton) {
            const std::optional<Pick> under = detectAt(event->position());
            const bool had = m_turnAbout.has_value();
            m_turnAbout = under ? std::optional(under->point) : std::nullopt;
            if (under || had) {
                emit turnsAbout(under.has_value());
            }
        }
        emit navigationFinished();
    }
}

void OcctViewer::mouseMoveEvent(QMouseEvent* event) {
    QOpenGLWidget::mouseMoveEvent(event);
    if (m_heldRight && (event->position() - m_heldRight->at).manhattanLength() >= QApplication::startDragDistance()) {
        const HeldPress held = *std::exchange(m_heldRight, std::nullopt);
        startNavigation(Qt::RightButton, held.gesture, held.at, held.modifiers);
    }
    if (m_input && !m_navigating && !m_heldRight && !(event->buttons() & Qt::MiddleButton)) {
        m_input->mouseMove(event);
    }
    if (UpdateMousePosition(toPixels(event->position()), toVKeys(viewButtons(event->buttons())), toVFlags(event->modifiers()), false)) {
        updateView();
    }
}

void OcctViewer::rememberBurst() {
    if (!m_wheelTimer.isValid() || m_wheelTimer.elapsed() > 700) {
        pushViewState();
    }
    m_wheelTimer.restart();
}

void OcctViewer::slide(const QPointF& by, const QPointF& at, Qt::KeyboardModifiers modifiers) {
    if (by.isNull()) {
        return;
    }
    rememberBurst();
    switch (trackpadGesture(m_scheme, modifiers)) {
    case ViewGesture::Move: {
        const NCollection_Vec2<int> pixels = toPixels(by);
        m_view->Pan(pixels.x(), -pixels.y()); // the kernel counts upwards
        redraw();
        break;
    }
    case ViewGesture::Zoom:
        // Shift turns a slide up or down into one sideways in some programs' settings: the larger counts.
        if (UpdateZoom(Aspect_ScrollDelta(toPixels(at), 0.5 * (std::abs(by.y()) >= std::abs(by.x()) ? -by.y() : by.x())))) {
            updateView();
        }
        break;
    default: turnCamera(0.4 * by.x(), -0.4 * by.y()); break; // degrees for each point the fingers move
    }
}

bool OcctViewer::event(QEvent* event) {
    if (event->type() == QEvent::NativeGesture && m_glReady) {
        const auto* gesture = static_cast<QNativeGestureEvent*>(event);
        if (gesture->gestureType() == Qt::ZoomNativeGesture) {
            rememberBurst();
            // The kernel reads a delta as "larger by so many per cent", a negative one as smaller by as much.
            const double factor = std::clamp(1.0 + gesture->value(), 0.2, 5.0);
            const double delta = factor >= 1.0 ? 100.0 * (factor - 1.0) : -100.0 * (1.0 / factor - 1.0);
            if (UpdateZoom(Aspect_ScrollDelta(toPixels(gesture->position()), delta))) {
                updateView();
            }
            return true;
        }
        if (gesture->gestureType() == Qt::SmartZoomNativeGesture) {
            fitAll();
            return true;
        }
    }
    return QOpenGLWidget::event(event);
}

void OcctViewer::wheelEvent(QWheelEvent* event) {
    QOpenGLWidget::wheelEvent(event);
#ifdef Q_OS_MACOS
    if (event->phase() != Qt::NoScrollPhase) { // fingers, not a wheel
        if (m_glReady && event->phase() != Qt::ScrollMomentum) { // the view stops where the fingers do
            const QPointF by(event->pixelDelta());
            slide(event->inverted() ? by : -by, event->position(), event->modifiers());
        }
        event->accept();
        return;
    }
#endif
    rememberBurst();
    double delta = event->angleDelta().y() / 8.0;
    if (m_reverseWheel) {
        delta = -delta;
    }
    if (UpdateZoom(Aspect_ScrollDelta(toPixels(event->position()), delta))) {
        updateView();
    }
}

void OcctViewer::leaveEvent(QEvent* event) {
    QOpenGLWidget::leaveEvent(event);
    // Drop hover highlight when the pointer leaves the viewport.
    if (!m_context.IsNull()) {
        m_context->ClearDetected(false);
        updateView();
    }
}

// --- View history ----------------------------------------------------------------------------------

void OcctViewer::pushViewState() {
    Handle(Graphic3d_Camera) saved = new Graphic3d_Camera();
    saved->Copy(m_view->Camera());
    m_viewHistory.push_back(saved);
    constexpr size_t kMaxHistory = 40;
    if (m_viewHistory.size() > kMaxHistory) {
        m_viewHistory.erase(m_viewHistory.begin());
    }
}

bool OcctViewer::previousView() {
    if (m_viewHistory.empty()) {
        return false;
    }
    m_view->Camera()->Copy(m_viewHistory.back());
    m_viewHistory.pop_back();
    m_view->Invalidate();
    updateView();
    return true;
}

void OcctViewer::armZoomArea() {
    pushViewState();
    m_zoomAreaArmed = true;
    auto& gestures = ChangeMouseGestureMap();
    gestures.UnBind(Aspect_VKeyMouse_LeftButton);
    gestures.Bind(Aspect_VKeyMouse_LeftButton, AIS_MouseGesture_ZoomWindow);
    setCursor(Qt::CrossCursor);
}

// --- Scene ---------------------------------------------------------------------------------------

void OcctViewer::applyStyle(const Handle(AIS_InteractiveObject)& object) {
    const bool shaded = m_style == DisplayStyle::ShadedWithEdges || m_style == DisplayStyle::Shaded;
    const Handle(Prs3d_Drawer)& attrs = object->Attributes();
    attrs->SetFaceBoundaryDraw(m_style == DisplayStyle::ShadedWithEdges);
    m_context->SetDisplayMode(object, shaded ? AIS_Shaded : AIS_WireFrame, false);
}

bool OcctViewer::isTemporary(const Handle(AIS_InteractiveObject)& object) const {
    return std::find(m_temporary.begin(), m_temporary.end(), object) != m_temporary.end() ||
           std::find(m_overlays.begin(), m_overlays.end(), object) != m_overlays.end();
}

void OcctViewer::activateSelection(const Handle(AIS_InteractiveObject)& object) {
    m_context->Deactivate(object);
    if (!m_pickable) {
        return;
    }
    if (!m_pickFaces && !m_pickEdges && !m_pickVertices) {
        m_context->Activate(object, 0); // whole body
        return;
    }
    if (m_pickFaces) {
        m_context->Activate(object, AIS_Shape::SelectionMode(TopAbs_FACE));
    }
    if (m_pickEdges) {
        m_context->Activate(object, AIS_Shape::SelectionMode(TopAbs_EDGE));
    }
    if (m_pickVertices) {
        m_context->Activate(object, AIS_Shape::SelectionMode(TopAbs_VERTEX));
    }
}

void OcctViewer::display(const Handle(AIS_InteractiveObject)& object, bool fit) {
    m_context->Display(object, AIS_Shaded, 0, false);
    applyStyle(object);
    m_context->Redisplay(object, false);
    activateSelection(object);

    if (fit) {
        fitView();
        m_view->Invalidate();
    }
    redraw();
}

void OcctViewer::remove(const Handle(AIS_InteractiveObject)& object) {
    m_context->Remove(object, false);
    std::erase(m_overlays, object);
    std::erase(m_uncounted, object);
    redraw();
}

void OcctViewer::removeAll() {
    m_context->RemoveAll(false);
    m_temporary.clear();
    m_overlays.clear();
    m_uncounted.clear();
    redraw();
}

void OcctViewer::fitView() {
    // Those that do not count are out of sight for the moment the box takes, unless there is nothing else.
    std::vector<Handle(Graphic3d_Structure)> aside;
    for (const Handle(AIS_InteractiveObject)& object : m_uncounted) {
        for (const Handle(PrsMgr_Presentation)& prs : object->Presentations()) {
            if (!prs.IsNull() && prs->IsVisible()) {
                prs->CStructure()->visible = 0;
                aside.push_back(prs);
            }
        }
    }
    const bool others = !m_view->View()->MinMaxValues().IsVoid();
    const auto show = [&aside] {
        for (const Handle(Graphic3d_Structure)& prs : aside) {
            prs->CStructure()->visible = 1;
        }
    };
    if (!others) {
        show();
    }
    m_view->FitAll(0.08, false);
    show();
}

void OcctViewer::fitAll() {
    pushViewState();
    fitView();
    m_view->Invalidate();
    redraw();
}

void OcctViewer::zoomBy(double factor) {
    pushViewState();
    m_view->SetZoom(factor);
    redraw();
}

void OcctViewer::turn(double rightDeg, double upDeg) {
    pushViewState();
    turnCamera(rightDeg, upDeg);
}

void OcctViewer::turnCamera(double rightDeg, double upDeg) {
    // About the middle of what is shown, so that it stays where it is on the screen.
    const gp_Pnt middle = GravityPoint(m_context, m_view);
    const Handle(Graphic3d_Camera)& camera = m_view->Camera();
    const gp_Dir up = camera->OrthogonalizedUp();
    const gp_Dir right = camera->Direction().Crossed(up);
    gp_Trsf aside, over;
    aside.SetRotation(gp_Ax1(middle, up), -rightDeg * std::numbers::pi / 180.0);
    over.SetRotation(gp_Ax1(middle, right), upDeg * std::numbers::pi / 180.0);
    camera->Transform(aside * over);
    redraw();
}

void OcctViewer::setStandardView(StandardView v) {
    // SetProj takes the direction from the target towards the eye; Y is up except for Top/Bottom.
    double x = 0, y = 0, z = 1;
    double ux = 0, uy = 1, uz = 0;
    switch (v) {
    case StandardView::Front: x = 0, y = 0, z = 1; break;
    case StandardView::Back: x = 0, y = 0, z = -1; break;
    case StandardView::Left: x = -1, y = 0, z = 0; break;
    case StandardView::Right: x = 1, y = 0, z = 0; break;
    case StandardView::Top: x = 0, y = 1, z = 0, ux = 0, uy = 0, uz = -1; break;
    case StandardView::Bottom: x = 0, y = -1, z = 0, ux = 0, uy = 0, uz = 1; break;
    case StandardView::Isometric: x = 1, y = 1, z = 1; break;
    case StandardView::Dimetric: x = 0.9, y = 0.53, z = 1.0; break;
    case StandardView::Trimetric: x = 0.62, y = 0.42, z = 1.0; break;
    }
    pushViewState();
    m_view->SetProj(x, y, z);
    m_view->SetUp(ux, uy, uz);
    fitView();
    m_view->Invalidate();
    redraw();
}

void OcctViewer::normalTo(const gp_Dir& n) {
    pushViewState();
    m_view->SetProj(n.X(), n.Y(), n.Z());
    if (std::abs(n.Y()) > 0.99) {
        m_view->SetUp(0.0, 0.0, -n.Y()); // looking along Y: keep -Z/+Z up like Top/Bottom
    } else {
        m_view->SetUp(0.0, 1.0, 0.0);
    }
    fitView();
    m_view->Invalidate();
    redraw();
}

void OcctViewer::normalTo(const gp_Ax3& plane, bool fit) {
    pushViewState();
    const gp_Dir& n = plane.Direction();
    const gp_Dir& up = plane.YDirection();
    m_view->SetProj(n.X(), n.Y(), n.Z());
    m_view->SetUp(up.X(), up.Y(), up.Z());
    if (fit) {
        fitView();
    }
    m_view->Invalidate();
    redraw();
}

std::optional<gp_Pnt> OcctViewer::pointOnPlane(const QPointF& pos, const gp_Pln& plane) const {
    if (m_view->Window().IsNull()) { // not shown yet: no pixels to convert
        return std::nullopt;
    }
    const NCollection_Vec2<int> px = toPixels(pos);
    double x = 0, y = 0, z = 0, vx = 0, vy = 0, vz = 0;
    m_view->ConvertWithProj(px.x(), px.y(), x, y, z, vx, vy, vz);
    const gp_Vec ray(vx, vy, vz);
    const gp_Dir& n = plane.Axis().Direction();
    const double denom = ray.Dot(gp_Vec(n));
    if (ray.Magnitude() < 1e-12 || std::abs(denom) < 1e-9 * ray.Magnitude()) {
        return std::nullopt;
    }
    const gp_Pnt from(x, y, z);
    const double t = gp_Vec(from, plane.Location()).Dot(gp_Vec(n)) / denom;
    return from.Translated(ray * t);
}

double OcctViewer::pixelSize() const {
    if (m_view->Window().IsNull()) {
        return 0.1;
    }
    return m_view->Convert(1000) / 1000.0 * devicePixelRatioF();
}

QPointF OcctViewer::toWidget(const gp_Pnt& p) const {
    if (m_view->Window().IsNull()) { // not shown yet (or offscreen before the first paint)
        return {};
    }
    int xp = 0, yp = 0;
    m_view->Convert(p.X(), p.Y(), p.Z(), xp, yp);
    const qreal ratio = devicePixelRatioF();
    return QPointF(xp / ratio, yp / ratio);
}

std::optional<OcctViewer::Pick> OcctViewer::detectAt(const QPointF& pos) {
    // Without a window (OpenGL failed, or not shown yet) there are no pixels to pick at.
    if (!m_pickable || m_view->Window().IsNull()) {
        return std::nullopt;
    }
    const NCollection_Vec2<int> px = toPixels(pos);
    m_context->MoveTo(px.x(), px.y(), m_view, false);
    updateView();
    if (!m_context->HasDetected()) {
        return std::nullopt;
    }
    Handle(StdSelect_BRepOwner) owner = Handle(StdSelect_BRepOwner)::DownCast(m_context->DetectedOwner());
    if (owner.IsNull()) {
        return std::nullopt;
    }
    Pick pick;
    pick.object = Handle(AIS_InteractiveObject)::DownCast(owner->Selectable());
    pick.shape = owner->Shape();
    pick.local = owner->Shape();
    if (m_context->MainSelector()->NbPicked() > 0) {
        pick.point = m_context->MainSelector()->PickedPoint(1);
    }
    return pick;
}

void OcctViewer::click(const QPointF& pos, Qt::KeyboardModifiers modifiers) {
    const NCollection_Vec2<int> px = toPixels(pos);
    UpdateMouseButtons(px, Aspect_VKeyMouse_LeftButton, toVFlags(modifiers), false);
    UpdateMouseButtons(px, Aspect_VKeyMouse_NONE, toVFlags(modifiers), false);
    updateView();
}

void OcctViewer::setModelPickable(bool pickable) {
    if (pickable == m_pickable) {
        return;
    }
    m_pickable = pickable;
    if (!pickable) {
        m_context->ClearDetected(false);
        m_context->ClearSelected(false);
    }
    NCollection_List<Handle(AIS_InteractiveObject)> objects;
    m_context->DisplayedObjects(objects);
    for (const Handle(AIS_InteractiveObject)& object : objects) {
        if (!isTemporary(object)) {
            activateSelection(object);
        }
    }
    redraw();
}

void OcctViewer::showOverlay(const Handle(AIS_InteractiveObject)& object, bool alwaysOnTop, bool counts) {
    m_context->Display(object, 0, -1, false);
    m_context->Deactivate(object);
    m_context->SetZLayer(object, alwaysOnTop ? Graphic3d_ZLayerId_Topmost : Graphic3d_ZLayerId_Top);
    if (std::find(m_overlays.begin(), m_overlays.end(), object) == m_overlays.end()) {
        m_overlays.push_back(object);
    }
    std::erase(m_uncounted, object);
    if (!counts) {
        m_uncounted.push_back(object);
    }
    redraw();
}

void OcctViewer::updateOverlay(const Handle(AIS_InteractiveObject)& object) {
    m_context->Redisplay(object, false);
    m_view->Invalidate();
    update();
}

void OcctViewer::setDisplayStyle(DisplayStyle style) {
    m_style = style;
    const bool hlr = style == DisplayStyle::HiddenLinesRemoved || style == DisplayStyle::HiddenLinesVisible;
    m_context->DefaultDrawer()->SetFaceBoundaryDraw(style == DisplayStyle::ShadedWithEdges);
    // Taken from here when the lines are worked out; an object's own choice is overwritten.
    if (style == DisplayStyle::HiddenLinesVisible) {
        m_context->DefaultDrawer()->EnableDrawHiddenLine();
    } else {
        m_context->DefaultDrawer()->DisableDrawHiddenLine();
    }

    NCollection_List<Handle(AIS_InteractiveObject)> objects;
    m_context->DisplayedObjects(objects);
    for (const Handle(AIS_InteractiveObject)& object : objects) {
        if (isTemporary(object)) {
            continue;
        }
        applyStyle(object);
        m_context->Redisplay(object, false);
    }
    m_view->SetComputedMode(hlr);
    m_view->Invalidate();
    redraw();
}

void OcctViewer::setBackgroundGradient(const QColor& top, const QColor& bottom) {
    m_view->SetBgGradientColors(toOcct(top), toOcct(bottom), Aspect_GradientFillMethod_Vertical, false);
    if (const bool dark = qGray(top.rgb()) + qGray(bottom.rgb()) < 256; dark != m_onDark) {
        m_onDark = dark;
        setLineColors(dark);
        if (m_style != DisplayStyle::ShadedWithEdges && m_style != DisplayStyle::Shaded) {
            setDisplayStyle(m_style); // what is shown takes the new colours
        }
    }
    m_view->Invalidate();
    redraw();
}

// --- Selection -------------------------------------------------------------------------------------

std::vector<OcctViewer::Pick> OcctViewer::selection() const {
    std::vector<Pick> picks;
    for (m_context->InitSelected(); m_context->MoreSelected(); m_context->NextSelected()) {
        Pick p;
        p.object = m_context->SelectedInteractive();
        if (m_context->HasSelectedShape()) {
            p.shape = m_context->SelectedShape();
            if (Handle(StdSelect_BRepOwner) owner = Handle(StdSelect_BRepOwner)::DownCast(m_context->SelectedOwner())) {
                p.local = owner->Shape();
            }
        }
        picks.push_back(p);
    }
    return picks;
}

void OcctViewer::clearSelection() {
    m_context->ClearSelected(false);
    redraw();
    emit selectionChanged(0);
}

void OcctViewer::deselect(int index) {
    int i = 0;
    for (m_context->InitSelected(); m_context->MoreSelected(); m_context->NextSelected(), ++i) {
        if (i == index) {
            const Handle(SelectMgr_EntityOwner) owner = m_context->SelectedOwner();
            m_context->AddOrRemoveSelected(owner, false);
            break;
        }
    }
    redraw();
    emit selectionChanged(m_context->NbSelected());
}

bool OcctViewer::select(const Handle(AIS_InteractiveObject)& object, const TopoDS_Shape& sub) {
    if (object.IsNull() || sub.IsNull()) {
        return false;
    }
    const Handle(SelectMgr_Selection)& sel = object->Selection(AIS_Shape::SelectionMode(sub.ShapeType()));
    if (sel.IsNull()) {
        return false;
    }
    for (const Handle(SelectMgr_SensitiveEntity)& entity : sel->Entities()) {
        const Handle(StdSelect_BRepOwner) owner =
            Handle(StdSelect_BRepOwner)::DownCast(entity->BaseSensitive()->OwnerId());
        if (!owner.IsNull() && owner->Shape().IsSame(sub)) {
            if (!m_context->IsSelected(owner)) {
                m_context->AddOrRemoveSelected(owner, false);
            }
            redraw();
            emit selectionChanged(m_context->NbSelected());
            return true;
        }
    }
    return false;
}

void OcctViewer::setAdditivePicking(bool additive) {
    ChangeMouseSelectionSchemes().Bind(Aspect_VKeyMouse_LeftButton,
                                       additive ? AIS_SelectionScheme_XOR : AIS_SelectionScheme_Replace);
}

void OcctViewer::setSelectionFilter(bool faces, bool edges, bool vertices) {
    if (faces == m_pickFaces && edges == m_pickEdges && vertices == m_pickVertices) {
        return;
    }
    m_pickFaces = faces, m_pickEdges = edges, m_pickVertices = vertices;
    NCollection_List<Handle(AIS_InteractiveObject)> objects;
    m_context->DisplayedObjects(objects);
    for (const Handle(AIS_InteractiveObject)& object : objects) {
        if (!isTemporary(object)) {
            activateSelection(object);
        }
    }
}

// --- Temporary graphics ----------------------------------------------------------------------------

void OcctViewer::showTemporary(const Handle(AIS_InteractiveObject)& object, bool clipped) {
    if (!clipped) {
        Handle(Graphic3d_SequenceOfHClipPlane) none = new Graphic3d_SequenceOfHClipPlane();
        none->SetOverrideGlobal(true);
        object->SetClipPlanes(none);
    }
    m_context->Display(object, false);
    m_context->Deactivate(object);
    m_context->SetZLayer(object, Graphic3d_ZLayerId_Topmost);
    m_temporary.push_back(object);
    redraw();
}

void OcctViewer::removeTemporary(const Handle(AIS_InteractiveObject)& object) {
    const auto it = std::find(m_temporary.begin(), m_temporary.end(), object);
    if (it == m_temporary.end()) {
        return;
    }
    m_context->Remove(object, false);
    m_temporary.erase(it);
    redraw();
}

void OcctViewer::clearTemporary() {
    for (const Handle(AIS_InteractiveObject)& object : m_temporary) {
        m_context->Remove(object, false);
    }
    m_temporary.clear();
    redraw();
}

// --- Section view ----------------------------------------------------------------------------------

// The hatch lines keep about the same distance on the screen; in steps, so that they do not creep over
// the cut while zooming.
void OcctViewer::spaceHatch() {
    if (m_section.IsNull() || m_hatch.IsNull() || height() <= 0) {
        return;
    }
    const double wanted = 14.0 * m_view->Camera()->Scale() / height();
    if (wanted > 0.0 && std::isfinite(wanted)) {
        const float repeats = static_cast<float>(1.0 / std::exp2(std::round(std::log2(wanted))));
        m_hatch->GetParams()->SetScale(NCollection_Vec2<float>(repeats, repeats));
    }
}

void OcctViewer::setSection(const gp_Pln& cut, bool cap) {
    // Graphic3d_ClipPlane keeps what lies on the side its normal points to; we keep the material
    // behind the plane instead, so the capped cut face looks towards the viewer.
    const gp_Pln plane(cut.Location(), cut.Axis().Direction().Reversed());
    if (m_section.IsNull()) {
        m_section = new Graphic3d_ClipPlane(plane);
        m_view->AddClipPlane(m_section);
    } else {
        m_section->SetEquation(plane);
    }
    m_section->SetCapping(cap);
    m_section->SetUseObjectMaterial(true); // cut faces take the part's colour...
    if (m_hatch.IsNull()) {
        m_hatch = hatchTexture();
    }
    m_section->SetCappingTexture(m_hatch); // ...with a hatch, like a drawing section
    m_section->SetOn(true);
    m_view->Invalidate();
    redraw();
}

void OcctViewer::clearSection() {
    if (m_section.IsNull()) {
        return;
    }
    m_view->RemoveClipPlane(m_section);
    m_section.Nullify();
    m_view->Invalidate();
    redraw();
}

} // namespace bl::render
