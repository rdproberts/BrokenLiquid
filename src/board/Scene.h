#pragma once

// What a view of a board shows: shapes on layers. Each belongs to something that is picked and selected as a whole (a track,
// a part) and may belong to a group (a net). The scene keeps the lists for the graphics card up to date, finds what lies at a
// place, and holds what is lit up. It knows nothing of designs: its owner fills it.

#include "board/DisplayList.h"
#include "planar/BoxIndex.h"

#include <QColor>
#include <QHash>
#include <QList>
#include <QPointF>
#include <QSet>
#include <QUuid>

#include <optional>
#include <variant>

namespace bl::board {

using planar::Bounds;
using planar::Length;
using planar::Point;

// --- shapes --------------------------------------------------------------------------------------------

struct Stroke { // round at both ends; both the same: a disc
    Point from, to;
    Length width = 0;
    bool operator==(const Stroke&) const = default;
};
struct Bend { // an arc, round at both ends
    Point centre, start;
    double sweep = 0.0; // radians, counter-clockwise; a whole turn is a circle
    Length width = 0;
    bool operator==(const Bend&) const = default;
};
struct Rounded { // a box round `centre`, turned counter-clockwise by radians
    Point centre, size;
    Length corner = 0;
    double angle = 0.0;
    bool operator==(const Rounded&) const = default;
};
struct Filled { // rings, filled where a line from outside crosses an odd number of them: holes stay open
    std::vector<std::vector<Point>> rings;
    bool operator==(const Filled&) const = default;
};
using Figure = std::variant<Stroke, Bend, Rounded, Filled>;

double distanceTo(const Figure& figure, Point at); // nm; 0 inside
Bounds boundsOf(const Figure& figure);

struct Shape {
    QUuid id;    // null: is never picked
    QUuid group; // null: none
    int layer = 0;
    Figure figure;
};

// --- how it is shown -----------------------------------------------------------------------------------

struct LayerLook {
    int layer = 0;
    QColor colour;
    double opacity = 1.0;
    bool visible = true;
    // Below and Above stay behind and before all others, from whichever side the board is seen, and are never dimmed.
    enum class Place { Below, Between, Above } place = Place::Between;
};

struct LayerPaint {
    int layer = 0;
    QColor colour;
    double opacity = 1.0;
};

enum Mark { Lit = 1, Pointed = 2, Selected = 4 }; // Pointed: under the pointer

struct Look {
    QList<LayerLook> layers;   // as they are seen from above, the nearest first
    std::optional<int> active; // the one being worked on, before the others
    double others = 1.0;       // of the opacity of the others while one is active
    double unlit = 0.25;       // of the opacity of what is not lit up, while something is
    bool fromBelow = false;    // the board mirrored, and its layers the other way round
    QColor background{18, 24, 33}, grid{120, 135, 150, 150};
    Point gridAt; // one of the points of the grid
    // Mixed into the colour of the layer, as much as they are opaque. What has a mark is never see-through.
    QColor lit{255, 255, 255, 110}, pointed{255, 255, 255, 90}, selected{255, 225, 90, 235};

    QColor marked(QColor layer, int marks) const;
    std::vector<int> frontToBack() const; // those that can be seen
};

struct Camera {
    QPointF centre;         // mm
    double pixelsPerMm = 1; // device pixels
    bool mirrored = false;  // left and right
};

// --- the scene ----------------------------------------------------------------------------------------

class Scene {
public:
    Scene();
    Scene(const Scene&) = delete;
    Scene& operator=(const Scene&) = delete;

    int add(Shape shape); // its number, which stays until it is removed
    void replace(int number, Shape shape);
    void remove(int number);
    void clear();

    const Shape& shape(int number) const { return m_shapes[static_cast<size_t>(number)]->shape; }
    std::vector<int> of(const QUuid& idOrGroup) const; // the numbers of its shapes
    bool contains(const QUuid& id) const { return m_byId.contains(id); }
    size_t size() const { return m_count; }
    Bounds bounds() const; // of everything

    // From now on these ids and groups have the mark, and no others.
    void mark(Mark mark, const QSet<QUuid>& ids);
    bool anyLit() const { return !m_marked[0].isEmpty(); }

    // The shapes within reach of a place on these layers: first those that lie under it, by the order of the layers and the
    // smallest first, then those beside it, the nearest first.
    std::vector<int> at(Point place, Length reach, std::span<const int> frontToBack) const;
    // What has something on these layers, and all of that within the box.
    std::vector<QUuid> inside(const Bounds& box, std::span<const int> layers) const;
    std::vector<int> meeting(const Bounds& box) const { return m_index.meeting(box); }

    std::vector<LayerPaint> backToFront(const Look& look) const;
    const DisplayLayers& lists() const { return m_lists; }
    int marksOf(int number) const;
    std::uint64_t serial() const { return m_serial; } // no two scenes have the same: for those that keep copies

private:
    struct Kept {
        Shape shape;
        double size = 0.0; // of the area it covers, about
        size_t first = 0, count = 0; // its instances
    };
    struct Places { // of a list that nothing uses any more, by how many are in a row
        std::map<size_t, std::vector<size_t>> free;
        size_t count = 0;
    };
    void show(int number);
    void hide(int number);
    void tidy(int layer);
    void join(int number);
    void leave(int number);
    void setMarks(int number);

    std::vector<std::optional<Kept>> m_shapes;
    std::vector<int> m_free;
    size_t m_count = 0;
    QHash<QUuid, std::vector<int>> m_byId, m_byGroup;
    std::array<QSet<QUuid>, 3> m_marked;
    planar::BoxIndex m_index;
    DisplayLayers m_lists;
    std::map<int, Places> m_places;
    std::vector<Instance> m_made;
    std::uint64_t m_serial;
};

} // namespace bl::board
