#include "board/PlaceBeside.h"

#include "board/Filling.h"
#include "board/Parts.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>

namespace bl::board {
namespace {

using planar::Bounds;

// Our own choice: enough to see each part and its name, and to take hold of it.
constexpr Length kGrid = 500'000, kMargin = 1'000'000, kBetween = 5'000'000; // of places; between parts; between groups, and to the board
constexpr Length kLeastHeight = 100'000'000; // of a column of groups, where the board is lower
constexpr Length kFold = 40'000'000;         // a row that is longer goes on below, when it would be more than three times as long as high

Length down(Length x) { return x - ((x % kGrid) + kGrid) % kGrid; }
Length up(Length x) { return -down(-x); }

struct Cell { // the room of a part, with the margin round it
    Point page;    // where it is drawn
    Point low;     // from its corner to the place of the part, turned round
    Point size, at; // `at`: of its lower left corner in the group
    int part = 0;
};

// Puts the cells of a group next to each other, and says how large it is. The largest gap between them on the page is where the
// group is parted in two, and so on with each half: then nothing overlaps, and neighbours stay neighbours.
Point arrange(std::span<Cell> cells) {
    if (cells.size() == 1) {
        cells[0].at = {};
        return cells[0].size;
    }
    const auto sorted = [&](Length Point::*axis) {
        std::ranges::stable_sort(cells, {}, [&](const Cell& cell) { return cell.page.*axis; });
        std::pair<double, std::size_t> best{0.0, cells.size() / 2};
        for (std::size_t i = 1; i < cells.size(); ++i) {
            const double balance = 0.5 + static_cast<double>(std::min(i, cells.size() - i)) / static_cast<double>(cells.size());
            const double gap = static_cast<double>(cells[i].page.*axis - cells[i - 1].page.*axis) * balance;
            best = std::max(best, {gap, i}, [](const auto& a, const auto& b) { return a.first < b.first; });
        }
        return best;
    };
    const auto tall = sorted(&Point::y), wide = sorted(&Point::x);
    const bool across = wide.first >= tall.first; // the parting line is upright
    if (!across) {
        sorted(&Point::y);
    }
    const std::size_t half = across ? wide.second : tall.second;
    const std::span<Cell> first = cells.first(half), second = cells.subspan(half);
    const Point a = arrange(first), b = arrange(second);
    const Point beside{a.x + b.x, std::max(a.y, b.y)}, above{std::max(a.x, b.x), a.y + b.y};
    const auto isLong = [](Length longer, Length shorter) { return longer > kFold && longer > 3 * shorter; };
    const bool isBeside = across ? !isLong(beside.x, beside.y) || beside.x <= above.y : isLong(above.y, above.x) && beside.x < above.y;
    // What comes first is on the left, or above when a row goes on. A column goes on to the right, with its upper half first.
    const Point size = isBeside ? beside : above;
    const std::span<Cell> start = across ? first : second, rest = across ? second : first;
    const Point one = across ? a : b, other = across ? b : a;
    for (Cell& cell : start) {
        cell.at = cell.at + (isBeside ? Point{0, down((size.y - one.y) / 2)} : Point{0, size.y - one.y});
    }
    for (Cell& cell : rest) {
        cell.at = cell.at + (isBeside ? Point{one.x, down((size.y - other.y) / 2)} : Point{});
    }
    return size;
}

struct Box { // `u` away from the board, `v` along it
    Length u0 = 0, v0 = 0, u1 = 0, v1 = 0;
};
// One side of the board: how its places are told.
struct Side {
    Bounds board;
    int which = 0; // right, left, below, above

    Box from(const Bounds& b) const {
        switch (which) {
        case 0: return {b.low.x - board.high.x, b.low.y, b.high.x - board.high.x, b.high.y};
        case 1: return {board.low.x - b.high.x, b.low.y, board.low.x - b.low.x, b.high.y};
        case 2: return {board.low.y - b.high.y, -b.high.x, board.low.y - b.low.y, -b.low.x};
        default: return {b.low.y - board.high.y, -b.high.x, b.high.y - board.high.y, -b.low.x};
        }
    }
    Point low(const Box& b) const { // its lower left corner on the board
        switch (which) {
        case 0: return {board.high.x + b.u0, b.v0};
        case 1: return {board.low.x - b.u1, b.v0};
        case 2: return {-b.v1, board.low.y - b.u1};
        default: return {-b.v1, board.high.y + b.u0};
        }
    }
};

// How far what a part shows can be from its place at most. Quick, where its room takes a while because of the letters.
class Reach {
public:
    explicit Reach(const Parts& parts) : m_parts(parts) {}

    Bounds about(const Placement& p) {
        const Footprint* f = m_parts.footprint(p);
        if (!f) {
            return {};
        }
        auto it = m_known.find(f);
        if (it == m_known.end()) {
            it = m_known.insert(f, {});
            const auto put = [&](const Bounds& box) {
                if (!box.empty()) {
                    it->far = std::max({it->far, std::abs(box.low.x), std::abs(box.low.y), std::abs(box.high.x), std::abs(box.high.y)});
                }
            };
            for (const Pad& pad : f->pads) {
                put(copperOf(pad).bounds());
                put(holeOf(pad).bounds());
            }
            for (const Print& print : f->prints) {
                if (const auto* text = std::get_if<PrintText>(&print.shape)) {
                    put({text->at, text->at});
                    it->letter = std::max(it->letter, 2 * text->height + text->width);
                    it->letters = std::max(it->letters, text->text.size());
                } else {
                    put(areaOf(print).bounds());
                }
            }
            for (const Point& point : f->courtyard) {
                put({point, point});
            }
        }
        const qsizetype more = p.taken ? p.taken->reference.size() + p.taken->value.size() : 100;
        const Length far = 2 * it->far + it->letter * (it->letters + more); // twice, as it may be turned
        return {p.place.at - Point{far, far}, p.place.at + Point{far, far}};
    }

private:
    struct Known {
        Length far = 0, letter = 0;
        qsizetype letters = 0;
    };
    const Parts& m_parts;
    QHash<const Footprint*, Known> m_known;
};

// The boxes of all that is on the layout. Parts that are well inside `board` are left out: what is put beside it is not near them.
std::vector<Bounds> boxesOn(const Design& design, const Parts& parts, const Bounds& board) {
    std::vector<Bounds> all;
    const auto put = [&](const auto& points, Length more = 0) {
        Bounds box;
        for (const Point& p : points) {
            box.add(p);
        }
        if (!box.empty()) {
            all.push_back({box.low - Point{more, more}, box.high + Point{more, more}});
        }
    };
    const Layout& layout = design.layout;
    Reach reach(parts);
    for (const Placement& p : layout.placements) {
        if (const Bounds most = reach.about(p); !board.empty() && !most.empty() && board.contains(most.low) && board.contains(most.high)) {
            continue;
        }
        if (const Bounds box = parts.room(p); !box.empty()) {
            all.push_back(box);
        }
    }
    for (const Track& t : layout.tracks) {
        if (!t.over && board.contains(t.from) && board.contains(t.to)) {
            continue;
        }
        put(along(t), t.width / 2);
    }
    for (const Via& v : layout.vias) {
        put(std::array{v.at}, v.size / 2);
    }
    for (const CopperArea& a : layout.areas) {
        put(along(a.outline));
    }
    for (const Drawing& d : layout.drawings) {
        if (const planar::Area area = areaOf(d.print); !area.empty()) {
            all.push_back(area.bounds());
        }
    }
    for (const KeepOut& k : layout.keepOuts) {
        put(k.outline);
    }
    return all;
}

} // namespace

QUuid placementId(const PartUse& part) {
    QByteArray name = "placement";
    for (const QUuid& box : part.path) {
        name += box.toRfc4122();
    }
    return QUuid::createUuidV5(part.component->id, name);
}

std::vector<QUuid> placeBeside(Design& design, const std::vector<PartUse>& uses) {
    if (uses.empty()) {
        return {};
    }
    const Parts parts(design);
    const Point origin = design.layout.origin;

    // The parts of a page are a group, for each use of a block one of its own.
    QHash<QUuid, std::pair<int, Point>> drawn; // of a component: its first page, and where it is there
    const QList<Page>& pages = std::as_const(design.circuit).pages;
    for (int i = 0; i < pages.size(); ++i) {
        for (const electrical::PlacedSymbol& s : pages[i].symbols) {
            if (!drawn.contains(s.part)) {
                drawn.insert(s.part, {i, s.pose.at});
            }
        }
    }
    std::vector<Placement> fresh;
    std::vector<std::pair<std::pair<int, Path>, std::vector<Cell>>> groups; // in the order they are drawn
    for (const PartUse& use : uses) {
        Placement p{.id = placementId(use), .path = use.path, .component = use.component->id};
        const Bounds box = parts.room(p);
        if (box.empty()) {
            continue;
        }
        const auto [page, at] = drawn.value(use.component->id, {static_cast<int>(pages.size()), Point{}});
        const std::pair key{page, use.path};
        auto group = std::ranges::find(groups, key, [](const auto& g) { return g.first; });
        if (group == groups.end()) {
            groups.push_back({key, {}});
            group = groups.end() - 1;
        }
        const Point low{down(box.low.x - kMargin / 2), down(box.low.y - kMargin / 2)}, high{up(box.high.x + kMargin / 2), up(box.high.y + kMargin / 2)};
        group->second.push_back({at, low, high - low, {}, static_cast<int>(fresh.size())});
        fresh.push_back(std::move(p));
    }

    // From here on all places are seen from the origin of the layout, so that they are whole steps of the grid from there.
    Bounds board = boardOf(design).bounds();
    std::vector<Bounds> there = boxesOn(design, parts, board);
    for (Bounds& box : there) {
        box = {box.low - origin, box.high - origin};
    }
    const bool isEmpty = board.empty() && there.empty();
    if (!board.empty()) {
        board = {board.low - origin, board.high - origin};
    }
    if (board.empty()) {
        for (const Bounds& box : there) {
            board.add(box.low);
            board.add(box.high);
        }
    }
    if (isEmpty) {
        board.low = {-kBetween, 0}; // so that the first one begins at the origin
        board.high = {-kBetween, kLeastHeight};
    }
    board = {{down(board.low.x), down(board.low.y)}, {up(board.high.x), up(board.high.y)}};

    std::array<std::vector<Box>, 4> taken;
    for (int s = 0; s < 4; ++s) {
        for (const Bounds& box : there) {
            if (const Box b = Side{board, s}.from(box); b.u1 > 0) {
                taken[s].push_back(b);
            }
        }
    }
    const auto fits = [](Length from, Length size) { return std::abs(from) <= kBoardLimit && std::abs(from + size) <= kBoardLimit; };
    std::vector<std::pair<std::size_t, Point>> found; // the corner of a group
    for (std::size_t g = 0; g < groups.size(); ++g) {
        const Point size = arrange(groups[g].second);
        for (int s = 0; s < 4; ++s) {
            const Side side{board, s};
            const Box edge = side.from(board);
            const Length u = s < 2 ? size.x : size.y, v = s < 2 ? size.y : size.x;
            const Length top = edge.v1, bottom = std::min(edge.v0, top - kLeastHeight);
            std::set<Length> columns{kBetween};
            for (const Box& b : taken[s]) {
                columns.insert(up(b.u1) + kBetween);
            }
            std::optional<Box> free;
            for (const Length u0 : columns) {
                Box box{u0, top - v, u0 + u, top};
                const Point low = side.low(box) + origin;
                if ((s < 2 && !fits(low.x, size.x)) || (s >= 2 && !fits(low.y, size.y))) {
                    break; // further out there is no room either
                }
                while (!free && (box.v0 >= bottom || box.v1 == top)) {
                    const auto in = std::ranges::find_if(taken[s], [&](const Box& b) {
                        return b.u0 < box.u1 + kBetween && b.u1 > box.u0 - kBetween && b.v0 < box.v1 + kBetween && b.v1 > box.v0 - kBetween;
                    });
                    if (in == taken[s].end()) {
                        free = box;
                    } else {
                        box.v1 = down(in->v0) - kBetween;
                        box.v0 = box.v1 - v;
                    }
                }
                if (free) {
                    break;
                }
            }
            const Point low = free ? side.low(*free) : Point{};
            if (free && fits(low.x + origin.x, size.x) && fits(low.y + origin.y, size.y)) {
                found.emplace_back(g, low);
                for (int other = 0; other < 4; ++other) {
                    if (const Box b = Side{board, other}.from({low, low + size}); b.u1 > 0) {
                        taken[other].push_back(b);
                    }
                }
                break;
            }
        }
    }
    Length lift = 0;
    if (isEmpty && !found.empty()) { // nothing says how high to begin, so what is lowest stands on the origin
        lift = -std::ranges::min(found, {}, [](const auto& f) { return f.second.y; }).second.y;
    }
    std::vector<QUuid> placed;
    for (const auto& [group, low] : found) {
        for (const Cell& cell : groups[group].second) {
            Placement& p = fresh[static_cast<std::size_t>(cell.part)];
            p.place.at = origin + low + cell.at - cell.low + Point{0, lift};
            placed.push_back(p.id);
            design.layout.placements.put(std::move(p));
        }
    }
    return placed;
}

} // namespace bl::board
