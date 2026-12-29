#pragma once

#include <AIS_InteractiveContext.hxx>
#include <AIS_ViewController.hxx>
#include <Graphic3d_Camera.hxx>
#include <Graphic3d_ClipPlane.hxx>
#include <Graphic3d_Texture2D.hxx>
#include <NCollection_Vec2.hxx>
#include <TopoDS_Shape.hxx>
#include <V3d_View.hxx>
#include <V3d_Viewer.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pln.hxx>

#include "core/SixAxis.h"
#include "doc/Rendering.h"
#include "render/Navigation.h"


#include <QColor>
#include <QElapsedTimer>
#include <QOpenGLWidget>
#include <QString>

#include <optional>
#include <vector>

namespace bl::render {

// Takes over the left (and right) mouse button while set, e.g. for the sketch editor. Middle-button
// navigation and the wheel keep working. Return true from a press/release to swallow it.
class ViewerInput {
public:
    virtual ~ViewerInput() = default;
    virtual bool mousePress(QMouseEvent* event) = 0;
    virtual void mouseMove(QMouseEvent* event) = 0;
    virtual bool mouseRelease(QMouseEvent* event) = 0;
    virtual bool mouseDoubleClick(QMouseEvent* event) = 0;
    // false: left clicks and drags it does not swallow select as usual.
    virtual bool ownsButtons() const { return true; }
    virtual void viewChanged() {} // zoom or orientation changed (pixel-sized graphics need a rebuild)
};

// Display styles matching the familiar CAD set (see PLAN.md 6.10).
enum class DisplayStyle { ShadedWithEdges, Shaded, HiddenLinesRemoved, HiddenLinesVisible, Wireframe };

// Y-up standard orientations (Front = looking along -Z at the XY plane, the usual CAD convention).
enum class StandardView { Front, Back, Left, Right, Top, Bottom, Isometric, Dimetric, Trimetric };

// OCCT V3d viewer hosted in a QOpenGLWidget. Based on the approach of OCCT's own Qt sample
// (Qt owns the GL context and FBO; OCCT renders into it).
//
// Mouse (classic CAD conventions, see PLAN.md 7.6; other schemes in Navigation.h):
//   middle drag            rotate          ctrl + middle drag   pan
//   middle click           rotate about what is there from now on (nothing there: about the middle)
//   shift + middle drag    zoom            wheel                zoom at cursor
//   left click / drag      select / box select (ctrl toggles): to the right what is inside, to the left
//                          also what it crosses
// Trackpad (macOS): two fingers turn, with Cmd move and with Shift zoom the view (trackpadGesture() in
// Navigation.h), a pinch zooms, a double tap with two fingers fits the view.
class OcctViewer : public QOpenGLWidget, public AIS_ViewController {
    Q_OBJECT
public:
    explicit OcctViewer(QWidget* parent = nullptr);
    ~OcctViewer() override;

    const Handle(AIS_InteractiveContext)& context() const { return m_context; }
    const Handle(V3d_View)& view() const { return m_view; }

    // Displays an object with the current display style and face/edge/vertex selection.
    void display(const Handle(AIS_InteractiveObject)& object, bool fit = true);
    void remove(const Handle(AIS_InteractiveObject)& object);
    void removeAll();

    void fitAll();
    void zoomBy(double factor);                 // about the middle
    void turn(double rightDeg, double upDeg);   // the view about the model, as by the arrow keys
    void navigate(const sixaxis::Motion& step, bool first);
    void setStandardView(StandardView v);
    // Looks straight at a plane with the given outward normal.
    void normalTo(const gp_Dir& normal);
    // Looks straight at a plane with its Y direction up (sketch mode). `fit`: zoom to fit too.
    void normalTo(const gp_Ax3& plane, bool fit);

    // --- Input and coordinates ----------------------------------------------------------------------
    void setInput(ViewerInput* input) { m_input = input; }
    ViewerInput* input() const { return m_input; }
    // Point under a widget position (logical pixels) on a plane; nothing if the view looks along it.
    std::optional<gp_Pnt> pointOnPlane(const QPointF& pos, const gp_Pln& plane) const;
    // Model units (mm) per logical pixel.
    double pixelSize() const;
    // Widget position (logical pixels) of a model point.
    QPointF toWidget(const gp_Pnt& p) const;
    // false: model objects cannot be picked or hover-highlighted at all (sketch mode).
    void setModelPickable(bool pickable);

    // --- Overlays (sketch graphics): displayed above the model, never selectable -----------------
    // `counts` false: it does not count when the view is fitted to what is shown (planes, axes).
    void showOverlay(const Handle(AIS_InteractiveObject)& object, bool alwaysOnTop, bool counts = true);
    void updateOverlay(const Handle(AIS_InteractiveObject)& object);

    // Back to the previous orientation/zoom (View HUD "Previous View"). Returns false if none.
    bool previousView();
    // Next left-drag zooms to the dragged rectangle (View HUD "Zoom to Area").
    void armZoomArea();
    bool zoomAreaArmed() const { return m_zoomAreaArmed; }

    // --- Selection ------------------------------------------------------------------------------
    struct Pick {
        Handle(AIS_InteractiveObject) object;
        TopoDS_Shape shape; // picked sub-shape (face/edge/vertex) or the whole object shape
        TopoDS_Shape local; // the sub-shape in the object's own coordinates (same, unless it was moved)
        gp_Pnt point;       // detectAt only: where the pointer hit it
    };
    std::vector<Pick> selection() const;
    // The pickable model sub-shape (per the selection filter) under a widget position, without
    // selecting it (for commands that take model picks while they own the mouse).
    std::optional<Pick> detectAt(const QPointF& pos);
    // A left click at a widget position, for input handlers that swallowed its press.
    void click(const QPointF& pos, Qt::KeyboardModifiers modifiers);
    void clearSelection();         // emits selectionChanged
    void deselect(int index);      // drops one pick (index into selection()); emits selectionChanged
    // Adds a sub-shape (face/edge/vertex) of a displayed object to the selection as if it had been
    // clicked. Returns false if that kind of sub-shape is not pickable right now.
    bool select(const Handle(AIS_InteractiveObject)& object, const TopoDS_Shape& sub);
    // Which sub-shape kinds can be picked (applies to all displayed model objects).
    void setSelectionFilter(bool faces, bool edges, bool vertices);
    // true: a plain click adds or removes the pick (as Ctrl+click does), for commands that collect
    // several picks (fillet edges). false: a click replaces the selection.
    void setAdditivePicking(bool additive);

    // --- Temporary graphics (measure lines, previews): drawn on top, never selectable ------------
    // `clipped` false: the section view does not cut it (a handle, the section plane itself).
    void showTemporary(const Handle(AIS_InteractiveObject)& object, bool clipped = true);
    void clearTemporary();
    void removeTemporary(const Handle(AIS_InteractiveObject)& object);

    // --- Section view (PLAN.md 6.10: Graphic3d_ClipPlane with capping) ---------------------------
    // Keeps the material on the side opposite to the plane normal; the cut face is capped.
    void setSection(const gp_Pln& plane, bool cap);
    void clearSection();
    void setDisplayStyle(DisplayStyle style);
    DisplayStyle displayStyle() const { return m_style; }
    void setBackgroundGradient(const QColor& top, const QColor& bottom);
    void setReverseWheelZoom(bool reverse) { m_reverseWheel = reverse; }
    // Which buttons turn, move and zoom the view (Options > View).
    void setNavigation(NavigationScheme scheme);
    NavigationScheme navigation() const { return m_scheme; }

    bool isGlReady() const { return m_glReady; }
    doc::Camera camera(const QString& name) const;
    void applyScene(const doc::Scene& scene);
    void updateGround();
    QString startTracing(int samples);
    void stopTracing();
    QString renderImage(const QString& path, const doc::ImageSettings& settings);
    // Full redraw on the next frame (after changing objects, highlight or clipping directly).
    void redraw();
    // Benchmarks (the app's --bench mode): renders `frames` frames now, the camera turned `degrees`
    // about the view's vertical before each, and waits for the GPU to finish each one. Returns the
    // seconds of each frame; empty when OpenGL is not ready.
    std::vector<double> timeFrames(int frames, double degrees);
    QString glInfo() const { return m_glInfo; }

signals:
    void renderProgress(int sample, int total);
    void navigationFinished(); // a rotate/pan/zoom drag ended (view history)
    void glReady(const QString& info);
    void glFailed(const QString& error);
    void firstFrame();
    void selectionChanged(int count);
    void turnsAbout(bool picked); // a middle click picked the point the view turns about, or none
    void contextMenuRequested(const QPoint& global, const QPointF& pos); // a right click, not a drag

protected:
    bool event(QEvent* event) override;
    void initializeGL() override;
    void paintGL() override;

    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void mouseDoubleClickEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void leaveEvent(QEvent* event) override;

    // AIS_ViewController
    gp_Pnt GravityPoint(const Handle(AIS_InteractiveContext)& ctx, const Handle(V3d_View)& view) override;
    void handleViewRedraw(const Handle(AIS_InteractiveContext)& ctx, const Handle(V3d_View)& view) override;
    void OnSelectionChanged(const Handle(AIS_InteractiveContext)& ctx, const Handle(V3d_View)& view) override;
    void handleSelectionPoly(const Handle(AIS_InteractiveContext)& ctx, const Handle(V3d_View)& view) override;

private:
    void updateView();
    void rememberBurst(); // one entry of the view history for a run of wheel or trackpad steps
    void turnCamera(double rightDeg, double upDeg);
    void slide(const QPointF& by, const QPointF& at, Qt::KeyboardModifiers modifiers); // two fingers on a trackpad
    void pushViewState();
    void activateSelection(const Handle(AIS_InteractiveObject)& object);
    bool isTemporary(const Handle(AIS_InteractiveObject)& object) const;
    void applyStyle(const Handle(AIS_InteractiveObject)& object);
    void fitView(); // to everything that counts
    void configureNavigation();
    void configureLook();
    void setLineColors(bool onDark);
    void spaceHatch();
    void traceSuns(bool on); // while path tracing (Rendering.cpp)
    NCollection_Vec2<int> toPixels(const QPointF& logical) const;

    Handle(V3d_Viewer) m_viewer;
    Handle(V3d_View) m_view;
    Handle(AIS_InteractiveContext) m_context;

    DisplayStyle m_style = DisplayStyle::ShadedWithEdges;
    bool m_onDark = false; // the background, so lines are light
    std::vector<Handle(Graphic3d_Camera)> m_viewHistory;
    std::vector<Handle(AIS_InteractiveObject)> m_temporary;
    std::vector<Handle(AIS_InteractiveObject)> m_overlays;
    std::vector<Handle(AIS_InteractiveObject)> m_uncounted; // of them, those the view is not fitted to
    ViewerInput* m_input = nullptr;
    bool m_pickable = true;
    double m_lastScale = 0.0;
    gp_Dir m_lastDirection;
    Handle(Graphic3d_ClipPlane) m_section;
    Handle(Graphic3d_Texture2D) m_hatch; // of the section's cut faces
    bool m_pickFaces = true, m_pickEdges = true, m_pickVertices = true;
    bool m_zoomAreaArmed = false;
    // The buttons the view's own gestures and the kernel see now: while navigating, the button that
    // turns, moves or zooms; else all of them, or none while an input handler owns the buttons.
    Qt::MouseButtons viewButtons(Qt::MouseButtons held) const;
    void startNavigation(Qt::MouseButton button, ViewGesture gesture, const QPointF& at, Qt::KeyboardModifiers modifiers);

    NavigationScheme m_scheme = NavigationScheme::Middle;
    bool m_navigating = false;
    Qt::MouseButton m_navigationButton = Qt::NoButton;
    ViewGesture m_navigationGesture = ViewGesture::None;
    // A right press that turns or zooms once it moves, and is a click if it does not.
    struct HeldPress {
        QPointF at, global;
        Qt::KeyboardModifiers modifiers;
        ViewGesture gesture;
    };
    std::optional<HeldPress> m_heldRight;
    std::optional<QPointF> m_menuPress; // where the right button went down
    QPointF m_navigationPress;          // and the one that navigates
    std::optional<gp_Pnt> m_turnAbout;  // picked by a click of the button that turns
    QElapsedTimer m_wheelTimer;
    QString m_glInfo;
    doc::Scene m_scene;
    std::vector<Handle(Graphic3d_CLight)> m_lights;
    bool m_softLights = false; // ours in place of the viewer's: see applyScene()
    std::vector<Handle(Graphic3d_CLight)> m_suns, m_standIns; // see traceSuns()
    Handle(AIS_InteractiveObject) m_ground;
    std::optional<Graphic3d_RenderingParams> m_beforeTrace;
    int m_samples = 0, m_frame = 0;
    bool m_glReady = false;
    bool m_firstFrameSent = false;
    bool m_reverseWheel = false;
};

} // namespace bl::render
