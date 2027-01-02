#pragma once

// The layout of a design, filled into a scene. It follows the design's changes and touches only the shapes that differ. In the
// scene, tracks, vias, areas, drawings, keep-outs and the holes of the board have their own id, its edge and cut-outs that of
// their sketch, and everything a part has on the board has the id of its placement. Copper is in the group of its net.

#include "board/Continuity.h"
#include "board/LayoutLook.h"

namespace bl::board {

enum class LayoutKind { Track, Via, Part, Area, Drawing, KeepOut, Outline, Hole }; // the last two of the board itself

// What clicks and rectangles take.
struct LayoutFilter {
    bool tracks = true, vias = true, parts = true;
    bool areas = true; // of copper, and keep-outs
    bool texts = true; // and lines
    bool board = true; // its outline and its holes

    bool allows(LayoutKind kind) const;
    bool operator==(const LayoutFilter&) const = default;
};

// A name written on copper, where there is room for it.
struct CopperName {
    QString text;   // one line
    Point middle;
    double angle = 0.0;  // degrees, so that it is readable from the side the board is seen from
    Length height = 0;   // of a capital letter
};

enum class SnapKind { Nothing, Grid, Pad, End, Centre };
struct SnapTo {
    bool grid = true, pads = true, ends = true, centres = true;
    Length pitch = 500'000;
    Point origin; // a point of the grid
};
struct Snapped {
    Point at;
    SnapKind to = SnapKind::Nothing;
};

class LayoutScene {
public:
    Scene& scene() { return m_scene; }
    const Scene& scene() const { return m_scene; }
    const Design& design() const { return m_parts.design(); }
    const Parts& parts() const { return m_parts; }

    // Takes over how the design is now. The number of shapes that were made, changed or taken away.
    std::size_t follow(const Design& now);
    std::size_t setOpen(const std::vector<OpenLine>& lines); // the open connections, likewise
    // What an area has been filled with. Until then its outline is shown, and after an edit the copper of before.
    std::size_t setCopper(const QUuid& area, const planar::Area& copper);

    std::optional<LayoutKind> kindOf(const QUuid& id) const; // nothing: it is not on the board, or shows nothing

    // The net of the copper of this thing that lies there: of a part, the pad's.
    QUuid netAt(const QUuid& id, Point at, Length reach, const Look& look) const;
    int padAt(const QUuid& part, Point at, Length reach, const Look& look) const; // its place in the footprint; -1: none of its pads

    // Names of nets on tracks and pads, and numbers of pads, that are at least `smallest` pixels high in a view with this scale.
    std::vector<CopperName> names(const Bounds& seen, const Look& look, double pixelsPerMm, double smallest = 8.0) const;

    // The nearest thing of these kinds within reach on the visible layers, or else the nearest point of the grid.
    Snapped snap(Point at, Length reach, const Look& look, const SnapTo& to) const;

private:
    struct Tag { // of a shape
        LayoutKind kind = LayoutKind::Track;
        int pad = -1; // its index in the footprint
    };
    using Tagged = std::pair<Shape, Tag>;
    std::vector<Tagged> shapesOf(LayoutKind kind, const QUuid& id) const;
    std::size_t put(std::vector<int>& numbers, std::vector<Tagged> shapes);
    std::size_t put(LayoutKind kind, const QUuid& id);
    std::size_t putBase();
    bool isCorner(const QUuid& id, Point p) const; // and no end of a line across an area

    Scene m_scene;
    Parts m_parts;
    bool m_empty = true;
    QHash<QUuid, std::vector<int>> m_numbers;
    std::vector<Tag> m_tags; // by shape
    std::vector<int> m_base;
    QHash<QUuid, planar::Area> m_copper;
    QHash<QUuid, std::pair<std::vector<OpenLine>, std::vector<int>>> m_open; // by net
    planar::BoxIndex m_centres; // of arcs, by a shape of theirs
};

} // namespace bl::board
