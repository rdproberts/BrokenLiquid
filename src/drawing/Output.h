#pragma once

// Getting a drawn sheet (Display.h) out: painted (screen, PDF, print, PNG), as SVG and as DXF. Paper
// millimetres come out as millimetres everywhere: prints are at scale.

#include "drawing/Display.h"

#include <QByteArray>
#include <QColor>
#include <QImage>
#include <QString>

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

QByteArray svgOf(const Display& sheet, const QString& title = {});

// ASCII DXF (R2000), millimetres, one layer per line type with its line width.
QByteArray dxfOf(const Display& sheet);

} // namespace bl::drawing
