#include "board/PageLook.h"

#include "electrical/LineIndex.h"
#include "electrical/Symbol.h"

#include <numbers>

namespace bl::board {

using drawing::P2;
using electrical::Label;
using electrical::Point;

namespace {

constexpr double kText = 1.8, kHalf = 1.25; // mm: of the letters, and half as high as a flag
constexpr P2 kAlong[] = {{1, 0}, {0, 1}, {-1, 0}, {0, -1}}; // the way a name is written, by its turns

P2 mm(Point p) { return {planar::toMm(p.x), planar::toMm(p.y)}; }

double gapOf(const Label& label) { return electrical::isBus(label.text) ? 0.7 : 0.4; } // between the line and what stands on it

// Whether a line leads away from this place to the right (0), up, left or down.
bool leads(const electrical::LineIndex& lines, const QList<electrical::Line>& all, Point at, int turns) {
    bool any = false;
    lines.through(at, [&](int i) {
        for (const Point end : {all[i].from, all[i].to}) {
            const Point way = end - at;
            any |= turns == 0 ? way.x > 0 && way.y == 0
                 : turns == 1 ? way.y > 0 && way.x == 0
                 : turns == 2 ? way.x < 0 && way.y == 0
                              : way.y < 0 && way.x == 0;
        }
    });
    return any;
}

} // namespace

double lengthOf(const Label& label) { return drawing::textWidth(label.text, kText) + 0.8; }

std::vector<drawing::Item> itemsOf(const Label& label, bool goesOn) {
    const int turns = label.turns & 3;
    const bool upright = turns & 1, back = turns >= 2;
    const P2 at = mm(label.at), u = kAlong[turns], v = upright ? P2{-1, 0} : P2{0, 1}; // along and above the letters
    const double width = drawing::textWidth(label.text, kText), gap = gapOf(label);
    const auto place = [&](double along, double above) { return at + u * along + v * above; };
    std::vector<drawing::Item> out;
    const auto put = [&](auto shape) { out.push_back({drawing::Layer::Symbol, label.id, -1, std::move(shape)}); };
    drawing::Label text;
    text.text = label.text;
    text.height = kText;
    text.angle = upright ? std::numbers::pi / 2 : 0.0;
    text.align = back ? drawing::TextAlign::Right : drawing::TextAlign::Left;
    if (label.onPage && !label.port) {
        text.at = place(0.4, gap);
        put(std::move(text));
        return out;
    }
    std::vector<P2> frame;
    const auto edge = [&](double begin, double end, double low, double high) {
        frame.push_back(place(begin, high));
        frame.push_back(place(end, high));
        if (label.port) {
            frame.push_back(place(end + kHalf, (low + high) / 2));
        }
        frame.push_back(place(end, low));
    };
    frame.push_back(at);
    if (goesOn) {
        const double low = gap + 0.5, high = low + 2 * kHalf;
        edge(0.0, width + 1.4, low, high);
        frame.push_back(place(0.7, low));
        text.at = place(0.7, low + kHalf - kText / 2);
    } else {
        edge(kHalf, kHalf + width + 0.7, -kHalf, kHalf);
        frame.push_back(place(kHalf, -kHalf));
        text.at = place(kHalf + 0.2, -kText / 2);
    }
    frame.push_back(at);
    put(drawing::Curve2::polyline(std::move(frame)));
    put(std::move(text));
    return out;
}

std::vector<bool> goingOn(const electrical::Page& page) {
    std::vector<bool> out;
    if (page.labels.isEmpty()) {
        return out;
    }
    const electrical::LineIndex wires(page.lines, false), buses(page.lines, true);
    for (const Label& label : page.labels) {
        out.push_back(leads(electrical::isBus(label.text) ? buses : wires, page.lines, label.at, label.turns & 3));
    }
    return out;
}

std::vector<drawing::Item> labelsOf(const electrical::Page& page) {
    std::vector<drawing::Item> out;
    const std::vector<bool> goOn = goingOn(page);
    for (std::size_t i = 0; i < goOn.size(); ++i) {
        const auto items = itemsOf(page.labels.at(static_cast<qsizetype>(i)), goOn[i]);
        out.insert(out.end(), items.begin(), items.end());
    }
    return out;
}

FlagEnd flagEnd(const Label& label, bool goesOn) {
    const int turns = label.turns & 3;
    const bool upright = turns & 1;
    const P2 at = mm(label.at), u = kAlong[turns], v = upright ? P2{-1, 0} : P2{0, 1};
    const double width = drawing::textWidth(label.text, kText), point = label.port ? kHalf : 0.0;
    return {goesOn ? at + u * (width + 1.4 + point) + v * (gapOf(label) + 0.5 + kHalf) : at + u * (kHalf + width + 0.7 + point), turns};
}

int turnsFor(const electrical::Page& page, const Label& label, std::optional<electrical::Side> pin) {
    const electrical::LineIndex lines(page.lines, electrical::isBus(label.text));
    bool way[4];
    int count = 0, only = 0;
    for (int i = 0; i < 4; ++i) {
        way[i] = leads(lines, page.lines, label.at, i);
        count += way[i];
        only = way[i] ? i : only;
    }
    const bool flag = !label.onPage || label.port;
    if (count == 0 && pin) {
        return *pin == electrical::Side::Right ? 0 : *pin == electrical::Side::Top ? 1 : *pin == electrical::Side::Left ? 2 : 3;
    }
    if (count == 1) {
        return flag ? (only + 2) & 3 : only;
    }
    return !way[0] && !way[2] && (way[1] || way[3]) ? 1 : 0;
}

drawing::Label nameOf(const electrical::BlockUse& box, const electrical::BlockPin& pin) {
    const bool right = pin.at.x > 0 && pin.at.x >= box.size.x;
    return {.at = mm(box.at + pin.at) + P2{right ? -0.4 : 0.4, 0.4}, .text = pin.name, .height = electrical::kPinText,
            .align = right ? drawing::TextAlign::Right : drawing::TextAlign::Left};
}

} // namespace bl::board
