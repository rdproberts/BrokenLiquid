#pragma once

// A sheet as drawn: curves, texts and filled shapes in paper millimetres (Y up), each on a layer that
// says how thick and dashed it is. The screen, PDF, SVG, PNG and DXF all come from this one list.

#include "drawing/Curves.h"
#include "drawing/DrawingModel.h"

#include <QString>
#include <QStringList>
#include <QUuid>

#include <variant>
#include <vector>

namespace bl::drawing {

enum class Layer {
    Border,    // the sheet format's thick lines
    Format,    // its thin lines and texts
    Visible,   // visible edges and outlines
    Tangent,   // smooth edges
    Hidden,
    Hatch,
    Thread,    // cosmetic threads
    Centre,    // centre marks and centrelines
    Cutting,   // section lines, detail circles and their letters
    Dimension, // dimensions, notes, callouts, balloons
    Table,
    Lost,      // annotations whose geometry is gone, in red
    Symbol,    // schematics: what is drawn for a part, with its texts
    Wire,
    Bus,
};
inline constexpr int kLayers = 15;

struct LayerStyle {
    const char* name; // the DXF layer
    double width;     // mm
    std::vector<double> dashes; // mm on, mm off, ...; empty: continuous
};
const LayerStyle& styleOf(Layer layer);

struct Label {
    P2 at; // the baseline's left end, middle or right end
    QString text;
    double height = 3.5; // of the capitals
    double angle = 0.0;  // radians
    TextAlign align = TextAlign::Left;
    double width = 0.0;  // most it may take; drawn narrower when longer (0: any)

    Box2 box() const;
};

struct Item {
    Layer layer = Layer::Visible;
    QUuid owner;   // the view or annotation it belongs to; null: the sheet
    int line = -1; // views: which of the projection's lines it is
    std::variant<Curve2, Label, std::vector<P2>> shape; // a filled polygon last

    Box2 box() const;
};

Item moved(Item item, P2 by);

struct Display {
    double width = 0.0, height = 0.0;
    std::vector<Item> items;
};

// How wide the text is drawn, in mm. Worked out from the font's published widths rather than a font
// on this machine, so layouts come out the same everywhere.
double textWidth(const QString& text, double height);

// Hole symbols few fonts have (depth, counterbore, countersink) are drawn as lines.
bool isDrawnSymbol(QChar c);
inline constexpr double kSymbolWidth = 1.1; // of the text height
// A label taken apart into runs of text (each its place on the baseline and its width, squeezed to
// what the label may take) and the lines of the symbols between them, on the sheet.
struct TextRun {
    P2 at;
    QString text;
    double width = 0.0;
};
struct TextRuns {
    std::vector<TextRun> texts;
    std::vector<std::vector<P2>> strokes;
};
TextRuns runsOf(const Label& label);

// Sizes of annotations, by standard.
struct Style {
    double text = 3.5;       // height of dimension text and notes
    double arrow = 3.0;      // length
    double gap = 1.0;        // between the model and an extension line
    double overshoot = 1.8;  // of extension lines past the dimension line
    double first = 10.0;     // from the outline to the first dimension line
    double lane = 8.0;       // from one dimension line to the next
    bool textOnLine = false; // ANSI: the line breaks for the text, which is always level
};
Style styleFor(DraftingStandard standard);

// Where a section view's cutting line runs on the sheet (across all of the parent view).
struct CuttingLine {
    P2 from, to;
};
CuttingLine cuttingLine(const View& parent, const View& section);
inline constexpr double kCaptionGap = 8.0; // mm from the view to its caption
// The lines of text under a view: "SECTION A-A", and its scale when it is not the sheet's.
QStringList captionOf(const Sheet& sheet, const View& view);

// `fileName`: the drawing's, for the title block. `format`: with the border and title block.
Display displayOf(const DrawingModel& model, const Sheet& sheet, const QString& fileName = {}, bool format = true);

// Only the items of one view or annotation (for showing it while it is dragged).
std::vector<Item> itemsOf(const DrawingModel& model, const Sheet& sheet, const View& view);

} // namespace bl::drawing
