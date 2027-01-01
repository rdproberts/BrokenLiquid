#pragma once

// What is painted over a layout while tracks and vias are drawn or dragged: how they would be, and where they could go.

#include "board/CopperMarks.h"

namespace bl::board {

struct RouteDraft {
    std::vector<Track> tracks;
    std::vector<Via> vias;
    bool refused = false;         // as it is it will not be made
    std::optional<Point> end;     // what follows the pointer
    std::optional<Point> towards; // the nearest place that is still open
    QString text;                 // beside the end
};
// What breaks a rule is in the colour of alarm, as is all that is refused.
void paint(QPainter& p, const Window& window, const RouteDraft& draft, const QColor& alarm);

} // namespace bl::board
