#pragma once

// The drawing model (PLAN.md 6.9): sheets with views of part and assembly files, and annotations that
// hold on to the model's edges and faces by name (ADR 0003, 0004). Like PartModel it is a plain
// value: the document keeps copies for undo, and the rebuild (DrawingRebuild.h) fills in what it
// works out (the projected views, whether each annotation still finds its geometry).
//
// Sheet coordinates are paper millimetres from the lower left corner, Y up. A view puts the model
// origin, seen along the view, at `at`: a view projected from another then lines up with it by
// having the same X or Y there, however the model changes.

#include "assembly/Bom.h"
#include "core/Units.h"
#include "doc/PartModel.h"
#include "drawing/Projection.h"
#include "kernel/Naming.h"

#include <QByteArray>
#include <QString>
#include <QStringList>
#include <QUuid>

#include <array>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace bl::assembly {
struct AssemblyModel;
}

namespace bl::drawing {

// How drawings are laid out and annotated: ISO (first-angle projection, A sizes) or ANSI
// (third-angle, letter sizes).
enum class DraftingStandard { Iso, Ansi };

// --- Views ------------------------------------------------------------------------------------------

enum class ViewKind {
    Model,     // a model seen from one of the standard directions
    Projected, // its parent seen from the side it is placed on
    Section,   // its parent cut along a line
    Detail,    // part of its parent, larger
};

// Where a projected view is seen from, as placed beside its parent.
enum class Side { Left, Right, Above, Below };

enum class ViewState {
    Ok,
    Warning, // shown, but something needs a look
    Missing, // the model's file is not there: the view as it was last saved
    Failed,  // the model could not be opened or projected
};

struct View {
    QUuid id = QUuid::createUuid();
    QString name; // "Drawing View1"
    ViewKind kind = ViewKind::Model;
    QUuid parent; // all but Model
    // Model views: which model, and from where. The others show their parent's.
    QString file; // absolute path of the part or assembly file
    QUuid fileId; // that file's id (finds the file after it moved)
    QUuid exploded; // an assembly's: which of its exploded views it shows; null: as assembled
    QString configuration; // model view only, inherited by projected views
    Orientation orientation = Orientation::Front;
    int turns = 0; // Model: quarter turns to the left on the sheet, 0 to 3
    Side side = Side::Right; // Projected: the side of the parent it was placed on

    P2 at;                       // where the model origin is on the sheet; Detail: where the circle's middle is
    std::optional<double> scale; // of its own; unset: the parent's, or the sheet's
    bool aligned = true;         // Projected, Section: keeps in line with its parent
    bool hiddenLines = true;
    bool tangentLines = true;
    bool flatPattern = false;
    bool bendTable = false;

    // Section: the cutting line in the parent's coordinates (model mm); the part on the line's left
    // (looking from its start to its end) is taken away, and the view looks at the cut from there.
    P2 from, to;
    bool cutAll = false; // of an assembly: shafts and fasteners too, which stay whole where the cut runs along them
    // Detail: the circle in the parent's coordinates.
    P2 center;
    double radius = 10.0;
    QString label; // Section, Detail: "A"

    QString instead; // `file` was found somewhere else than beside the drawing: which. Told until the drawing is opened again

    // Filled by the rebuild.
    ViewState state = ViewState::Ok;
    QString message;
    std::shared_ptr<const doc::PartModel> part; // the built model; an assembly as one part
    std::shared_ptr<const assembly::AssemblyModel> assembly; // of an assembly file
    // An exploded view's explode lines, in model coordinates; and the assembled model `part` was
    // exploded from (it is made again only when that changes).
    std::vector<std::pair<gp_Pnt, gp_Pnt>> explodeLines;
    std::shared_ptr<const doc::PartModel> explodedFrom;
    QUuid explodedMade;
    ViewAxes axes;
    double drawnScale = 1.0;
    std::shared_ptr<const Projection> projection; // Detail: its parent's
    // What `projection` was made from: it is made again only when that changed.
    struct Made {
        std::shared_ptr<const doc::PartModel> part;
        ViewAxes axes;
        std::optional<gp_Pln> section;
        bool hidden = false;
        bool flatPattern = false;
        bool cutAll = false;
    };
    Made made;
    // The lines came with the file: they count for the model they were made of (see projectionKey()).
    std::shared_ptr<const StoredProjection> kept;
    double mass = 0.0; // Model: of the whole model in g, when the title block asks for it

    // View coordinates (model mm) to the sheet and back.
    P2 toSheet(P2 p) const;
    P2 fromSheet(P2 p) const;
    Box2 box() const; // on the sheet, of what is drawn
};

// --- Annotations ------------------------------------------------------------------------------------

// What an annotation holds on to.
struct Anchor {
    enum class Kind {
        None,
        Edge,        // a model edge, or a point of it
        Face,        // a round face: its outline or axis
        SketchPoint, // a point of a sketch of the part (model dimensions)
        SketchCurve, // a circle or arc of a sketch
    };
    enum class At { Whole, Start, End, Middle, Centre };

    Kind kind = Kind::None;
    kernel::EdgeRef edge;
    At at = At::Whole;
    std::array<double, 3> hint = {}; // Start, End: where it was when picked (an edge can turn round)
    kernel::FaceRef face;
    QUuid sketch;
    sketch::Id entity = 0;

    bool operator==(const Anchor&) const = default;
};

struct AnchorGeometry; // Annotations.h
struct HoleList;       // HoleTable.h

enum class AnnotationType {
    Dimension,
    CentreMark,  // of a round edge
    Centreline,  // of a round face (or two on one axis), midway between two edges, or a bolt circle
    Note,        // text, with a leader when it is anchored
    HoleCallout, // a note that says what hole it points at
    Balloon,     // an assembly item's number
    Table,       // the bill of materials, or a table of texts
    Sketch,      // lines and circles drawn by hand on the sheet or a view
};

enum class SketchStyle { Thick, Thin, Dashed, Centre };

enum class DimensionType {
    Horizontal,
    Vertical,
    Aligned, // along the two points, or at right angles to the edge
    Angle,
    Radius,
    Diameter, // across a circle, or between a cylinder's outlines; with two round anchors, of the
              // circle about the first one's centre through the second one's (a bolt circle)
    OrdinateX, // how far anchor 1 is from anchor 0 (the datum), written at the end of one line
    OrdinateY,
    Chamfer, // of a sloped edge or a cone: "2 × 45°"
};

struct Tolerance {
    enum class Kind { None, Symmetric, Deviation, Limits, Reference /* in brackets */ };
    Kind kind = Kind::None;
    double upper = 0.0, lower = 0.0; // mm or degrees; Symmetric: upper both ways

    bool operator==(const Tolerance&) const = default;
};

enum class AnnotationState {
    Ok,
    Warning,  // its reference had to be repaired
    Dangling, // what it holds on to is gone
};

struct Annotation {
    QUuid id = QUuid::createUuid();
    AnnotationType type = AnnotationType::Dimension;
    QUuid view; // the view it belongs to and moves with; null: the sheet
    std::array<Anchor, 2> anchors;
    // Where its text is: paper mm from what it holds on to (the middle of its anchors), or with
    // nothing to hold on to, from the view's `at`; on the sheet, sheet coordinates. Tables: the top
    // left corner. Sketches: how far they were moved.
    P2 place;

    DimensionType dimension = DimensionType::Horizontal;
    Tolerance tolerance;
    int decimals = -1; // -1: the drawing's
    QString prefix, suffix;
    // Notes; dimensions and callouts: shown instead of the measured text, with <DIM> standing for it.
    QString text;
    double textHeight = 0.0; // mm; 0: the standard's
    int count = 1;           // callouts and diameters: how many such holes it speaks for

    QUuid component;                                  // Balloon: the assembly's component
    bool bom = true;                                  // Table: the bill of materials of `view`'s assembly
    assembly::BomKind bomKind = assembly::BomKind::TopLevel;
    bool holes = false;                               // Table: of the holes `view` shows; `cells` follow the model
    std::vector<QStringList> cells;                   // Table: the rows of any other table
    std::vector<double> columns;                      // Table: widths in mm; empty: fitted
    std::vector<Curve2> curves; // Sketch: in the view's coordinates (model mm), or the sheet's without a view
    SketchStyle style = SketchStyle::Thick;

    // Filled by the rebuild.
    AnnotationState state = AnnotationState::Ok;
    QString message;
    double value = 0.0; // Dimension: measured, mm or radians (dangling: when it last was)
    QString said;       // HoleCallout: what the hole was, for when the model is not there
    // What the anchors were found to be, and where: looked up again only when that changed.
    std::array<std::shared_ptr<const AnchorGeometry>, 2> geometry;
    std::array<Anchor, 2> found;
    std::shared_ptr<const Projection> foundIn;
    // Table of holes: what `cells` were made from.
    std::shared_ptr<const HoleList> holeList;
    std::shared_ptr<const Projection> holesFrom;
    QString holesUnits;
};

// --- Sheets ------------------------------------------------------------------------------------------

enum class Paper { A4, A3, A2, A1, A0, AnsiA, AnsiB, AnsiC, AnsiD, AnsiE };
struct PaperSize {
    Paper paper;
    const char* name; // "A3", "ANSI B"
    double width, height; // landscape, mm
};
const std::vector<PaperSize>& paperSizes();
const PaperSize& sizeOf(Paper paper);

struct FormatLine {
    P2 a, b;
    bool thick = false;

    bool operator==(const FormatLine& o) const;
};
enum class TextAlign { Left, Centre, Right };
struct FormatText {
    P2 at; // baseline
    QString text; // with fields: "{Title}", "{Scale}", ...
    double height = 2.5;
    TextAlign align = TextAlign::Left;
    double width = 0.0; // the room it has; longer text is drawn narrower (0: any)

    bool operator==(const FormatText& o) const;
};
// The border and title block of a sheet.
struct SheetFormat {
    std::vector<FormatLine> lines;
    std::vector<FormatText> texts;
    Box2 area;  // inside the border
    Box2 title; // the title block: views keep out of it

    bool operator==(const SheetFormat& o) const;
};
SheetFormat standardFormat(DraftingStandard standard, double width, double height);

struct Sheet {
    QUuid id = QUuid::createUuid();
    QString name; // "Sheet1"
    Paper paper = Paper::A3;
    bool portrait = false;
    double scale = 1.0;
    std::optional<SheetFormat> format; // its own (from a template); unset: the standard's
    std::vector<View> views;           // a view's parent comes before it
    std::vector<Annotation> annotations;

    double width() const;
    double height() const;
    View* view(const QUuid& wanted);
    const View* view(const QUuid& wanted) const;
    Annotation* annotation(const QUuid& wanted);
    const Annotation* annotation(const QUuid& wanted) const;
};

struct DrawingModel {
    QUuid fileId = QUuid::createUuid();
    DraftingStandard standard = DraftingStandard::Iso;
    bool firstAngle = true;
    Units units;
    std::vector<Sheet> sheets{Sheet{}};
    std::vector<doc::CustomProperty> properties; // the title block's; the model's stand in for missing ones
    int viewCount = 0;  // numbering for "Drawing View1", ...
    int sheetCount = 1; // "Sheet1", ...
    // What add-ons stored in the file; kept unchanged for when the add-on is there (ADR 0009).
    std::string addonData;
    std::vector<std::pair<QString, QByteArray>> addonFiles;

    // The sheet a view or annotation is on; null if there is none.
    Sheet* sheetOf(const QUuid& id);
    const Sheet* sheetOf(const QUuid& id) const;
};

// Whether two models are made of the same (what the rebuild fills in is not compared).
bool sameInput(const DrawingModel& a, const DrawingModel& b);

// The sheet format in use.
SheetFormat formatOf(const DrawingModel& model, const Sheet& sheet);

// "1:2", "5:1"; "1:2.5" for others.
QString scaleText(double scale);
std::optional<double> scaleFrom(const QString& text); // "1:2", "2", "1/4"
// The preferred scales, largest first (ISO 5455; for inch drawings the usual fractions).
const std::vector<double>& preferredScales(DraftingStandard standard);

// The next free letter for a section or detail ("A", "B", ..., without I, O and Q).
QString nextLabel(const DrawingModel& model);

// Adds a view at the end of the sheet, with the next name. Returns its id.
QUuid addView(DrawingModel& model, Sheet& sheet, View view);
// Removes views (with the views made from them) and annotations (also the views'). Returns how many went.
int removeItems(DrawingModel& model, const std::vector<QUuid>& ids);

// The text of a title block: `{Field}` replaced by the drawing's own property, the model's, or what
// the drawing knows (Scale, Sheet, Sheets, Size, Units, FileName, Material, Mass, Date, Projection),
// or a value of the model ("Fillet1.Radius", the names equations use). Unknown and empty fields
// become nothing, unknown values of the model "?".
QString withFields(const QString& text, const DrawingModel& model, const Sheet& sheet, const QString& fileName);
// The names of the fields a title block can be filled in with, for editing it.
QStringList titleFields();

} // namespace bl::drawing
