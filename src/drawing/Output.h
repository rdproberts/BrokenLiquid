#pragma once

// Getting a drawn sheet (Display.h) out: painted (screen, PDF, print, PNG), as SVG and as DXF. Paper
// millimetres come out as millimetres everywhere: prints are at scale.

#include "drawing/Display.h"

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QSizeF>
#include <QString>
#include <QStringList>

#include <functional>

class QPainter;

namespace bl::drawing {

struct PaintOptions {
    QColor ink{0, 0, 0};
    // The colour of one item (selected, hovered); an invalid colour: the ink. Null: all ink.
    std::function<QColor(const Item&)> color;
    double minWidth = 0.0; // of lines, in mm: so that thin ones still show on the screen
    double extraWidth = 0.0; // added to coloured items' lines, mm
};

// Paints the sheet on a painter whose unit is a millimetre, with the sheet's lower left corner at
// (0, 0) and Y up (scale(k, -k) after moving there). Does not paint the paper.
void paint(QPainter& painter, const Display& display, const PaintOptions& options = {});
void paint(QPainter& painter, const std::vector<Item>& items, const PaintOptions& options = {});

// One page per sheet, each of its paper's size. False with `error` set if the file cannot be written.
bool writePdf(const std::vector<Display>& sheets, const QString& path, const QString& title, QString* error = nullptr);

// On white paper.
QImage imageOf(const Display& sheet, double dotsPerInch);
// A small picture of the first sheet (PNG), for the drawing's file.
QByteArray thumbnailOf(const DrawingModel& model);

QByteArray svgOf(const Display& sheet, const QString& title = {});

// Writes every sheet to `path` in the format its extension says: one PDF, or a picture ("dxf", "svg",
// "png") for each sheet, named after the sheets when there are several. Returns the files written;
// `error` says why not all of them were.
QStringList exportSheets(const DrawingModel& model, const QString& title, const QString& path, QString* error);

// Paints a sheet in the middle of a printer's page, at its true size whatever the paper (`shrink`:
// smaller if it is larger than that). The painter's origin is the paper's corner, its unit a dot.
void paintPage(QPainter& painter, const Display& sheet, double dotsPerInch, QSizeF paper, bool shrink);

// ASCII DXF (R2000), millimetres, one layer per line type with its line width.
struct DxfLayer {
    QByteArray name;
    std::vector<Curve2> curves;
    std::vector<sketch::Id> sketchCurves;
};
QByteArray layeredDxf(const std::vector<DxfLayer>& layers, const sketch::Sketch* source = nullptr);
QByteArray dxfOf(const Display& sheet);
QByteArray dxfOf(const kernel::FlatPattern& flat);

// A sketch's curves for other programs and for cutting machines, in millimetres on the sketch's
// own plane (its origin the file's). DXF has them exactly: lines, arcs, circles, ellipses and
// splines (conics as the rational splines they are). SVG has lines, arcs and ellipses exactly and
// splines as Bezier pieces, exact up to degree 3. Construction curves only with `construction`, on
// the centre-line layer, dashed; points are left out.
QByteArray dxfOf(const sketch::Sketch& sketch, bool construction = false);
QByteArray svgOf(const sketch::Sketch& sketch, bool construction = false);

} // namespace bl::drawing
