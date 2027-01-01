// The names and values of the parts put in order: see arrangeLabels() in Marks.h.

#include "board/Filling.h"
#include "board/Marks.h"
#include "board/Parts.h"
#include "planar/BoxIndex.h"

#include <QObject>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace bl::board {
namespace {

using planar::Bounds;
using planar::turned;

Bounds grown(const Bounds& box, Length by) { return {box.low - Point{by, by}, box.high + Point{by, by}}; }
Bounds moved(const Bounds& box, Point by) { return {box.low + by, box.high + by}; }
void join(Bounds& box, const Bounds& more) {
    if (!more.empty()) box.add(more.low), box.add(more.high);
}
Point middleOf(const Bounds& box) { return {(box.low.x + box.high.x) / 2, (box.low.y + box.high.y) / 2}; }

// What the labels of one side keep away from.
struct Side {
    planar::BoxIndex things, rooms; // rooms: what each part covers, by its number
    int count = 0;

    void put(const Bounds& box) {
        if (!box.empty()) things.put(count++, box);
    }
};

struct Standing { // a part as the labels see it
    const Placement* placement = nullptr;
    Bounds room;
    bool isOurs = false; // its labels are put in order; of the others they stay where they are
};

constexpr int kRings = 5; // further away from a part nobody can tell whose label it is

// Places for the middle of a label of this size, the best first: in one ring round the part, or for the last one on it.
std::vector<Point> placesFor(const Bounds& room, Point size, Length gap, bool above, int ring) {
    const Point half{(room.high.x - room.low.x) / 2, (room.high.y - room.low.y) / 2}, own{size.x / 2, size.y / 2};
    const Length step = std::max<Length>(std::min(size.x, size.y) / 2, 1);
    std::vector<std::pair<double, Point>> found;
    const auto offer = [&](Point at) {
        const bool isPreferred = above ? at.y > 0 : at.y < 0;
        found.emplace_back(std::hypot(double(at.x), double(at.y)) + (isPreferred ? 0.0 : double(step)), middleOf(room) + at);
    };
    // Of a part with hundreds of pins every place along its sides is not needed.
    const auto along = [&](Length reach, auto&& f) {
        const Length pace = std::max(step, reach / 20);
        for (Length way = 0; way <= reach; way += pace) {
            f(way);
            if (way > 0) f(-way);
        }
    };
    if (ring == kRings) {
        if (own.x <= half.x && own.y <= half.y) {
            along(half.x - own.x, [&](Length x) { along(half.y - own.y, [&](Length y) { offer({x, y}); }); });
        }
    } else {
        const Point to = half + own + Point{gap + ring * step, gap + ring * step};
        along(to.x, [&](Length x) { offer({x, to.y}), offer({x, -to.y}); });
        along(to.y, [&](Length y) { offer({to.x, y}), offer({-to.x, y}); });
    }
    std::ranges::sort(found);
    std::vector<Point> places;
    std::ranges::transform(found, std::back_inserter(places), &std::pair<double, Point>::second);
    return places;
}

} // namespace

ArrangedLabels arrangeLabels(Design& d, const LabelStyle& style, const QSet<QUuid>& only) {
    if (style.height < 2 || style.height > kBoardLimit || style.width < 2 || style.width > style.height || !std::isfinite(style.angle)) {
        throw std::invalid_argument(QObject::tr("A label needs a height, and lines no thicker than that.").toStdString());
    }
    const Parts parts(d);
    double angle = turnOf(style.angle); // never upside down
    if (angle > 90.0 + 1e-6 && angle < 270.0 + 1e-6) angle = turnOf(angle + 180.0);

    std::array<Side, 2> sides;
    std::vector<Standing> all;
    const auto before = d.layout.placements;
    for (const Placement* p : before.sorted()) {
        if (!parts.footprint(*p)) continue;
        Standing now{p, {}, !p->locked && (only.isEmpty() || only.contains(p->id))};
        Placement bare = *p; // without the labels that will be elsewhere: these have no height
        if (now.isOurs) {
            bare.referenceText = PrintText{};
            if (style.values) bare.valueText = PrintText{};
        }
        for (const PlacedPad& pad : parts.pads(*p)) {
            const Bounds box = copperOf(pad.pad).bounds();
            join(now.room, box);
            join(now.room, holeOf(pad.pad).bounds());
            for (const bool bottom : {false, true}) {
                if (pad.pad.hole || pad.pad.bottom == bottom) {
                    const auto apart = d.rules.find(Rule::SilkToPad, {.layer = Layer{LayerKind::Silkscreen, bottom}});
                    sides[bottom].put(grown(box, std::max<Length>(0, (apart ? apart->value : 0) - style.width)));
                }
            }
        }
        for (const Print& print : parts.prints(bare)) {
            const auto* text = std::get_if<PrintText>(&print.shape);
            if (print.layer.kind != LayerKind::Silkscreen || (text && text->height == 0)) continue;
            const Bounds box = areaOf(print).bounds();
            sides[print.layer.bottom].put(box);
            if (!text) join(now.room, box);
        }
        for (const Point corner : parts.courtyard(*p)) now.room.add(corner);
        if (now.room.empty()) now.room.add(p->place.at);
        sides[p->place.bottom].rooms.put(static_cast<int>(all.size()), now.room);
        all.push_back(now);
    }
    for (const Drawing& item : d.layout.drawings) {
        if (item.print.layer.kind == LayerKind::Silkscreen) {
            sides[item.print.layer.bottom].put(areaOf(item.print).bounds());
        } else if (item.freeRing > 0) {
            sides[item.print.layer.bottom].put(grown(areaOf(item.print).bounds(), item.freeRing));
        }
    }
    for (const Via& via : d.layout.vias) {
        for (Side& side : sides) side.put(planar::Area::circle(via.at, via.hole / 2).bounds());
    }
    if (d.form.shape) {
        for (const BoardHole& hole : d.form.shape->holes) {
            for (Side& side : sides) side.put(planar::Area::track(hole.from, hole.to, hole.size / 2).bounds());
        }
    }
    const planar::Area board = boardOf(d);

    ArrangedLabels done;
    for (int number = 0; number < static_cast<int>(all.size()); ++number) {
        const Standing& now = all[static_cast<std::size_t>(number)];
        if (!now.isOurs) continue;
        Placement p = *now.placement;
        Side& side = sides[p.place.bottom];
        const Component* c = parts.component(p.component);
        const auto put = [&](const char* field, const QString& words, bool above, std::optional<PrintText>& to) {
            if (words.trimmed().isEmpty()) {
                to.reset();
                return true;
            }
            PrintText text{{}, words, style.height, style.width, turnOf(p.place.bottom ? -angle : angle), kPen};
            const Bounds ink = areaOf(Print{{LayerKind::Silkscreen, p.place.bottom}, text}).bounds(), box = grown(ink, style.width);
            const Point size = ink.high - ink.low;
            for (int ring = 0; ring <= kRings; ++ring) {
                for (const Point place : placesFor(now.room, size, 2 * style.width, above, ring)) {
                    const Point at = place - middleOf(ink);
                    const Bounds taken = moved(box, at);
                    if (!side.things.meeting(taken).empty()) continue;
                    const auto covered = side.rooms.meeting(taken); // it would be under a part
                    if (std::ranges::any_of(covered, [&](int other) { return ring < kRings || other != number; })) continue;
                    if (!board.empty() && !planar::Area::rectangle(taken.low, taken.high).subtract(board).empty()) continue;
                    side.put(moved(ink, at));
                    text.text = QLatin1String(field);
                    text.at = turned(at - p.place.at, -p.place.angle);
                    if (p.place.bottom) text.at.x = -text.at.x;
                    text.angle = turnOf(angle + (p.place.bottom ? p.place.angle : -p.place.angle));
                    to = text;
                    ++done.placed;
                    return true;
                }
            }
            return false;
        };
        const QString name = p.taken ? p.taken->reference : c ? referenceOf(d.circuit, *c, p.path) : QString();
        const bool hasName = put("{reference}", name, true, p.referenceText);
        const bool hasValue = !style.values || put("{value}", p.taken ? p.taken->value : c ? c->value : QString(), false, p.valueText);
        if (!hasName || !hasValue) {
            done.without << name;
            for (const Print& print : parts.prints(p)) { // what stays where it was is in the way of the next ones
                if (std::holds_alternative<PrintText>(print.shape) && print.layer.kind == LayerKind::Silkscreen) side.put(areaOf(print).bounds());
            }
        }
        d.layout.placements.put(std::move(p));
    }
    return done;
}

} // namespace bl::board
