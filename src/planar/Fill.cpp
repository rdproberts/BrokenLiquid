#include "planar/Fill.h"
#include "planar/Wide.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <future>
#include <stdexcept>
#include <thread>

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

double signedArea(const Ring& ring) {
    detail::Wide sum;
    auto a = ring.back();
    for (auto b : ring) {
        sum = sum + detail::product(a.x, b.y) - detail::product(a.y, b.x);
        a = b;
    }
    return sum.value() * 0.5;
}

} // namespace

Fill::Fill(Area region, FillRules rules) : m_rules(rules) {
    checkLength(rules.minWidth);
    if (!std::isfinite(rules.threshold) || rules.threshold < 0) {
        throw std::invalid_argument("Choose a non-negative island area.");
    }
    m_radius = (rules.minWidth + 1) / 2;
    const auto box = region.bounds();
    m_centres = m_radius ? region.offset(-m_radius) : std::move(region);
    if (m_centres.empty()) return;
    // Fixed cuts keep the same grid crossings on a fresh fill and a refill.
    // Tile size only balances scheduling and the cost of clipping.
    const Length step = std::max(16 * kPerMm, 4 * m_radius);
    for (Length y = box.low.y; y < box.high.y; y += step) {
        for (Length x = box.low.x; x < box.high.x; x += step) {
            const Bounds tile{{x, y}, {std::min(x + step, box.high.x), std::min(y + step, box.high.y)}};
            m_grid.put(static_cast<int>(m_tiles.size()), padded(tile, m_radius + 2));
            m_tiles.push_back({tile, {}, {}});
        }
    }
}

void Fill::mark(Bounds box) {
    for (int i : m_grid.meeting(box)) m_tiles[static_cast<size_t>(i)].dirty = true;
}

void Fill::remove(int key) {
    if (auto it = m_masks.find(key); it != m_masks.end()) {
        mark(it->second.box);
        m_index.remove(key);
        m_masks.erase(it);
    }
}

void Fill::put(int key, const Obstacle& obstacle) {
    checkLength(obstacle.clearance);
    if (key < 0 || bounds(obstacle.shape).empty()) throw std::invalid_argument("Choose a numbered copper shape.");
    Mask mask;
    if (obstacle.join != Join::Separate) {
        mask.connection = outline(obstacle.shape, 0, false);
    }
    if (obstacle.join == Join::Spokes) {
        mask.cut = relieved(obstacle, mask.connection, m_radius);
    } else if (obstacle.join == Join::Separate) {
        mask.cut = outline(obstacle.shape, obstacle.clearance + m_radius, true);
    }
    mask.box = mask.cut.bounds();
    if (!mask.connection.empty()) {
        const auto b = mask.connection.bounds();
        mask.box.add(b.low);
        mask.box.add(b.high);
    }
    remove(key);
    m_index.put(key, mask.box);
    mark(mask.box);
    m_masks.emplace(key, std::move(mask));
}

void Fill::pour(Tile& tile) const {
    // The possible centres of a disk of minimum width lie in the eroded board,
    // outside all the enlarged obstacles. Rolling it back out rounds the corners.
    const auto room = padded(tile.box, m_radius + 2);
    std::vector<Area> cuts;
    for (const auto id : m_index.meeting(room)) {
        const auto& cut = m_masks.at(id).cut;
        if (!cut.empty()) cuts.push_back(cut);
    }
    auto centres = m_centres.intersect(Area::rectangle(room.low, room.high));
    if (!cuts.empty()) centres = centres.subtract(cuts);
    auto copper = centres.offset(m_radius).intersect(Area::rectangle(tile.box.low, tile.box.high));

    // Only contours on the seam need another boolean operation. A hole
    // entirely inside a tile, and any islands in it, are already final.
    tile.inside.clear();
    tile.edge = {};
    for (auto& ring : copper.m_rings) {
        const bool edge = std::ranges::any_of(ring, [&](Point p) {
            return p.x == tile.box.low.x || p.y == tile.box.low.y ||
                   p.x == tile.box.high.x || p.y == tile.box.high.y;
        });
        (edge ? tile.edge.m_rings : tile.inside).push_back(std::move(ring));
    }
    tile.dirty = false;
}

Area Fill::islands(Area result) const {
    if (m_rules.islands == Islands::Keep || result.empty()) return result;
    struct Island {
        Area area;
        double outer;
    };
    std::vector<Island> pieces;
    BoxIndex index;
    for (auto& ring : result.m_rings) {
        const double size = signedArea(ring);
        if (size > 0) {
            auto& piece = pieces.emplace_back(Area{}, size);
            piece.area.m_rings.push_back(std::move(ring));
            index.put(static_cast<int>(pieces.size() - 1), piece.area.bounds());
        }
    }
    // A hole belongs to the smallest surrounding exterior. Keep its area out
    // of the island size, even when there is another island inside the hole.
    for (auto& ring : result.m_rings) {
        if (ring.empty()) continue;
        const auto p = ring.front();
        Island* owner = nullptr;
        for (int id : index.meeting({p, p})) {
            auto& piece = pieces[static_cast<size_t>(id)];
            if ((!owner || piece.outer < owner->outer) && piece.area.contains(p)) owner = &piece;
        }
        if (owner) owner->area.m_rings.push_back(std::move(ring));
    }
    Area kept;
    for (auto& piece : pieces) {
        auto& area = piece.area;
        bool keep = m_rules.islands == Islands::BelowArea && area.area() >= m_rules.threshold;
        if (!keep) {
            for (int id : m_index.meeting(area.bounds())) {
                const auto& pad = m_masks.at(id).connection;
                if (!pad.empty() && area.distance(pad) == 0) {
                    keep = true;
                    break;
                }
            }
        }
        if (keep) {
            for (auto& ring : area.m_rings) kept.m_rings.push_back(std::move(ring));
        }
    }
    std::ranges::sort(kept.m_rings);
    return kept;
}

Area Fill::calculate(unsigned threads) {
    std::vector<Tile*> work;
    for (auto& tile : m_tiles) {
        if (tile.dirty) work.push_back(&tile);
    }
    m_changed = work.size();
    std::atomic_size_t next{0};
    const auto worker = [&] {
        for (;;) {
            const auto i = next.fetch_add(1, std::memory_order_relaxed);
            if (i >= work.size()) return;
            pour(*work[i]);
        }
    };
    std::vector<std::future<void>> jobs;
    const auto count = std::min({threads, std::max(1u, std::thread::hardware_concurrency()),
                                 static_cast<unsigned>(work.size())});
    for (unsigned i = 1; i < count; ++i) jobs.push_back(std::async(std::launch::async, worker));
    worker();
    for (auto& job : jobs) job.get();
    std::vector<Area> edges;
    for (const auto& tile : m_tiles) {
        if (!tile.edge.empty()) edges.push_back(tile.edge);
    }
    Area result = Area::join(edges);
    for (const auto& tile : m_tiles) {
        result.m_rings.insert(result.m_rings.end(), tile.inside.begin(), tile.inside.end());
    }
    std::ranges::sort(result.m_rings);
    return islands(std::move(result));
}

Area fill(Area region, std::span<const Obstacle> obstacles, FillRules rules, unsigned threads) {
    Fill model(std::move(region), rules);
    int id = 0;
    for (const auto& obstacle : obstacles) model.put(id++, obstacle);
    return model.calculate(threads);
}

} // namespace bl::planar
