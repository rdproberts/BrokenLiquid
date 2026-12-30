#include "planar/Fill.h"
#include "planar/Pieces.h"

#include <algorithm>
#include <cmath>
#include <future>
#include <limits>
#include <stdexcept>
#include <thread>
#include <unordered_set>

namespace bl::planar {
namespace {

Bounds padded(Bounds b, Length r) {
    return {{std::max(-kLimit, b.low.x - r), std::max(-kLimit, b.low.y - r)},
            {std::min(kLimit, b.high.x + r), std::min(kLimit, b.high.y + r)}};
}

void checkLength(Length value) {
    if (value < 0 || value > 2 * kLimit) throw std::invalid_argument("Choose a non-negative length within the board.");
}

// Chords lie inside the circle. Allow the error of ADR 0016 and two grid
// crossings. For small disks even a single chord per quadrant suffices here.
Length outside(Length r) {
    return r + std::min<Length>(500, (r * 415 + 999) / 1000 + 2) + 2;
}

Area outline(const Shape& shape, Length gap, bool guard) {
    const auto grow = [&](Length r) { return guard ? outside(r + gap) : r + gap; };
    if (auto* disk = std::get_if<Circle>(&shape)) return Area::circle(disk->centre, grow(disk->radius));
    if (auto* line = std::get_if<Line>(&shape)) return Area::track(line->start, line->end, grow(line->halfWidth));
    if (auto* arc = std::get_if<Arc>(&shape)) {
        return Area::arcTrack(arc->centre, arc->start, arc->end, arc->clockwise, grow(arc->halfWidth));
    }
    const auto& area = std::get<Area>(shape);
    return gap ? area.offset(grow(0)) : area;
}

Length floored(Length n, Length d) { return n / d - (n % d < 0); } // d above zero
Point swapped(Point p) { return {p.y, p.x}; }

// Where an edge is when it is this far to the right: to the nearest nanometre, whichever way it runs.
Length heightAt(Point a, Point b, Length x) {
    if (b < a) std::swap(a, b);
    const Length width = b.x - a.x; // the products of two differences within the board fit
    return a.y + floored((x - a.x) * (b.y - a.y) + width / 2, width);
}

// The part of a ring in a box. Along the sides of the box it may run back and forth, which goes round nothing.
void clip(const Ring& ring, const Bounds& box, std::vector<Ring>& out) {
    Ring now = ring, next;
    for (const bool upright : {true, false}) {
        for (const bool low : {true, false}) {
            const Point corner = low ? box.low : box.high;
            const Length line = upright ? corner.x : corner.y;
            const auto within = [&](Point p) { return low ? (upright ? p.x : p.y) - line : line - (upright ? p.x : p.y); };
            next.clear();
            Point a = now.back();
            for (const Point b : now) {
                const Length before = within(a), after = within(b);
                if (before && after && (before < 0) != (after < 0)) {
                    next.push_back(upright ? Point{line, heightAt(a, b, line)} : Point{heightAt(swapped(a), swapped(b), line), line});
                }
                if (after >= 0) next.push_back(b);
                a = b;
            }
            now.swap(next);
            if (now.size() < 3) return;
        }
    }
    out.push_back(std::move(now));
}

// Cut the gaps between spokes. This way a spoke can never add copper over
// another pad's clearance, or beyond the edge of the board.
Area relieved(const Obstacle& pad, const Area& connection, Length radius) {
    checkLength(pad.spokeWidth);
    if (pad.count <= 0 || !pad.spokeWidth || !std::isfinite(pad.degrees)) {
        throw std::invalid_argument("Choose a spoke count, a positive width and an angle.");
    }
    const auto box = connection.bounds();
    const Point centre{(box.low.x + box.high.x) / 2, (box.low.y + box.high.y) / 2};
    const auto size = box.high - box.low;
    const Length reach = size.x / 2 + size.y / 2 + pad.clearance + pad.spokeWidth;
    std::vector<Area> bridges{connection};
    for (int i = 0; i < pad.count; ++i) {
        const auto end = centre + turned({reach, 0}, pad.degrees + 360.0 * i / pad.count);
        // Round half-width outwards by at most a grid cell. A spoke exactly at
        // the minimum otherwise shrinks to a line and vanishes in the opening.
        // One below the minimum would leave the pad without any connection.
        bridges.push_back(Area::track(centre, end, std::max(pad.spokeWidth / 2, radius) + 1));
    }
    return outline(pad.shape, pad.clearance, true).subtract(bridges).offset(radius);
}

} // namespace

Fill::Fill(Area region, FillRules rules) : m_rules(rules) {
    checkLength(rules.minWidth);
    if (!std::isfinite(rules.threshold) || rules.threshold < 0) {
        throw std::invalid_argument("Choose a non-negative island area.");
    }
    m_radius = (rules.minWidth + 1) / 2;
    m_beyond = m_radius + 2;
    m_step = std::max(16 * kPerMm, 4 * m_radius);
    const auto box = region.bounds();
    m_corner = box.low;
    m_centres = m_radius ? region.offset(-m_radius) : std::move(region);
    if (m_centres.empty()) return;
    fold(m_centres);
    // Fixed cuts keep the same grid crossings on a fresh fill and a refill.
    // Tile size only balances scheduling and the cost of clipping.
    const Point size{m_step, m_step}, more{m_beyond, m_beyond};
    for (Length y = box.low.y; y < box.high.y; y += m_step) {
        for (Length x = box.low.x; x < box.high.x; x += m_step) {
            const Bounds tile{{x, y}, {std::min(x + m_step, box.high.x), std::min(y + m_step, box.high.y)}};
            m_grid.put(static_cast<int>(m_tiles.size()), padded(tile, m_beyond));
            m_tiles.push_back({.box = tile, .frame = {tile.low - more, tile.low + size + more}});
        }
    }
    const int width = static_cast<int>((box.high.x - box.low.x + m_step - 1) / m_step);
    joined(0, width, 0, static_cast<int>(m_tiles.size()) / width, width);
}

// Four quarters are joined, each of which has been joined in the same way. What touches none of the seams that are left is
// ready, so there is little to join later on, and after a change only what lies above it.
int Fill::joined(int column, int columns, int row, int rows, int width) {
    if (columns == 1 && rows == 1) {
        return row * width + column;
    }
    const int left = (columns + 1) / 2, below = (rows + 1) / 2;
    Tile all;
    for (const auto& [y, height] : {std::pair(row, below), std::pair(row + below, rows - below)}) {
        for (const auto& [x, length] : {std::pair(column, left), std::pair(column + left, columns - left)}) {
            if (length > 0 && height > 0) all.of.push_back(joined(x, length, y, height, width));
        }
    }
    const int number = static_cast<int>(m_tiles.size());
    for (const int i : all.of) {
        Tile& one = m_tiles[static_cast<std::size_t>(i)];
        one.above = number;
        all.level = std::max(all.level, one.level + 1);
        all.box.add(one.box.low);
        all.box.add(one.box.high);
    }
    m_tiles.push_back(std::move(all));
    return number;
}

// Something long would be cut whole out of every tile it runs through, and its crossings with others far away found again
// in each. So a tile clips it, and for that it gets corners on the lines of all frames here, once: the tiles on both sides
// of a seam then see the very same edges, and what they fill meets there to the nanometre.
void Fill::fold(Area& area) const {
    std::vector<std::pair<Length, Point>> on; // the edge, by how far along
    for (Ring& ring : area.m_rings) {
        Ring folded;
        Point a = ring.back();
        for (const Point b : ring) {
            const Point way = b - a;
            on.clear();
            const auto lines = [&](Point from, Point to, Length corner, auto&& point) {
                const auto [low, high] = std::minmax(from.x, to.x);
                for (const Length first : {corner - m_beyond, corner + m_beyond}) {
                    for (Length x = first + (floored(low - first, m_step) + 1) * m_step; x < high; x += m_step) {
                        const Point p = point(x, heightAt(from, to, x));
                        on.emplace_back((p.x - a.x) * way.x + (p.y - a.y) * way.y, p);
                    }
                }
            };
            lines(a, b, m_corner.x, [](Length x, Length y) { return Point{x, y}; });
            lines(swapped(a), swapped(b), m_corner.y, [](Length y, Length x) { return Point{x, y}; });
            std::ranges::sort(on);
            for (const auto& [along, p] : on) folded.push_back(p);
            folded.push_back(b);
            a = b;
        }
        ring = std::move(folded);
    }
}

void Fill::mark(Bounds box) {
    for (int i : m_grid.meeting(box)) {
        for (; i >= 0; i = m_tiles[static_cast<size_t>(i)].above) m_tiles[static_cast<size_t>(i)].dirty = true;
    }
}

void Fill::remove(int key) {
    if (auto it = m_masks.find(key); it != m_masks.end()) {
        mark(it->second.box);
        m_index.remove(key);
        m_masks.erase(it);
    }
}

Fill::Mask Fill::maskOf(const Obstacle& obstacle) const {
    checkLength(obstacle.clearance);
    if (bounds(obstacle.shape).empty()) throw std::invalid_argument("Choose a copper shape.");
    Mask mask;
    if (obstacle.join != Join::Separate) {
        mask.connection = outline(obstacle.shape, 0, false);
    }
    if (obstacle.join == Join::Spokes) {
        mask.cut = relieved(obstacle, mask.connection, m_radius);
    } else if (obstacle.join == Join::Separate) {
        mask.cut = outline(obstacle.shape, obstacle.clearance + m_radius, true);
    }
    mask.box = mask.cutBox = mask.cut.bounds();
    if (!mask.connection.empty()) {
        const auto b = mask.connection.bounds();
        mask.box.add(b.low);
        mask.box.add(b.high);
    }
    fold(mask.cut);
    return mask;
}

void Fill::put(int key, Mask mask) {
    if (key < 0) throw std::invalid_argument("Choose a numbered copper shape.");
    remove(key);
    m_index.put(key, mask.box);
    mark(mask.box);
    m_masks.emplace(key, std::move(mask));
}

void Fill::pour(Tile& tile) const {
    // The possible centres of a disk of minimum width lie in the eroded board,
    // outside all the enlarged obstacles. Rolling it back out rounds the corners.
    const auto room = padded(tile.box, m_beyond);
    Area cuts;
    for (const auto id : m_index.meeting(room)) {
        const Mask& mask = m_masks.at(id);
        const auto& rings = mask.cut.m_rings;
        if (mask.cut.empty()) continue;
        if (tile.frame.contains(mask.cutBox.low) && tile.frame.contains(mask.cutBox.high)) {
            cuts.m_rings.insert(cuts.m_rings.end(), rings.begin(), rings.end());
        } else {
            for (const Ring& ring : rings) clip(ring, tile.frame, cuts.m_rings);
        }
    }
    auto centres = m_centres.intersect(Area::rectangle(room.low, room.high));
    if (!cuts.empty()) centres = centres.subtract(cuts);
    // Only what reaches the edge of the tile needs to be cut there.
    Area copper = centres.offset(m_radius), across;
    for (Ring& ring : copper.m_rings) {
        Bounds box;
        for (const Point p : ring) box.add(p);
        const bool isInside = box.low.x > tile.box.low.x && box.low.y > tile.box.low.y && box.high.x < tile.box.high.x && box.high.y < tile.box.high.y;
        (isInside ? tile.inside : across.m_rings).push_back(std::move(ring));
    }
    take(tile, across.intersect(Area::rectangle(tile.box.low, tile.box.high)));
}

// Only contours on the seam need another boolean operation. A hole entirely inside a tile, and any islands in it, are
// already final.
void Fill::take(Tile& tile, Area copper) {
    tile.edge = {};
    for (auto& ring : copper.m_rings) {
        const bool edge = std::ranges::any_of(ring, [&](Point p) {
            return p.x == tile.box.low.x || p.y == tile.box.low.y ||
                   p.x == tile.box.high.x || p.y == tile.box.high.y;
        });
        (edge ? tile.edge.m_rings : tile.inside).push_back(std::move(ring));
    }
}

Area Fill::islands(Area result) const {
    if (m_rules.islands == Islands::Keep || result.empty()) return result;
    const Pieces pieces(std::move(result));
    std::vector<char> kept(pieces.all().size(), 0);
    if (m_rules.islands == Islands::BelowArea) {
        for (std::size_t i = 0; i < kept.size(); ++i) kept[i] = pieces.all()[i].size >= m_rules.threshold;
    }
    // One connection keeps a piece, and there may be thousands of both. So each piece asks those near it until one does.
    std::unordered_set<int> asked; // about all pieces
    for (std::size_t i = 0; i < kept.size(); ++i) {
        if (kept[i]) continue;
        Bounds box;
        std::size_t corners = 0;
        for (const int ring : pieces.all()[i].rings) corners += pieces.area().rings()[static_cast<std::size_t>(ring)].size();
        for (const Point p : pieces.area().rings()[static_cast<std::size_t>(pieces.all()[i].rings.front())]) box.add(p);
        for (const int key : m_index.meeting(box)) {
            const Mask& mask = m_masks.at(key);
            if (mask.connection.empty() || asked.contains(key)) continue;
            if (corners < 400) {
                kept[i] = pieces.isTouching(static_cast<int>(i), mask.connection);
            } else {
                asked.insert(key);
                for (const int found : pieces.touching(mask.connection)) kept[static_cast<std::size_t>(found)] = 1;
            }
            if (kept[i]) break;
        }
    }
    return pieces.only(kept);
}

std::size_t Fill::next() {
    m_work.clear();
    int level = std::numeric_limits<int>::max();
    for (std::size_t i = 0; i < m_tiles.size(); ++i) {
        const Tile& tile = m_tiles[i];
        if (!tile.dirty || tile.level > level) continue;
        if (tile.level < level) m_work.clear();
        level = tile.level;
        m_work.push_back(i);
    }
    if (level == 0) m_changed = m_work.size();
    return m_work.size();
}

void Fill::part(std::size_t i) {
    Tile& tile = m_tiles[m_work[i]];
    tile.inside.clear();
    if (tile.of.empty()) {
        pour(tile);
    } else {
        std::vector<Area> parts;
        for (const int k : tile.of) parts.push_back(m_tiles[static_cast<std::size_t>(k)].edge);
        take(tile, Area::join(parts));
    }
    tile.dirty = false;
}

Area Fill::result() const {
    Area all;
    for (const auto& tile : m_tiles) {
        all.m_rings.insert(all.m_rings.end(), tile.inside.begin(), tile.inside.end());
    }
    if (!m_tiles.empty()) {
        const auto& last = m_tiles.back().edge.m_rings;
        all.m_rings.insert(all.m_rings.end(), last.begin(), last.end());
    }
    std::ranges::sort(all.m_rings);
    return islands(std::move(all));
}

Area Fill::calculate(unsigned threads, const std::atomic_bool* stop) {
    const auto isStopped = [stop] { return stop && stop->load(std::memory_order_relaxed); };
    m_changed = 0;
    while (const std::size_t parts = isStopped() ? 0 : next()) {
        std::atomic_size_t at{0};
        const auto worker = [&] {
            for (std::size_t i = at++; i < parts && !isStopped(); i = at++) part(i);
        };
        std::vector<std::future<void>> jobs;
        const auto count = std::min({threads, std::max(1u, std::thread::hardware_concurrency()), static_cast<unsigned>(parts)});
        for (unsigned i = 1; i < count; ++i) jobs.push_back(std::async(std::launch::async, worker));
        worker();
        for (auto& job : jobs) job.get();
    }
    return isStopped() ? Area() : result();
}

Area fill(Area region, std::span<const Obstacle> obstacles, FillRules rules, unsigned threads) {
    Fill model(std::move(region), rules);
    int id = 0;
    for (const auto& obstacle : obstacles) model.put(id++, obstacle);
    return model.calculate(threads);
}

} // namespace bl::planar
