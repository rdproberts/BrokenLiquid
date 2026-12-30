#pragma once

// Small pictures of what a component is made of: its symbol, its footprint and its 3D body.

#include "board/Component.h"
#include "electrical/Symbol.h"

#include <QImage>
#include <QWidget>

class QPainter;

namespace bl::ui {

class PartPictures : public QWidget {
public:
    explicit PartPictures(QWidget* parent) : QWidget(parent) { setMinimumSize(420, 190); }

    std::shared_ptr<const electrical::Symbol> symbol;
    std::shared_ptr<const board::Footprint> footprint;
    electrical::SymbolStyle style = electrical::SymbolStyle::Iec;
    QImage body;
    bool drawing = false; // the body, just now

    int bodySize() const { return static_cast<int>(std::min(width() / 3 - 12, height() - 28) * devicePixelRatioF()); }

protected:
    void paintEvent(QPaintEvent*) override;
};

// Paints all units of a symbol side by side in `box`, as large as they fit. `ink`: of lines and texts.
void paintSymbol(QPainter& painter, const QRectF& box, const electrical::Symbol& symbol, electrical::SymbolStyle style, const QColor& ink);
// The top of a footprint on a piece of board, with the numbers of its pads.
void paintFootprint(QPainter& painter, const QRectF& box, const board::Footprint& footprint);
// Its body seen from the side and above, `size` pixels square. Null when it has none, or none that can be shown. It takes a
// moment, and may be called on any thread.
QImage bodyPicture(const board::WholePart& whole, const QString& footprint, int size);

} // namespace bl::ui
