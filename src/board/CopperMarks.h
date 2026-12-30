#pragma once

// What is painted over a layout for its copper areas: the boundary somebody is drawing or changing, which areas are out of
// date, and which pads have too few spokes.

#include "board/CopperFill.h"
#include "board/Scene.h"

#include <QPainter>

#include <functional>

namespace bl::board {

struct Window { // on a layout
    QRectF view; // pixels
    std::function<QPointF(Point)> pixel;
};

struct AreaDraft { // a boundary while a tool is at it
    std::vector<planar::Ring> rings; // as it would be
    std::vector<Point> way;          // one that is still open, up to the pointer
    QList<Point> corners;            // to take hold of
    QList<Point> middles;            // of the sides, likewise
    std::optional<Point> held;
    std::optional<Point> at;         // the text stands beside it
    QString text;
};
void paint(QPainter& p, const Window& window, const AreaDraft& draft);

// A text on a dark plate, as near above this pixel as it can be read whole.
void paintTag(QPainter& p, const Window& window, QPointF at, const QString& text, const QColor& colour);

class CopperMarks {
public:
    bool filling = false; // for so long that somebody wonders

    void follow(const Design& now); // works out again only what is different
    void paint(QPainter& p, const Window& window, const BoardDocument& document, const Look& look) const;

private:
    struct Boundary {
        CopperArea of;
        std::vector<planar::Ring> rings;
    };
    QHash<QUuid, Boundary> m_boundaries;
    std::shared_ptr<const FormShape> m_shape; // of the board
};

// What is wrong with an area, in a few words: "out of date". Empty: nothing.
QString troubleOf(const BoardDocument& document, const CopperArea& area, bool filling);

} // namespace bl::board
