#pragma once

// The copper, the openings of the solder mask and the print of a board as thin flat shapes on both of its faces, in colours as
// they look on a real board. They come from the layout's own scene, are left open at holes, and end at the board's edge.

#include "board/LayoutScene.h"
#include "doc/BoardPrint.h"

#include <unordered_map>

namespace bl::board {

inline constexpr QColor kLaminate(0xb9, 0xa8, 0x6c), kFinishedCopper(0xd6, 0xae, 0x5c); // the bare board, and copper with its finish
inline constexpr QColor kOpenBore(0x26, 0x22, 0x1e);                                     // a hole too small to see through

QColor coveredCopper(const QColor& mask); // how copper looks under it
QColor coveredBore(const QColor& mask);   // and a small hole
planar::Area printArea(const Figure& figure);
void addFigure(const Figure& figure, planar::Triangles& out); // as it is, with nothing cut out of it

class SolidPrint {
public:
    // For the design as it is now. The shapes of what is as it was at the last call are used again.
    std::vector<doc::PrintLayer> layersOf(const Design& now);
    std::size_t made() const { return m_made; } // how many the last call had to work out

private:
    struct Made { // a figure of the scene without what is cut out of it, or only that part of it that others cover
        Figure figure;
        std::vector<Figure> cut, within;
        bool inBoard = false; // cut off at the edge
        planar::Triangles shape;
    };
    void take(Made wanted, int key, planar::Triangles& out);

    LayoutScene m_scene;
    planar::Area m_board; // without the holes
    std::unordered_map<int, Made> m_known, m_now; // by the number in the scene
    std::size_t m_made = 0;
};

} // namespace bl::board
