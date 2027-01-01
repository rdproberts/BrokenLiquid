#include "board/HandRoute.h"

#include "board/BoardDocument.h"

#include <QObject>

#include <algorithm>
#include <cmath>
#include <map>
#include <numbers>
#include <set>

namespace bl::board {

double lengthOf(Point way) {
    return std::hypot(double(way.x), double(way.y));
}

namespace {

Point scaled(Point p, double scale) {
    return {std::llround(double(p.x) * scale), std::llround(double(p.y) * scale)};
}
double cross(Point a, Point b) {
    return double(a.x) * double(b.y) - double(a.y) * double(b.x);
}
bool inside(Point p) {
    return std::max(std::abs(p.x), std::abs(p.y)) <= kBoardLimit;
}

// Our own construction (ELECTRICAL.md 5.9). The equal part of both coordinates is the diagonal, the rest lies along one axis.
// A round corner takes half of the shorter of the two pieces: how it looks, and no limit of a maker.
std::vector<Track> path(Track t, PathStyle style, bool first) {
    std::vector<Track> out;
    const Point begin = t.from, end = t.to;
    const auto add = [&](Point p, std::optional<Point> over = {}) {
        if (t.from == p)
            return;
        t.id = QUuid::createUuid();
        t.to = p;
        t.over = over;
        out.push_back(t);
        t.from = p;
    };
    const auto d = end - begin;
    const auto m = std::min(std::abs(d.x), std::abs(d.y));
    const Point diagonal{d.x < 0 ? -m : m, d.y < 0 ? -m : m};
    const Point corner = first ? begin + diagonal : end - diagonal;
    if (style == PathStyle::Direct || corner == end || corner == begin) {
        add(end, t.over);
        return out;
    }
    const double trim = std::min(lengthOf(corner - begin), lengthOf(end - corner)) / 2;
    if (const auto bend = style == PathStyle::Rounded ? roundCorner(t, begin, corner, end, trim) : std::nullopt) {
        add(bend->from);
        add(bend->to, bend->over);
    } else {
        add(corner);
    }
    add(end);
    return out;
}

Point arcPoint(const Track& t, const TrackArc& arc, double fraction) {
    return arc.centre + planar::turned(t.from - arc.centre, arc.sweep * fraction * 180 / std::numbers::pi);
}

// A prefix of a clear arc is clear too. Keep only checked candidates as
// rounding the three points to nanometres can change the circle slightly.
std::optional<Track> arcPrefix(const Track& t, const Check& check) {
    std::optional<Track> best;
    const auto arc = bendOf(t);
    if (!arc)
        return {};
    double lo = 0, hi = 1;
    for (int i = 0; i < 31; ++i) {
        const auto f = (lo + hi) / 2;
        auto trial = t;
        trial.to = arcPoint(t, *arc, f);
        trial.over = arcPoint(t, *arc, f / 2);
        if (trial.to != trial.from && isOnBoard(trial) && check.of(trial).empty()) {
            lo = f;
            best = trial;
        } else
            hi = f;
    }
    return best;
}

bool locked(const Layout& layout, QUuid id) {
    if (const auto* t = layout.tracks.find(id))
        return t->locked;
    if (const auto* v = layout.vias.find(id))
        return v->locked;
    return false;
}

Piece copper(const Layout& layout, QUuid id) {
    return {layout.vias.find(id) ? Piece::Kind::Via : Piece::Kind::Track, id};
}

// What hangs together with what is changed, one set for each. Two different breaks can leave the count of open lines as it was,
// so the sets themselves are compared.
std::vector<std::vector<Piece>> joinedWith(const Continuity& continuity, const Layout& layout, const RouteEdit& edit) {
    QSet<QUuid> changed = edit.remove;
    for (const auto& t : edit.tracks)
        if (layout.tracks.contains(t.id))
            changed.insert(t.id);
    for (const auto& v : edit.vias)
        if (layout.vias.contains(v.id))
            changed.insert(v.id);
    std::vector<std::vector<Piece>> sets;
    while (!changed.empty()) {
        const auto id = *changed.begin();
        changed.remove(id);
        auto joined = continuity.joined(copper(layout, id));
        for (const auto& piece : joined)
            changed.remove(piece.id);
        std::erase_if(joined, [&](const Piece& piece) { return edit.remove.contains(piece.id); });
        if (joined.size() > 1)
            sets.push_back(std::move(joined));
    }
    return sets;
}

bool isBroken(const Continuity& now, const std::vector<std::vector<Piece>>& sets) {
    return std::ranges::any_of(sets, [&](const std::vector<Piece>& joined) {
        const auto next = now.joined(joined.front());
        return !std::ranges::includes(next, joined);
    });
}

bool isSame(const Breach& a, const Breach& b) { // but for how near it is
    return a.rule == b.rule && a.other == b.other;
}

struct Node {
    Point at;
    Layer layer;
    auto operator<=>(const Node&) const = default;
};

// A junction is an endpoint shared by the drawn pieces. Vias link the
// layer nodes at that position. Keep pads as stops when trimming a branch.
struct Network {
    explicit Network(const Design& design, QUuid net) {
        for (const auto& t : design.layout.tracks)
            if (t.net == net) {
                add(t.id, {t.from, t.layer});
                add(t.id, {t.to, t.layer});
            }
        const auto layers = copperLayers(design.layout.stack);
        for (const auto& v : design.layout.vias)
            if (v.net == net)
                for (const auto layer : layers)
                    add(v.id, {v.at, layer});
        Parts parts(design);
        for (const auto& part : design.layout.placements)
            for (const auto& pad : parts.pads(part))
                if (pad.net == net)
                    for (const auto layer : layers)
                        if (pad.pad.hole || (!layer.inner && layer.bottom == pad.pad.bottom))
                            pads.insert({pad.pad.at, layer});
    }
    void add(QUuid id, Node node) {
        pieces[node].push_back(id);
        ends[id].push_back(node);
    }
    std::map<Node, std::vector<QUuid>> pieces;
    std::map<QUuid, std::vector<Node>> ends;
    std::set<Node> pads;
};

} // namespace

bool goesOn(Point from, Point through, Point to) {
    const Point way = to - from, half = through - from;
    const double length = lengthOf(way), along = double(half.x) * double(way.x) + double(half.y) * double(way.y);
    return length > 0 && along > 0 && along < length * length && std::abs(cross(half, way)) <= 1.5 * length;
}

// Equal distances off both legs; the centre is where the normals of their ends meet.
std::optional<Track> roundCorner(Track t, Point from, Point corner, Point to, double trim) {
    const Point a = corner - from, b = to - corner;
    const double before = lengthOf(a), after = lengthOf(b);
    if (trim < 10 || trim > before + 1 || trim > after + 1 || std::abs(cross(a, b)) < 1e-4 * before * after)
        return {};
    t.from = corner - scaled(a, trim / before);
    t.to = corner + scaled(b, trim / after);
    const Point u{-a.y, a.x}, v{-b.y, b.x};
    const Point centre = t.from + scaled(u, cross(t.to - t.from, v) / cross(u, v));
    const Point bisector = (t.from - centre) + (t.to - centre);
    if (lengthOf(bisector) < 1)
        return {};
    t.over = centre + scaled(bisector, lengthOf(t.from - centre) / lengthOf(bisector));
    return bendOf(t) ? std::optional(t) : std::nullopt;
}

QString reasonOf(const Breach& b, BoardUnit unit) {
    const QString limit = shown(b.limit, unit);
    if (!b.rule)
        return QObject::tr("Nothing may go in there: a keep-out or another part.");
    switch (*b.rule) {
    case Rule::Clearance:
    case Rule::PadClearance:
    case Rule::PadTrack:
        return QObject::tr("It has to stay %1 away from other copper.").arg(limit);
    case Rule::HoleClearance:
        return QObject::tr("It has to stay %1 away from holes.").arg(limit);
    case Rule::HoleSpacing:
    case Rule::ViaSpacing:
        return QObject::tr("Holes have to be %1 apart.").arg(limit);
    case Rule::Edge:
        return QObject::tr("It has to stay %1 away from the edge of the board.").arg(limit);
    case Rule::TrackMin:
        return QObject::tr("Tracks have to be %1 wide or more here.").arg(limit);
    case Rule::TrackMax:
        return QObject::tr("Tracks have to be %1 wide or less here.").arg(limit);
    case Rule::ViaDiameterMin:
        return QObject::tr("Vias have to be %1 wide or more here.").arg(limit);
    case Rule::ViaHoleMin:
    case Rule::HoleMin:
        return QObject::tr("Holes have to be %1 wide or more here.").arg(limit);
    case Rule::HoleMax:
        return QObject::tr("Holes have to be %1 wide or less here.").arg(limit);
    case Rule::ViaRing:
    case Rule::Ring:
        return QObject::tr("%1 of copper have to be left round the hole.").arg(limit);
    default:
        return QObject::tr("A rule of the board says no: %1, %2.").arg(QString::fromLatin1(keyOf(*b.rule)), limit);
    }
}

RouteStroke stroke(const Check& check, Track track, PathStyle style, bool diagonalFirst, bool enforce) {
    RouteStroke result{.end = track.from};
    for (auto t : path(track, style, diagonalFirst)) {
        if (!isOnBoard(t)) {
            result.outside = true;
            break;
        }
        const auto issues = check.of(t);
        if (!issues.empty()) {
            if (!result.by)
                result.by = issues.front();
            if (enforce) {
                if (t.over) {
                    auto prefix = arcPrefix(t, check);
                    if (!prefix)
                        break;
                    t = *prefix;
                } else {
                    t.to = check.reach(t).at;
                    if (t.to == t.from || !check.of(t).empty())
                        break;
                }
            } else
                t.overrideRule = true;
        }
        result.tracks.push_back(t);
        result.end = t.to;
        if (enforce && result.by)
            break;
    }
    return result;
}

void RouteEdit::apply(Design& d) const {
    if (!problem.isEmpty())
        return;
    for (const auto& id : remove) {
        d.layout.tracks.remove(id);
        d.layout.vias.remove(id);
    }
    for (const auto& t : tracks)
        d.layout.tracks.put(t);
    for (const auto& v : vias)
        d.layout.vias.put(v);
}

// Make a real junction when a route ends on the middle of a straight piece.
// Keep the old id on the first half. Projection to whole nanometres can
// move a point off the line by at most a nanometre.
static QHash<QUuid, QUuid> splitAtEnds(const Layout& layout, RouteEdit& change) { // the new pieces, and what they are cut from
    QHash<QUuid, QUuid> from;
    QSet<QUuid> ignore = change.remove;
    std::map<std::pair<QUuid, Layer>, std::set<Point>> points;
    for (const auto& t : change.tracks) {
        ignore.insert(t.id);
        if (layout.tracks.find(t.id))
            continue;
        auto& ends = points[{t.net, t.layer}];
        ends.insert(t.from);
        ends.insert(t.to);
    }
    for (const auto& v : change.vias)
        for (const auto l : copperLayers(layout.stack))
            points[{v.net, l}].insert(v.at);
    if (points.empty())
        return from;
    for (const auto& t : layout.tracks) {
        if (t.over || t.locked || ignore.contains(t.id))
            continue;
        const auto found = points.find({t.net, t.layer});
        if (found == points.end())
            continue;
        const Point way = t.to - t.from;
        const auto size = lengthOf(way);
        std::map<double, Point> cuts;
        for (const auto p : found->second) {
            const Point d = p - t.from;
            if (std::abs(cross(d, way)) > size)
                continue;
            const auto along = double(d.x) * way.x + double(d.y) * way.y;
            if (p != t.to && along > 0 && along < size * size)
                cuts[along] = p;
        }
        if (cuts.empty())
            continue;
        auto piece = t;
        for (const auto& [_, at] : cuts) {
            piece.to = at;
            change.tracks.push_back(piece);
            piece.from = at;
            piece.id = QUuid::createUuid();
            from.insert(piece.id, t.id);
        }
        piece.to = t.to;
        change.tracks.push_back(piece);
    }
    return from;
}

void checkEdit(const BoardDocument& board, RouteEdit& change, bool enforce) {
    if (!change.problem.isEmpty())
        return;
    const Design& design = board.design();
    const Layout& layout = design.layout;
    const auto refuse = [&](const QString& why) { change.problem = why; };
    for (const auto& id : change.remove)
        if (locked(layout, id))
            return refuse(QObject::tr("It is locked. Unlock it first."));
    for (const auto& t : change.tracks) {
        if (locked(layout, t.id))
            return refuse(QObject::tr("It is locked. Unlock it first."));
        if (t.from == t.to || t.width < 2)
            return refuse(QObject::tr("A track needs a length and a width."));
        if (!isOnBoard(t))
            return refuse(QObject::tr("That is further out than a board can be."));
        if (copperIndex(layout.stack, t.layer) < 0)
            return refuse(QObject::tr("The board has no such layer of copper."));
    }
    for (const auto& v : change.vias) {
        if (locked(layout, v.id))
            return refuse(QObject::tr("It is locked. Unlock it first."));
        if (!inside(v.at))
            return refuse(QObject::tr("That is further out than a board can be."));
        if (v.hole < 2 || v.hole >= v.size)
            return refuse(QObject::tr("The hole leaves no copper: it has to be smaller than the via."));
    }
    const auto cutFrom = splitAtEnds(layout, change);

    // What was wrong before is no reason to refuse an edit. Nor is it for the pieces a track is cut into.
    QHash<QUuid, std::vector<Breach>> before;
    const Check& now = board.check();
    const auto remember = [&](const QUuid& id) {
        const QUuid was = cutFrom.value(id, id);
        if (layout.tracks.contains(was) || layout.vias.contains(was))
            before.insert(id, now.at(was));
    };
    for (const auto& t : change.tracks)
        remember(t.id);
    for (const auto& v : change.vias)
        remember(v.id);
    const auto sets = joinedWith(board.continuity(), layout, change);

    Design after = design;
    change.apply(after);
    const Check& then = board.check(after);
    const auto look = [&](auto& item) {
        const auto issues = then.at(item.id);
        const auto known = before.value(item.id);
        const auto fresh = std::ranges::find_if(issues, [&](const Breach& b) {
            return std::ranges::none_of(known, [&](const Breach& old) { return isSame(old, b); });
        });
        if (enforce && fresh != issues.end()) {
            refuse(reasonOf(*fresh, board.units().system == UnitSystem::Inch ? BoardUnit::Mil : BoardUnit::Millimetre));
            return false;
        }
        item.overrideRule = !issues.empty() && (item.overrideRule || fresh != issues.end());
        return true;
    };
    for (auto& t : change.tracks)
        if (!look(t))
            return;
    for (auto& v : change.vias)
        if (!look(v))
            return;
    if (isBroken(board.continuity(after), sets))
        refuse(QObject::tr("That would break a connection."));
}

bool checkCopper(const BoardDocument& board, Design& next, QString* why, bool enforce) {
    const LayoutChange change = changesBetween(board.design(), next);
    RouteEdit edit;
    const auto take = [](const QUuid& id, const auto& before, const auto& now, auto& list) {
        const auto* item = now.find(id);
        const auto* was = before.find(id);
        if (!item)
            return;
        auto same = *item;
        same.locked = was && was->locked;
        if (!was || !(same == *was)) // and not only locked or unlocked
            list.push_back(*item);
    };
    for (const auto& id : change.tracks)
        take(id, board.design().layout.tracks, next.layout.tracks, edit.tracks);
    for (const auto& id : change.vias)
        take(id, board.design().layout.vias, next.layout.vias, edit.vias);
    if (edit.empty())
        return true;
    checkEdit(board, edit, enforce);
    edit.apply(next);
    if (why)
        *why = edit.problem;
    return edit.problem.isEmpty();
}

RouteEdit deleteRun(const Design& d, const QUuid& id, bool whole) {
    RouteEdit edit;
    const auto* t = d.layout.tracks.find(id);
    const auto* v = d.layout.vias.find(id);
    if (!t && !v)
        return edit;
    Network graph(d, t ? t->net : v->net);
    std::vector<QUuid> pending{id};
    while (!pending.empty()) {
        const auto current = pending.back();
        pending.pop_back();
        if (edit.remove.contains(current))
            continue;
        if (locked(d.layout, current)) {
            if (current == id)
                edit.problem = QObject::tr("It is locked. Unlock it first.");
            continue;
        }
        edit.remove.insert(current);
        for (const auto& node : graph.ends[current]) {
            const auto& exits = graph.pieces[node];
            if (graph.pads.contains(node) || (!whole && exits.size() != 2))
                continue;
            for (const auto& other : exits)
                pending.push_back(other);
        }
    }
    return edit;
}

void replaceRun(const Design& d, RouteEdit& edit) {
    if (edit.tracks.empty())
        return;
    const auto& a = edit.tracks.front();
    const auto& b = edit.tracks.back();
    const Node start{a.from, a.layer}, finish{b.to, b.layer};
    // Search the old network with junctions where the new route meets it.
    // Keep the outside portions of any straight piece cut by those junctions.
    auto split = edit;
    splitAtEnds(d.layout, split);
    split.tracks.erase(split.tracks.begin(), split.tracks.begin() + edit.tracks.size());
    split.vias.clear();
    auto before = d;
    split.apply(before);
    Network graph(before, a.net);
    std::map<Node, std::pair<Node, QUuid>> previous;
    std::vector<Node> queue{start};
    previous[start] = {};
    for (size_t i = 0; i < queue.size() && !previous.contains(finish); ++i) {
        const Node at = queue[i];
        if (i && !graph.pads.contains(at) && graph.pieces[at].size() > 2)
            continue;
        if (i && graph.pads.contains(at))
            continue;
        for (const auto& id : graph.pieces[at]) {
            if (locked(before.layout, id))
                continue;
            for (const auto& next : graph.ends[id]) {
                if (previous.contains(next))
                    continue;
                previous[next] = {at, id};
                queue.push_back(next);
            }
        }
    }
    if (previous.contains(finish)) {
        QSet<QUuid> replaced;
        for (auto at = finish; at != start; at = previous.at(at).first) {
            const auto id = previous.at(at).second;
            replaced.insert(id);
            if (d.layout.tracks.find(id) || d.layout.vias.find(id))
                edit.remove.insert(id);
        }
        for (const auto& t : split.tracks)
            if (!replaced.contains(t.id))
                edit.tracks.push_back(t);
    }
}

void joinStraight(RouteEdit& edit) {
    std::vector<Track> all;
    for (const auto& t : edit.tracks) {
        if (!all.empty()) {
            auto& last = all.back();
            const bool via = std::ranges::any_of(edit.vias, [&](const Via& v) { return v.at == t.from; });
            if (!via && !last.over && !t.over && last.to == t.from && last.layer == t.layer && last.width == t.width &&
                last.net == t.net && goesOn(last.from, t.from, t.to)) {
                last.to = t.to;
                continue;
            }
        }
        all.push_back(t);
    }
    edit.tracks = std::move(all);
}

} // namespace bl::board
