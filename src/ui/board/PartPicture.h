#pragma once

// Small pictures of what a component is made of: its symbol, its footprint and its 3D body.

#include "board/Component.h"
#include "electrical/Symbol.h"

#include <QImage>

class QPainter;

namespace bl::ui {

// Paints all units of a symbol side by side in `box`, as large as they fit. `ink`: of lines and texts.
void paintSymbol(QPainter& painter, const QRectF& box, const electrical::Symbol& symbol, electrical::SymbolStyle style, const QColor& ink);
// The top of a footprint on a piece of board, with the numbers of its pads.
void paintFootprint(QPainter& painter, const QRectF& box, const board::Footprint& footprint);
// Its body seen from the side and above, `size` pixels square. Null when it has none, or none that can be shown. It takes a
// moment, and may be called on any thread.
QImage bodyPicture(const board::WholePart& whole, const QString& footprint, int size);

} // namespace bl::ui
