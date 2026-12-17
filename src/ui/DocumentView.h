#pragma once

#include "kernel/Naming.h"
#include "render/OcctViewer.h"
#include "render/SketchPresentation.h"

#include <AIS_InteractiveObject.hxx>
#include <AIS_Shape.hxx>
#include <Bnd_Box.hxx>
#include <Quantity_Color.hxx>
#include <gp_Ax3.hxx>
#include <gp_Pln.hxx>

#include <QColor>
#include <QList>
#include <QUuid>
#include <QWidget>

#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace bl::doc {
class Document;
class DocumentBase;
struct Body;
struct PartModel;
}
namespace bl::assembly {
class AssemblyDocument;
struct AssemblyModel;
}
namespace bl::drawing {
class DrawingDocument;
}

namespace bl::ui {

class CommandRegistry;
class ComponentDragger;
class ConfirmCorner;
class SheetView;
class ViewHud;

// A section view as the user set it up (PLAN.md 6.10). The cut plane is a reference plane or a
// planar face, moved `offset` mm along its normal; `flip` keeps the other side.
struct SectionSpec {
    enum Reference { Front, Top, Right, Face };
    Reference reference = Front;
    gp_Pln face;          // used when reference == Face
    double offset = 0.0;  // mm along the reference normal
    bool flip = false;
    bool cap = true;

    gp_Pln basePlane() const;
    gp_Pln plane() const; // the actual cut plane
};

// A see-through square standing for a plane: centred where the plane passes the middle of `around`
// (the model's bounds) and a little larger than the model.
Handle(AIS_Shape) planeSquare(const gp_Ax3& axes, const Bnd_Box& around, const Quantity_Color& fill,
                              const Quantity_Color& edge);
// A dash-dot line standing for an axis, across `around` (the model's bounds) and a little beyond.
Handle(AIS_Shape) axisLine(const gp_Ax1& axis, const Bnd_Box& around, const Quantity_Color& color);
// A star marker standing for a point.
Handle(AIS_Shape) pointMarker(const gp_Pnt& point, const Quantity_Color& color);
// A coordinate system's X, Y and Z arrows, sized to the model; all in `color` when given (a
// preview), else red, green and blue.
Handle(AIS_InteractiveObject) csysMarker(const gp_Ax3& axes, const Bnd_Box& around,
                                         const std::optional<Quantity_Color>& color = std::nullopt);

// One document's graphics area: the 3D viewer (of a drawing, its sheets), its View HUD and the
// Confirm Corner. Keeps the displayed objects in step with the document model: one object per body of
// a part, one per component of an assembly (the "bodies" of an assembly view are its components).
class DocumentView : public QWidget {
    Q_OBJECT
public:
    DocumentView(doc::DocumentBase* document, CommandRegistry& registry, QWidget* parent = nullptr);
    ~DocumentView() override;

    doc::DocumentBase* base() const { return m_base; }
    doc::Document* document() const { return m_document; }              // null unless it is a part
    assembly::AssemblyDocument* assembly() const { return m_assembly; } // null unless it is an assembly
    drawing::DrawingDocument* drawing() const { return m_drawing; }     // null unless it is a drawing
    render::OcctViewer* viewer() const { return m_viewer; }             // null for drawings
    SheetView* sheets() const { return m_sheets; }                      // null unless it is a drawing
    ConfirmCorner* corner() const { return m_corner; }
    ViewHud* hud() const { return m_hud; }
    ComponentDragger* dragger() const { return m_dragger.get(); } // null unless it is an assembly

    // Body (assemblies: component) that owns a displayed object (null if it is not one, e.g. a
    // measure line).
    QUuid bodyOf(const Handle(AIS_InteractiveObject)& object) const;
    Handle(AIS_InteractiveObject) objectOf(const QUuid& body) const;

    // Bounding box of the visible bodies (components) in mm; false when nothing is shown.
    bool bounds(Bnd_Box& box) const;

    QList<QUuid> selectedBodies() const;
    void selectBodies(const QList<QUuid>& ids);

    // Section view. previewSection() only changes the display; setSection() also remembers it so a
    // cancelled command can go back with restoreSection().
    const std::optional<SectionSpec>& section() const { return m_section; }
    void setSection(const std::optional<SectionSpec>& spec);
    void previewSection(const std::optional<SectionSpec>& spec);
    void restoreSection() { previewSection(m_section); }

    // The sketch open in the sketch editor is drawn by the editor, not as a finished sketch.
    void setEditingSketch(const QUuid& id);
    // Redraws finished sketches (after a theme change).
    void refreshSketches() { sync(); }
    // Shows these bodies instead of the model's (a command editing a feature shows the model as it
    // was before that feature); nullopt goes back to the model.
    void setBodiesOverride(std::optional<std::vector<doc::Body>> bodies);
    // Motion playback changes the view only, leaving the design placements untouched.
    void showAssembly(const assembly::AssemblyModel& model);

private:
    void sync();
    void syncExplodeLines(const assembly::AssemblyModel& model);
    bool hasGeometry() const;

    struct Entry {
        Handle(AIS_InteractiveObject) object;
        TopoDS_Shape shape;
        std::optional<QColor> color; // the body's, or the part's
        std::vector<std::pair<kernel::FaceRef, QColor>> faceColors;
        bool visible = true;
        // Assemblies: the component's built part, where it sits and whether it is see-through.
        std::shared_ptr<const doc::PartModel> part;
        gp_Trsf placement;
        bool transparent = false;
    };

    doc::DocumentBase* m_base;
    doc::Document* m_document = nullptr;
    assembly::AssemblyDocument* m_assembly = nullptr;
    drawing::DrawingDocument* m_drawing = nullptr;
    std::unique_ptr<ComponentDragger> m_dragger;
    render::OcctViewer* m_viewer = nullptr;
    SheetView* m_sheets = nullptr;
    ViewHud* m_hud;
    ConfirmCorner* m_corner;
    std::map<QUuid, Entry> m_objects;
    std::map<QUuid, Handle(render::SketchPresentation)> m_sketches;
    std::vector<Handle(AIS_InteractiveObject)> m_planes; // reference planes, axes and points
    Handle(AIS_InteractiveObject) m_explodeLines;        // of the exploded view an assembly shows
    std::vector<std::pair<gp_Pnt, gp_Pnt>> m_explodeShown; // what m_explodeLines draws
    QUuid m_editingSketch;
    std::optional<SectionSpec> m_section;
    std::shared_ptr<const std::vector<doc::Body>> m_override;
    bool m_fitted = false;
};

} // namespace bl::ui
