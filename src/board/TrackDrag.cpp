// Tracks and vias moved by hand: see dragCopper() in HandRoute.h.

#include "board/BoardDocument.h"
#include "board/HandRoute.h"

#include <QObject>

#include <algorithm>
#include <cmath>

namespace bl::board {
namespace {

struct Vector {
    double x = 0.0, y = 0.0;
};
Vector operator*(Vector v, double by) { return {v.x * by, v.y * by}; }
double dot(Vector a, Vector b) { return a.x * b.x + a.y * b.y; }
double cross(Vector a, Vector b) { return a.x * b.y - a.y * b.x; }
Vector vectorOf(Point p) { return {double(p.x), double(p.y)}; }
Point moved(Point p, Vector by) { return {p.x + std::llround(by.x), p.y + std::llround(by.y)}; }
Vector unit(Point way) { return vectorOf(way) * (1.0 / lengthOf(way)); }

Point otherEnd(const Track& t, Point end) { return t.from == end ? t.to : t.from; }

// An arc keeps its form when one of its ends moves: it is turned and stretched with the line between them.
void moveEnd(Track& t, Point end, Point to) {
    const Point still = otherEnd(t, end);
    if (t.over && still != to) {
        const Vector was = vectorOf(end - still), now = vectorOf(to - still), over = vectorOf(*t.over - still);
        const double size = dot(was, was);
        const Vector turn{dot(was, now) / size, cross(was, now) / size};
        t.over = moved(still, {over.x * turn.x - over.y * turn.y, over.x * turn.y + over.y * turn.x});
    }
    (t.from == end ? t.from : t.to) = to;
}

// Where two straight pieces would meet without the round corner between them.
struct Corner {
    Track one, bend, other; // as they are
    Point at;
    double trim = 0.0; // from there to the ends of the arc
};

class Drag {
public:
    Drag(const BoardDocument& board, const QUuid& net) : m_board(board), m_layout(board.design().layout), m_net(net) {
        for (const Track& t : m_layout.tracks)
            if (t.net == net)
                m_own.push_back(&t);
    }

    RouteEdit vertex(Point at, Point to, const Layer* layer); // without a layer: a via, and the ends on all of them
    RouteEdit slide(const Track& piece, Point to);
    RouteEdit corner(const Corner& c, Point to) const;
    std::optional<Corner> cornerOf(const Track& bend) const;

private:
    std::vector<const Track*> ending(Point at, const Layer* layer, const QSet<QUuid>& without = {}) const {
        std::vector<const Track*> found;
        for (const Track* t : m_own)
            if ((t->from == at || t->to == at) && (!layer || t->layer == *layer) && !without.contains(t->id))
                found.push_back(t);
        return found;
    }
    bool hasVia(Point at) const {
        return std::ranges::any_of(m_layout.vias, [&](const Via& v) { return v.at == at && v.net == m_net; });
    }

    // What the piece that is slid runs into at one end. Without `next`: nothing, or something that stays where it is.
    struct Beside {
        std::optional<Track> next, bend;
        bool stays = false;
        Point corner, far; // of `next`: where its line meets that of the piece, and its other end
        double trim = 0.0;
        double way = 0.0; // along `next` for each nanometre the piece is slid
    };
    Beside look(Point joint, Point behind, const Layer& layer, const QSet<QUuid>& chain) const;

    const BoardDocument& m_board;
    const Layout& m_layout;
    QUuid m_net;
    std::vector<const Track*> m_own;
};

RouteEdit refused(const QString& why) {
    RouteEdit edit;
    edit.problem = why;
    return edit;
}

// Pieces without a length go, and take the place of nothing.
void tidy(RouteEdit& edit) {
    std::erase_if(edit.tracks, [&](const Track& t) {
        if (lengthOf(t.to - t.from) > 2.0)
            return false;
        edit.remove.insert(t.id);
        return true;
    });
}

std::optional<Corner> Drag::cornerOf(const Track& bend) const {
    if (!bend.over)
        return {};
    const auto before = ending(bend.from, &bend.layer, {bend.id}), after = ending(bend.to, &bend.layer, {bend.id});
    if (before.size() != 1 || after.size() != 1 || before.front()->over || after.front()->over || hasVia(bend.from) || hasVia(bend.to))
        return {};
    const Track &one = *before.front(), &other = *after.front();
    if (one.id == other.id || one.from == one.to || other.from == other.to)
        return {};
    const Vector a = unit(bend.from - otherEnd(one, bend.from)), b = unit(otherEnd(other, bend.to) - bend.to);
    const double turn = cross(a, b);
    if (std::abs(turn) < 1e-4)
        return {};
    const double first = cross(vectorOf(bend.to - bend.from), b) / turn, second = cross(vectorOf(bend.to - bend.from), a) / -turn;
    // The same way to both ends of the arc: it touches both lines. Short ones are rounded more.
    if (first <= 0 || second <= 0 || std::abs(first - second) > 20.0 + 0.01 * first)
        return {};
    return Corner{one, bend, other, moved(bend.from, a * first), first};
}

RouteEdit Drag::corner(const Corner& c, Point to) const {
    const Point start = otherEnd(c.one, c.bend.from), end = otherEnd(c.other, c.bend.to);
    const double before = lengthOf(to - start), after = lengthOf(end - to);
    if (before < 10 || after < 10)
        return refused(QObject::tr("There is no room for a round corner."));
    RouteEdit edit;
    Track one = c.one, bend = c.bend, other = c.other;
    const auto round = roundCorner(bend, start, to, end, std::min({c.trim, 0.9 * before, 0.9 * after}));
    Point last = to, first = to;
    if (round) {
        last = round->from;
        first = round->to;
        bend = *round;
        edit.tracks.push_back(bend);
    } else {
        edit.remove.insert(bend.id);
    }
    (one.from == c.bend.from ? one.from : one.to) = last;
    (other.from == c.bend.to ? other.from : other.to) = first;
    edit.tracks.push_back(one);
    edit.tracks.push_back(other);
    tidy(edit);
    return edit;
}

RouteEdit Drag::vertex(Point at, Point to, const Layer* layer) {
    RouteEdit edit;
    for (const Via& v : m_layout.vias) {
        if (v.net == m_net && v.at == at) {
            edit.vias.push_back(v);
            edit.vias.back().at = to;
            layer = nullptr;
        }
    }
    const auto ends = ending(at, layer);
    if (edit.vias.empty() && ends.size() == 2) { // where an arc begins: what moves is the corner it is round
        for (const Track* t : ends)
            if (const auto c = cornerOf(*t))
                return corner(*c, c->at + (to - at));
    }
    for (const Track* t : ends) {
        Track piece = *t;
        moveEnd(piece, at, to);
        edit.tracks.push_back(piece);
    }
    tidy(edit);
    return edit;
}

// A via, a pad, a branch and an arc that is no round corner stay where they are, and so does what goes on in the same direction.
Drag::Beside Drag::look(Point joint, Point behind, const Layer& layer, const QSet<QUuid>& chain) const {
    const Beside still{.stays = true, .corner = joint};
    const auto on = m_board.check().touching(joint, 2, layer);
    if (std::ranges::any_of(on, [](const Piece& p) { return p.kind == Piece::Kind::Via || p.kind == Piece::Kind::Pad; }))
        return still;
    const auto there = ending(joint, &layer, chain);
    if (there.empty())
        return {.corner = joint};
    if (there.size() > 1)
        return still;
    const Track& next = *there.front();
    Beside side{.corner = joint};
    if (next.over) {
        const auto c = cornerOf(next);
        if (!c)
            return still;
        const bool forwards = c->bend.from == joint;
        side.bend = c->bend;
        side.next = forwards ? c->other : c->one;
        side.corner = c->at;
        side.trim = c->trim;
        side.far = otherEnd(*side.next, forwards ? c->bend.to : c->bend.from);
    } else {
        side.next = next;
        side.far = otherEnd(next, joint);
    }
    const double turn = cross(unit(joint - behind), unit(side.far - side.corner));
    return std::abs(turn) < 1e-4 ? still : side;
}

RouteEdit Drag::slide(const Track& piece, Point to) {
    Point a = piece.from, b = piece.to;
    QSet<QUuid> chain{piece.id};
    // A click on the way leaves a straight line in two pieces. It is one to whoever drags it.
    for (const bool last : {false, true}) {
        for (;;) {
            Point& end = last ? b : a;
            const auto there = ending(end, &piece.layer, chain);
            if (there.size() != 1 || there.front()->over || there.front()->locked || there.front()->width != piece.width || hasVia(end))
                break;
            const Point far = otherEnd(*there.front(), end);
            if (!goesOn(last ? a : b, end, far))
                break;
            chain.insert(there.front()->id);
            end = far;
        }
    }
    Beside before = look(a, b, piece.layer, chain), after = look(b, a, piece.layer, chain);
    if (before.next && after.next && before.next->id == after.next->id)
        return refused(QObject::tr("Both its ends are on the same piece. Drag a corner instead."));

    const Vector along = unit(b - a), aside{-along.y, along.x};
    double way = dot(vectorOf(to - a), aside);
    const Point from = before.corner, end = after.corner;
    // Each corner goes along the piece it is the end of, until nothing is left of that. From what stays a new piece leads
    // there, at 45 degrees.
    double shrinks = 0.0; // of the piece itself, for each nanometre
    for (Beside* side : {&before, &after}) {
        if (side->stays)
            shrinks += way < 0 ? -1.0 : 1.0;
        if (!side->next)
            continue;
        const Vector next = unit(side->far - side->corner);
        side->way = 1.0 / cross(along, next);
        const double length = lengthOf(side->far - side->corner);
        if (way * side->way > length)
            way = length / side->way;
        shrinks += (side == &before ? 1.0 : -1.0) * dot(next, along) * side->way;
    }
    if (const double length = lengthOf(end - from); shrinks * way > length)
        way = length / shrinks;

    const auto place = [&](const Beside& side) {
        if (side.stays) {
            const double inwards = (&side == &before ? 1.0 : -1.0) * std::abs(way);
            return moved(side.corner, {along.x * inwards + aside.x * way, along.y * inwards + aside.y * way});
        }
        if (!side.next)
            return moved(side.corner, aside * way);
        const double length = lengthOf(side.far - side.corner), gone = way * side.way;
        return length - gone <= 2.0 ? side.far : moved(side.corner, unit(side.far - side.corner) * gone);
    };
    Track line = piece;
    const Point start = place(before);
    Point last = place(after);
    if (lengthOf(last - start) <= 2.0)
        last = start;
    const double length = lengthOf(last - start);
    RouteEdit edit;
    chain.remove(piece.id);
    edit.remove = chain;
    const double most = before.bend && after.bend ? 0.45 * length : 0.9 * length;
    const auto join = [&](const Beside& side, Point corner, Point& lineEnd, Point behind, Point joint) {
        lineEnd = corner;
        if (side.stays && lengthOf(corner - joint) > 2.0) {
            Track lead = piece;
            lead.id = QUuid::createUuid();
            lead.from = joint;
            lead.to = corner;
            edit.tracks.push_back(lead);
        }
        if (!side.next)
            return;
        Track next = *side.next;
        Point nextEnd = corner;
        if (side.bend) {
            const double left = lengthOf(side.far - corner);
            const auto round = left > 2.0 && length > 2.0
                                   ? roundCorner(*side.bend, behind, corner, side.far, std::min({side.trim, most, 0.9 * left}))
                                   : std::nullopt;
            if (round) {
                edit.tracks.push_back(*round);
                lineEnd = round->from;
                nextEnd = round->to;
            } else {
                edit.remove.insert(side.bend->id);
            }
            joint = side.bend->from == joint ? side.bend->to : side.bend->from;
        }
        (next.from == joint ? next.from : next.to) = nextEnd;
        edit.tracks.push_back(next);
    };
    join(before, start, line.from, last, a);
    join(after, last, line.to, start, b);
    edit.tracks.push_back(line);
    tidy(edit);
    return edit;
}

} // namespace

RouteEdit dragCopper(const BoardDocument& board, const QUuid& id, Point from, Point to, Length grip, bool enforce) {
    const Design& design = board.design();
    const Via* via = design.layout.vias.find(id);
    const Track* piece = design.layout.tracks.find(id);
    if (!via && !piece)
        return refused(QObject::tr("Choose a track or a via."));
    RouteEdit edit;
    Drag drag(board, via ? via->net : piece->net);
    if (via) {
        edit = drag.vertex(via->at, to, nullptr);
    } else {
        const Point end = lengthOf(from - piece->to) < lengthOf(from - piece->from) ? piece->to : piece->from;
        const auto corner = drag.cornerOf(*piece);
        if (lengthOf(from - end) <= double(grip)) {
            edit = drag.vertex(end, to, &piece->layer);
        } else if (corner) {
            edit = drag.corner(*corner, corner->at + (to - from));
        } else if (piece->over) {
            edit = refused(QObject::tr("Drag an end of this arc."));
        } else {
            edit = drag.slide(*piece, to);
        }
    }
    if (edit.problem.isEmpty())
        checkEdit(board, edit, enforce);
    return edit;
}

} // namespace bl::board
