#include "planar/BoxIndex.h"

#include <algorithm>
#include <stdexcept>

namespace bl::planar {
namespace {

std::uint64_t squareOf(std::int64_t column, std::int64_t row) {
    return static_cast<std::uint64_t>(column) << 32 | static_cast<std::uint32_t>(row);
}
bool meet(const Bounds& a, const Bounds& b) {
    return a.low.x <= b.high.x && b.low.x <= a.high.x && a.low.y <= b.high.y && b.low.y <= a.high.y;
}

} // namespace

void BoxIndex::put(int key, const Bounds& box) {
    if (key < 0 || box.empty() || box.low.x < -kLimit || box.low.y < -kLimit || box.high.x > kLimit || box.high.y > kLimit) {
        throw std::invalid_argument("A box for the index is empty, or too far out.");
    }
    if (static_cast<std::size_t>(key) >= m_entries.size()) {
        m_entries.resize(static_cast<std::size_t>(key) + 1);
    }
    const Length size = std::max(box.high.x - box.low.x, box.high.y - box.low.y);
    int grid = 0;
    while (size > Length{1} << (kFinest + grid)) {
        ++grid;
    }
    const Point middle{box.low.x + (box.high.x - box.low.x) / 2, box.low.y + (box.high.y - box.low.y) / 2};
    const std::uint64_t square = squareOf(middle.x >> (kFinest + grid), middle.y >> (kFinest + grid));
    Entry& entry = m_entries[static_cast<std::size_t>(key)];
    if (entry.grid != grid || entry.square != square) {
        remove(key);
        m_grids[static_cast<std::size_t>(grid)][square].push_back(key);
    }
    entry = {box, grid, square};
}

void BoxIndex::remove(int key) {
    if (key < 0 || static_cast<std::size_t>(key) >= m_entries.size() || m_entries[static_cast<std::size_t>(key)].grid < 0) {
        return;
    }
    Entry& entry = m_entries[static_cast<std::size_t>(key)];
    auto& squares = m_grids[static_cast<std::size_t>(entry.grid)];
    const auto found = squares.find(entry.square);
    std::erase(found->second, key);
    if (found->second.empty()) {
        squares.erase(found);
    }
    entry = {};
}

void BoxIndex::clear() {
    for (auto& squares : m_grids) {
        squares.clear();
    }
    m_entries.clear();
}

std::vector<int> BoxIndex::meeting(const Bounds& room) const {
    std::vector<int> out;
    if (room.empty()) {
        return out;
    }
    const auto look = [&](const std::vector<int>& keys) {
        for (const int key : keys) {
            if (meet(m_entries[static_cast<std::size_t>(key)].box, room)) {
                out.push_back(key);
            }
        }
    };
    for (int grid = 0; grid < kGrids; ++grid) {
        const auto& squares = m_grids[static_cast<std::size_t>(grid)];
        if (squares.empty()) {
            continue;
        }
        const int shift = kFinest + grid;
        const Length half = (Length{1} << (shift - 1)) + 1; // the middle of an odd box is rounded
        const auto left = (room.low.x - half) >> shift, right = (room.high.x + half) >> shift;
        const auto bottom = (room.low.y - half) >> shift, top = (room.high.y + half) >> shift;
        if (static_cast<double>(right - left + 1) * static_cast<double>(top - bottom + 1) > static_cast<double>(squares.size())) {
            for (const auto& [square, keys] : squares) {
                look(keys);
            }
            continue;
        }
        for (auto column = left; column <= right; ++column) {
            for (auto row = bottom; row <= top; ++row) {
                if (const auto found = squares.find(squareOf(column, row)); found != squares.end()) {
                    look(found->second);
                }
            }
        }
    }
    std::ranges::sort(out);
    return out;
}

} // namespace bl::planar
