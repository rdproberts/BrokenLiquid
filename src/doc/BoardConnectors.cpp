#include "doc/BoardConnectors.h"

#include "doc/PartModel.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <numbers>
#include <set>

namespace bl::doc {
namespace {

using Placement = BoardShape::Placement;
using Point = planar::Point;

constexpr double kStraight = 5.0;       // mm that a wire runs straight, as for a new connection point
constexpr double kReach = 1.5;          // mm a body must reach further over its pads on one side to be taken for a lying one
constexpr double kSameRow = 0.3;        // mm between pins of one row
constexpr double kMm = 1e-6;            // of a nanometre

double mm(int64_t nm) { return static_cast<double>(nm) * kMm; }

std::string small(std::string_view text) {
    std::string out(text);
    std::ranges::transform(out, out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

bool says(const std::string& text, std::initializer_list<std::string_view> words) {
    return std::ranges::any_of(words, [&](std::string_view word) { return text.find(word) != std::string::npos; });
}

struct Box {
    double x0 = 1e30, y0 = 1e30, x1 = -1e30, y1 = -1e30;
    void add(double x, double y) { x0 = std::min(x0, x), y0 = std::min(y0, y), x1 = std::max(x1, x), y1 = std::max(y1, y); }
};

Box padsOf(const Placement& part) {
    Box box;
    for (const auto& pin : part.pins) box.add(mm(pin.at.x), mm(pin.at.y));
    return box;
}

// How far it is from the body to the edge of the board, on each of its four sides.
double toEdge(const BoardShape& board, const Placement& part, BoardWay way) {
    const double x = way == BoardWay::Right ? mm(part.high.x) : way == BoardWay::Left ? mm(part.low.x) : 0.5 * (mm(part.low.x) + mm(part.high.x));
    const double y = way == BoardWay::Back ? mm(part.high.y) : way == BoardWay::Front ? mm(part.low.y) : 0.5 * (mm(part.low.y) + mm(part.high.y));
    const Point at = part.at + planar::turned({std::llround(x / kMm), std::llround((part.bottom ? -y : y) / kMm)}, part.angle);
    double nearest = 1e30;
    for (const auto& edge : board.outline) {
        const double ax = mm(edge.start.x), ay = mm(edge.start.y), dx = mm(edge.end.x) - ax, dy = mm(edge.end.y) - ay;
        const double length = dx * dx + dy * dy;
        const double t = length > 0.0 ? std::clamp(((mm(at.x) - ax) * dx + (mm(at.y) - ay) * dy) / length, 0.0, 1.0) : 0.0;
        nearest = std::min(nearest, std::hypot(ax + t * dx - mm(at.x), ay + t * dy - mm(at.y)));
    }
    return nearest;
}

constexpr std::array kSides{BoardWay::Right, BoardWay::Back, BoardWay::Left, BoardWay::Front};

// The side a lying connector opens to.
BoardWay openSide(const BoardShape& board, const Placement& part, const std::optional<BoardWay>& reaches) {
    if (reaches) return *reaches;
    return *std::ranges::min_element(kSides, {}, [&](BoardWay way) { return toEdge(board, part, way); });
}

gp_Dir dirOf(BoardWay way) {
    switch (way) {
    case BoardWay::Right: return gp::DX();
    case BoardWay::Back: return gp::DY();
    case BoardWay::Left: return gp::DX().Reversed();
    case BoardWay::Front: return gp::DY().Reversed();
    default: return gp::DZ();
    }
}

// Rows and columns from the places: pins that are level along `axis` have the same number, counted from the first pin on.
void count(std::vector<BuiltPin>& pins, const gp_Ax3& axes, int BuiltPin::*number, const gp_Dir& axis) {
    std::vector<std::pair<double, std::size_t>> sorted;
    for (std::size_t i = 0; i < pins.size(); ++i) {
        sorted.emplace_back(gp_Vec(axes.Location(), pins[i].at).Dot(axis), i);
    }
    std::ranges::sort(sorted);
    int level = 0;
    for (std::size_t i = 0; i < sorted.size(); ++i) {
        if (i > 0 && sorted[i].first - sorted[i - 1].first > kSameRow) ++level;
        pins[sorted[i].second].*number = level;
    }
}

// The point of a part whose body has none of its own, in the frame of its footprint.
BuiltConnection pointOf(const Placement& part, BoardWay way) {
    BuiltConnection made;
    made.straight = kStraight;
    const Box pads = padsOf(part);
    // The frame lies on the underside of the body. A body made from an outline is as high as the file says above the board.
    const double top = std::max(0.0, mm(part.profile.empty() ? part.height : part.height - part.offset));
    const gp_Dir out = dirOf(way);
    const bool lies = way != BoardWay::Up;
    // Up, squared to the rows: a single row lies across it.
    const gp_Dir up = lies ? gp::DZ() : pads.y1 - pads.y0 > pads.x1 - pads.x0 ? gp::DX() : gp::DY();
    const gp_Dir along = up.Crossed(out);
    std::set<std::string> numbers;
    std::vector<double> depths; // of the rows behind each other in a lying one, the front one first
    const auto depth = [&](const Point& at) { return mm(at.x) * out.X() + mm(at.y) * out.Y(); };
    if (lies) {
        for (const auto& pin : part.pins) depths.push_back(-depth(pin.at));
        std::ranges::sort(depths);
        depths.erase(std::unique(depths.begin(), depths.end(), [](double a, double b) { return b - a < kSameRow; }), depths.end());
    }
    const double face = way == BoardWay::Right ? mm(part.high.x) : way == BoardWay::Back ? mm(part.high.y)
                      : way == BoardWay::Left  ? -mm(part.low.x) : -mm(part.low.y);
    const auto place = [&](const Point& at) -> gp_Pnt {
        if (!lies) return {mm(at.x), mm(at.y), top};
        const auto row = std::ranges::find_if(depths, [&](double d) { return std::abs(d + depth(at)) < kSameRow; }) - depths.begin();
        const double height = top * (static_cast<double>(row) + 0.5) / static_cast<double>(std::max<std::size_t>(1, depths.size()));
        // On the face it opens to, in line with its pad.
        const gp_XYZ flat(mm(at.x), mm(at.y), 0.0);
        return gp_XYZ(flat - out.XYZ() * flat.Dot(out.XYZ()) + out.XYZ() * face + gp::DZ().XYZ() * height);
    };
    for (const auto& pin : part.pins) {
        if (numbers.insert(pin.number).second) { // the tabs that hold it are one pin
            made.pins.push_back({QString::fromStdString(pin.number), QString::fromStdString(pin.name), signalOf(pin), place(pin.at)});
        }
    }
    if (made.pins.empty()) {
        const Point middle{(part.low.x + part.high.x) / 2, (part.low.y + part.high.y) / 2};
        made.pins.push_back({{}, {}, {}, place(middle)});
    }
    made.axes = gp_Ax3(made.pins.front().at, out, along);
    count(made.pins, made.axes, &BuiltPin::row, up);
    count(made.pins, made.axes, &BuiltPin::column, along);
    return made;
}

// The signals of the board for the pins a body has itself: of the pad with its number, or else of the nearest one, as the pads of a
// footprint can be numbered in another way than the model it was made of.
void name(std::vector<BuiltPin>& pins, const Placement& part) {
    std::map<QString, const BoardShape::Pin*> byNumber;
    for (const auto& pin : part.pins) byNumber.emplace(QString::fromStdString(pin.number), &pin);
    const bool same = std::ranges::all_of(pins, [&](const BuiltPin& pin) { return byNumber.contains(pin.number); });
    for (BuiltPin& pin : pins) {
        const BoardShape::Pin* pad = nullptr;
        if (same) {
            pad = byNumber.at(pin.number);
        } else {
            double nearest = 1.0; // mm
            for (const auto& other : part.pins) {
                const double away = std::hypot(mm(other.at.x) - pin.at.X(), mm(other.at.y) - pin.at.Y());
                if (away < nearest) nearest = away, pad = &other;
            }
        }
        if (pad) {
            if (pin.name.isEmpty()) pin.name = QString::fromStdString(pad->name);
            pin.signal = signalOf(*pad);
        }
    }
}

} // namespace

std::optional<BoardWay> boardWay(std::string_view name) {
    const auto found = std::ranges::find(boardWayNames, name);
    return found == boardWayNames.end() ? std::nullopt : std::optional(static_cast<BoardWay>(found - boardWayNames.begin()));
}

bool isConnector(std::string_view reference, std::string_view kind) {
    const auto digit = std::ranges::find_if(reference, [](unsigned char c) { return std::isdigit(c) != 0; });
    const std::string prefix = small(reference.substr(0, static_cast<std::size_t>(digit - reference.begin())));
    if (digit != reference.end() && (prefix == "j" || prefix == "p" || prefix == "x" || prefix == "cn" || prefix == "con")) {
        return true;
    }
    return says(small(kind), {"connector", "pinheader", "pin_header", "pinsocket", "pin_socket", "terminalblock", "terminal_block"});
}

std::optional<BoardWay> wayOf(const BoardShape& board, const Placement& part) {
    const auto given = board.connectors.find(part.identity());
    if (given == board.connectors.end()) {
        if (!isConnector(part.reference, part.kind)) return {};
    } else if (given->second == BoardWay::No) {
        return {};
    } else if (given->second != BoardWay::Yes) {
        return given->second;
    }

    const std::string kind = small(part.kind);
    if (says(kind, {"vertical", "topentry", "top-entry", "top_entry", "upright"})) return BoardWay::Up;
    std::optional<BoardWay> reaches;
    if (!part.pins.empty()) {
        const Box pads = padsOf(part);
        const double x = mm(part.high.x) - pads.x1 - (pads.x0 - mm(part.low.x)), y = mm(part.high.y) - pads.y1 - (pads.y0 - mm(part.low.y));
        const bool across = std::abs(x) >= std::abs(y);
        const double most = across ? x : y;
        const double size = across ? mm(part.high.x - part.low.x) : mm(part.high.y - part.low.y);
        if (std::abs(most) > std::max(kReach, 0.2 * size)) {
            reaches = across ? (most > 0 ? BoardWay::Right : BoardWay::Left) : (most > 0 ? BoardWay::Back : BoardWay::Front);
        }
    }
    if (says(kind, {"horizontal", "rightangle", "right-angle", "right_angle", "angled", "sideentry", "side-entry", "side_entry"})) {
        return openSide(board, part, reaches);
    }
    return reaches.value_or(BoardWay::Up);
}

int sideOf(const Placement& part, BoardWay way) {
    int quarter = static_cast<int>(way) - static_cast<int>(BoardWay::Right);
    if (part.bottom) quarter = -quarter; // turned over about X
    return ((quarter + static_cast<int>(std::lround(part.angle / 90.0))) % 4 + 4) % 4;
}

BoardWay wayTo(const Placement& part, int side) {
    return *std::ranges::find_if(kSides, [&](BoardWay way) { return sideOf(part, way) == (side % 4 + 4) % 4; });
}

// A net nobody gave a name is called after one of its pins, and the name changes with the circuit: that says nothing. One of the
// first page has its path in front.
QString signalOf(const BoardShape::Pin& pin) {
    std::string_view name = pin.signal;
    if (name.starts_with("Net-(") || name.starts_with("unconnected-(")) return {};
    if (name.starts_with('/') && name.find('/', 1) == std::string_view::npos) name.remove_prefix(1);
    return QString::fromUtf8(name.data(), static_cast<qsizetype>(name.size()));
}

std::vector<BuiltConnection> boardConnections(const BoardShape& board, const QUuid& feature) {
    std::vector<BuiltConnection> all;
    for (const Placement& part : board.placements) {
        const QUuid id = boardPartId(feature, part.identity());
        const auto body = board.bodies.find(part.body);
        std::vector<BuiltConnection> own;
        if (body != board.bodies.end() && body->second->connections) {
            own = *body->second->connections;
            for (BuiltConnection& point : own) {
                point.id = QUuid::createUuidV5(id, point.id.toRfc4122());
                name(point.pins, part);
            }
        } else if (const auto way = wayOf(board, part)) {
            own.push_back(pointOf(part, *way));
            own.front().id = QUuid::createUuidV5(id, QByteArrayLiteral("connector"));
        }
        if (own.empty()) continue;
        const gp_Trsf pose = boardPose(part, mm(board.thickness));
        for (BuiltConnection& point : own) {
            point.owner = feature;
            point.part = id;
            point.name = QString::fromStdString(part.reference);
            point.axes.Transform(pose);
            for (BuiltPin& pin : point.pins) pin.at.Transform(pose);
            all.push_back(std::move(point));
        }
    }
    return all;
}

std::vector<BoardPin> boardPins(const BoardShape& board) {
    std::vector<BoardPin> all;
    for (const Placement& part : board.placements) {
        if (!wayOf(board, part)) continue;
        std::set<std::string> numbers;
        for (const auto& pin : part.pins) {
            if (numbers.insert(pin.number).second) {
                all.push_back({QString::fromStdString(part.identity() + "/" + pin.number), QString::fromStdString(part.reference + "." + pin.number),
                               QString::fromStdString(pin.name), signalOf(pin)});
            }
        }
    }
    return all;
}

} // namespace bl::doc
