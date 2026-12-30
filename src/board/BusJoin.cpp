#include "board/BusJoin.h"

#include "board/PageLook.h"
#include "electrical/BusName.h"
#include "electrical/LineIndex.h"

#include <QObject>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <ranges>

namespace bl::board {

using electrical::kGrid;
using electrical::Line;
using electrical::LineIndex;
using electrical::Pose;
using electrical::Side;

namespace {

struct Leg { // a pin where it stands on the page
    Pin pin;
    Point at;
    Side side = Side::Left;
};

QString plain(const QString& name) { return name.trimmed().toUpper().remove(QRegularExpression(QStringLiteral("[\\[\\]_~]"))); }

// "D" and 7 for D7, and for D[7].
std::optional<std::pair<QString, int>> numbered(const QString& name) {
    static const QRegularExpression pattern(QStringLiteral("^(.*?)(\\d+)$"));
    const auto match = pattern.match(plain(name));
    return match.hasMatch() ? std::optional(std::pair(match.captured(1), match.captured(2).toInt())) : std::nullopt;
}

bool upright(Side side) { return side == Side::Top || side == Side::Bottom; }
Point wayOf(Side side) {
    return side == Side::Left ? Point{-1, 0} : side == Side::Right ? Point{1, 0} : side == Side::Top ? Point{0, 1} : Point{0, -1};
}
Point times(Point way, std::int64_t steps) { return {way.x * steps * kGrid, way.y * steps * kGrid}; }

// Whether a pin's name, or one of several with strokes between them, is that of the signal.
bool isCalled(const Pin& pin, const QString& signal) {
    const auto point = signal.lastIndexOf(QLatin1Char('.'));
    const QString all = plain(signal), last = plain(signal.mid(point + 1));
    for (const QString& name : pin.name.split(QLatin1Char('/'), Qt::SkipEmptyParts)) {
        if (const QString own = plain(name); !own.isEmpty() && (own == last || own == all)) {
            return true;
        }
    }
    return false;
}

using Pairs = QList<std::pair<QString, Leg>>;

struct Matched {
    Pairs pairs;
    QStringList leftSignals, leftPins;
};

void inOrder(Matched& out, const QStringList& names, QList<Leg> legs, bool reversed) {
    if (reversed) {
        std::ranges::reverse(legs);
    }
    for (qsizetype i = 0; i < std::max(names.size(), legs.size()); ++i) {
        if (i >= legs.size()) {
            out.leftSignals << names[i];
        } else if (i >= names.size()) {
            out.leftPins << legs[i].pin.number;
        } else {
            out.pairs.append({names[i], legs[i]});
        }
    }
}

Matched matched(QStringList names, const QList<Leg>& legs, const BusJoin& how, const std::function<bool(const Leg&)>& inUse) {
    Matched out;
    if (!how.pins.isEmpty()) {
        QList<Leg> own;
        for (const QString& number : how.pins) {
            own << *std::ranges::find(legs, number, [](const Leg& l) { return l.pin.number; });
        }
        inOrder(out, names, own, how.reversed);
        return out;
    }
    const Leg start = *std::ranges::find(legs, how.start, [](const Leg& l) { return l.pin.number; });

    // By name, when the pin that was given is among them and most of the others as well.
    QList<Leg> called;
    QStringList with, without;
    for (const QString& name : names) {
        const auto it = std::ranges::find_if(legs, [&](const Leg& l) {
            return isCalled(l.pin, name) && std::ranges::none_of(called, [&](const Leg& c) { return c.pin.number == l.pin.number; });
        });
        if (it == legs.end()) {
            without << name;
        } else {
            with << name;
            called << *it;
        }
    }
    if (2 * called.size() > names.size() && std::ranges::any_of(called, [&](const Leg& l) { return l.pin.number == start.pin.number; })) {
        inOrder(out, with, called, how.reversed);
        out.leftSignals += without;
        return out;
    }

    // By number.
    if (const auto given = numbered(start.pin.name)) {
        QList<Leg> group;
        std::ranges::copy_if(legs, std::back_inserter(group), [&](const Leg& l) {
            const auto other = numbered(l.pin.name);
            return l.side == start.side && other && other->first == given->first;
        });
        if (group.size() > 1) {
            std::ranges::stable_sort(group, {}, [](const Leg& l) { return numbered(l.pin.name)->second; });
            const auto first = numbered(names.front());
            if (std::ranges::all_of(names, [&](const QString& n) { const auto it = numbered(n); return it && first && it->first == first->first; })) {
                std::ranges::stable_sort(names, {}, [](const QString& n) { return numbered(n)->second; });
            }
            // Of more pins than signals those from the given one on.
            const auto at = std::ranges::find(group, start.pin.number, [](const Leg& l) { return l.pin.number; }) - group.begin();
            const auto own = group.mid(std::min<qsizetype>(at, std::max<qsizetype>(0, group.size() - names.size())), names.size());
            inOrder(out, names, group.size() > names.size() ? own : group, how.reversed);
            for (const Leg& leg : group) {
                if (group.size() > names.size() && std::ranges::none_of(own, [&](const Leg& l) { return l.pin.number == leg.pin.number; })) {
                    out.leftPins << leg.pin.number;
                }
            }
            return out;
        }
    }

    // By place.
    QList<Leg> side;
    const auto rank = [&](const Leg& l) { return upright(start.side) ? l.at.x : -l.at.y; };
    std::ranges::copy_if(legs, std::back_inserter(side), [&](const Leg& l) {
        return l.side == start.side && rank(l) >= rank(start) && (l.pin.number == start.pin.number || !inUse(l));
    });
    std::ranges::stable_sort(side, {}, rank);
    inOrder(out, names, side.mid(0, names.size()), how.reversed);
    return out;
}

// Makes the bus in front of these pins reach all of them, if one of its ends is loose and nothing is in the way.
void lengthen(Page& page, const std::vector<int>& across, const QList<Leg>& legs, const electrical::WireSpace& space) {
    if (legs.isEmpty() || across.empty()) {
        return;
    }
    const bool level = !upright(legs.front().side); // the pins' way: then the bus is upright
    const Point way = wayOf(legs.front().side);
    const auto ahead = [&](const Line& l, const Leg& leg) { return level ? (l.from.x - leg.at.x) * way.x : (l.from.y - leg.at.y) * way.y; };
    const auto along = [&](Point p) { return level ? p.y : p.x; };
    const auto [low, high] = std::ranges::minmax(legs | std::views::transform([&](const Leg& l) { return along(l.at); }));
    int best = -1;
    for (const int i : across) {
        const Line& l = page.lines[i];
        if (std::ranges::all_of(legs, [&](const Leg& leg) { return ahead(l, leg) >= kGrid; }) &&
            std::max(along(l.from), along(l.to)) >= low - 4 * kGrid && std::min(along(l.from), along(l.to)) <= high + 4 * kGrid &&
            (best < 0 || ahead(l, legs.front()) < ahead(page.lines[best], legs.front()))) {
            best = i;
        }
    }
    if (best < 0) {
        return;
    }
    const LineIndex wires(page.lines, false), buses(page.lines, true);
    const auto isFree = [&](Point from, Point to) {
        for (const electrical::WireBox& box : space.boxes) {
            if (std::max(from.x, to.x) > box.low.x && std::min(from.x, to.x) < box.high.x && std::max(from.y, to.y) > box.low.y &&
                std::min(from.y, to.y) < box.high.y) {
                return false;
            }
        }
        const Line piece{{}, from, to};
        return std::ranges::none_of(space.pins, [&](Point p) { return p != from && LineIndex::on(piece, p); }) &&
               std::ranges::none_of(page.lines, [&](const Line& l) {
                   const auto meets = [&](Point p) { return p != from && LineIndex::on(piece, p); };
                   return meets(l.from) || meets(l.to) || (l.bus && l.id != page.lines[best].id && LineIndex::on(l, to));
               });
    };
    // One step further than the last pin, for its slanted entry.
    Line& bus = page.lines[best];
    const auto set = [&](Point& end, std::int64_t to) {
        int others = 0;
        buses.through(end, [&](int) { ++others; });
        Point there = end;
        (level ? there.y : there.x) = to;
        if (others == 1 && isFree(end, there)) {
            end = there;
        }
    };
    const bool rising = along(bus.from) < along(bus.to);
    Point &bottom = rising ? bus.from : bus.to, &top = rising ? bus.to : bus.from;
    if (along(top) < high + kGrid) {
        set(top, high + kGrid);
    }
    if (along(bottom) > low) {
        set(bottom, low);
    }
}

// Somewhere along a wire of this many steps, so that its name has room and ends near the pin.
Point nameOn(Point pin, Side side, std::int64_t steps, double length) {
    const std::int64_t needs = static_cast<std::int64_t>(std::ceil(length / planar::toMm(kGrid)));
    if (side == Side::Right || side == Side::Top) {
        return pin + times(wayOf(side), std::clamp<std::int64_t>(steps - needs, 0, 1));
    }
    return pin + times(wayOf(side), std::min(steps, std::max<std::int64_t>(needs, 1)));
}

} // namespace

int BusJoined::joined() const {
    return static_cast<int>(std::ranges::count_if(rows, [](const BusRow& r) { return r.kept.isEmpty(); }));
}

BusJoined joinBus(Design& design, const BusJoin& how) {
    BusJoined out;
    const int number = pageAt(design.circuit, how.page);
    if (number < 0) {
        out.problem = QObject::tr("There is no such page.");
        return out;
    }
    Page& page = design.circuit.pages[number];
    QStringList names = how.signalNames;
    if (names.isEmpty()) {
        const QStringList all = electrical::busNamesAt(page, how.bus);
        if (all.isEmpty()) {
            out.problem = QObject::tr("The bus has no name yet, so it stands for no signals.");
            return out;
        }
        names = electrical::signalsOf(all.front());
    }
    const auto symbol = std::ranges::find(page.symbols, how.symbol, &electrical::PlacedSymbol::id);
    if (symbol == page.symbols.end()) {
        out.problem = QObject::tr("There is no such symbol on this page.");
        return out;
    }
    const electrical::PlacedSymbol placed = *symbol;
    const auto pinsOf = pinsIn(design);
    QList<Leg> legs;
    for (const Pin& pin : pinsOf(placed)) {
        legs.append({pin, placed.pose.apply(pin.at), sideOf(pin.side, placed.pose)});
    }
    for (const QString& pin : how.pins.isEmpty() ? QStringList{how.start} : how.pins) {
        if (std::ranges::none_of(legs, [&](const Leg& l) { return l.pin.number == pin; })) {
            out.problem = QObject::tr("The symbol has no pin %1.").arg(pin);
            return out;
        }
        if (how.pins.count(pin) > 1) {
            out.problem = QObject::tr("Pin %1 is given twice.").arg(pin);
            return out;
        }
    }

    // What each pin is on now. One with a wire of its own that goes nowhere is free, and that wire gets the name.
    QHash<QString, const Net*> nets;
    for (const Net& net : design.circuit.nets) {
        for (const PinRef& pin : net.pins) {
            if (pin.component == placed.part) {
                nets.insert(pin.number, &net);
            }
        }
    }
    const auto alone = [](const Net& net) { return !net.given && net.pins.size() == 1; };
    const auto isMarked = [&](const Leg& l) {
        return std::ranges::any_of(page.openMarks, [&](const electrical::OpenMark& m) { return m.at == l.at; });
    };
    const auto keptWhy = [&](const Leg& leg, const QString& signal) -> QString {
        const Net* net = nets.value(leg.pin.number);
        if (net && !alone(*net)) {
            return net->given && isCalled(net->name, signal) ? QObject::tr("is on it already") : QObject::tr("is connected to %1").arg(net->name);
        }
        return isMarked(leg) ? QObject::tr("is marked as not connected") : QString();
    };
    const Matched pairs = matched(names, legs, how, [&](const Leg& l) { return !keptWhy(l, {}).isEmpty(); });
    for (const QString& signal : pairs.leftSignals) {
        out.notes << signal;
    }
    if (!out.notes.isEmpty()) {
        const QString left = out.notes.join(QStringLiteral(", "));
        const int count = static_cast<int>(out.notes.size());
        out.notes = {count == 1 ? QObject::tr("No pin is left for %1.").arg(left)
                                : QObject::tr("No pins are left for %n signals: %1.", nullptr, count).arg(left)};
    }
    if (!pairs.leftPins.isEmpty()) {
        out.notes << (pairs.leftPins.size() == 1
                          ? QObject::tr("No signal is left for pin %1.").arg(pairs.leftPins.front())
                          : QObject::tr("No signals are left for the pins %1.").arg(pairs.leftPins.join(QStringLiteral(", "))));
    }

    // The lines of this bus, or of all when it is given by name alone.
    const QList<Line> before = page.lines;
    const electrical::Joints joints = electrical::jointsOf(page, pinsOf);
    int piece = -1;
    for (int i = 0; i < page.lines.size(); ++i) {
        piece = page.lines[i].id == how.bus && page.lines[i].bus ? joints.lines[i] : piece;
    }
    for (int i = 0; i < page.labels.size(); ++i) {
        piece = page.labels[i].id == how.bus ? joints.labels[i] : piece;
    }
    QList<Leg> free;
    for (const auto& [signal, leg] : pairs.pairs) {
        if (keptWhy(leg, signal).isEmpty() && !nets.contains(leg.pin.number)) {
            free << leg;
        }
    }
    electrical::WireSpace space = wireSpace(design, page);
    for (const Side side : {Side::Left, Side::Right, Side::Top, Side::Bottom}) {
        std::vector<int> across;
        for (int i = 0; i < page.lines.size(); ++i) {
            const Line& l = page.lines[i];
            if (l.bus && joints.lines[i] == piece && l.from != l.to && (upright(side) ? l.from.y == l.to.y : l.from.x == l.to.x)) {
                across.push_back(i);
            }
        }
        QList<Leg> own;
        std::ranges::copy_if(free, std::back_inserter(own), [&](const Leg& l) { return l.side == side; });
        lengthen(page, across, own, space);
    }
    QList<Line> buses; // the lines of this bus: where the wires may go in
    for (int i = 0; i < before.size(); ++i) {
        if (page.lines[i].bus && joints.lines[i] == piece) {
            buses << page.lines[i];
        }
    }

    for (const auto& [signal, leg] : pairs.pairs) {
        const QString kept = keptWhy(leg, signal);
        out.rows.append({signal, leg.pin.number, leg.pin.name, kept});
        if (!kept.isEmpty()) {
            continue;
        }
        const Point way = wayOf(leg.side);
        electrical::Label name{.id = QUuid::createUuid(), .at = leg.at, .text = signal, .onPage = true};
        const double length = lengthOf(name);
        name.turns = upright(leg.side) ? 1 : 0;
        const auto straight = [&](Point to) { // the way there, if nothing is on it
            electrical::WireSpace room = space;
            room.lines.assign(page.lines.begin(), page.lines.end());
            const auto path = electrical::wirePath(leg.at, to, room, upright(leg.side));
            return path.size() == 2 && LineIndex(page.lines, false).at(to) < 0 && !space.pins.contains(to);
        };
        // The place of the name on a wire of that many steps: never where another wire crosses, as the name would join the two.
        const auto nameAt = [&](std::int64_t steps) {
            const LineIndex others(page.lines, false);
            const Point best = nameOn(leg.at, leg.side, steps, length), off = best - leg.at;
            const std::int64_t wanted = std::max(std::abs(off.x), std::abs(off.y)) / kGrid;
            for (std::int64_t i = 0; i <= steps; ++i) {
                for (const std::int64_t k : {wanted + i, wanted - i}) {
                    if (const Point at = leg.at + times(way, k); k > 0 && k <= steps && others.at(at) < 0) {
                        return at;
                    }
                }
            }
            return leg.at;
        };
        bool done = nets.contains(leg.pin.number);
        if (!done) {
            // Into the bus, if it runs across the pin's way.
            std::optional<electrical::BusEntry> best;
            std::int64_t steps = 0;
            for (const Line& l : buses) {
                const std::int64_t far = upright(leg.side) ? (l.from.y - leg.at.y) * way.y : (l.from.x - leg.at.x) * way.x;
                if (far < kGrid || (best && far >= steps) || (upright(leg.side) ? l.from.y != l.to.y : l.from.x != l.to.x)) {
                    continue;
                }
                const Point foot = leg.at + Point{way.x * far, way.y * far};
                Page one{.lines = page.lines};
                one.lines.removeIf([&](const Line& other) { return other.bus && other.id != l.id; });
                const auto entry = electrical::busEntry(one, foot, leg.at, 0.0);
                if (entry && (entry->out == leg.at || straight(entry->out))) {
                    best = entry;
                    steps = far;
                }
            }
            if (best) {
                name.at = nameAt(steps / kGrid - 1);
                if (best->out != leg.at) {
                    page.lines.append({QUuid::createUuid(), leg.at, best->out});
                }
                page.lines.append({QUuid::createUuid(), best->out, best->in});
                done = true;
            }
        }
        for (std::int64_t steps = static_cast<std::int64_t>(std::ceil(length / planar::toMm(kGrid))) + 1; !done && steps > 0; --steps) {
            if (const Point to = leg.at + times(way, steps); straight(to)) { // a wire that ends in the air, under its name
                name.at = nameAt(steps);
                page.lines.append({QUuid::createUuid(), leg.at, to});
                done = true;
            }
        }
        if (name.at == leg.at && (leg.side == Side::Left || leg.side == Side::Bottom)) {
            name.turns = upright(leg.side) ? 3 : 2; // on the pin itself, away from the symbol
        }
        page.labels.append(name);
        out.added.insert(name.id);
        space.pins.insert(name.at);
    }
    for (const Line& l : page.lines) {
        if (!l.bus && std::ranges::none_of(before, [&](const Line& old) { return old.id == l.id; })) {
            out.added.insert(l.id);
        }
    }
    QStringList kept;
    for (const BusRow& row : out.rows) {
        if (!row.kept.isEmpty()) {
            kept << QObject::tr("Pin %1 %2.").arg(row.pin, row.kept);
        }
    }
    if (kept.size() > 3) {
        kept = kept.mid(0, 2) << QObject::tr("%n more pins stay as they are.", nullptr, static_cast<int>(kept.size()) - 2);
    }
    out.notes = kept + out.notes;
    if (out.joined() == 0) {
        out.problem = kept.isEmpty() ? QObject::tr("There is no pin to join.") : QObject::tr("No pin is free. %1").arg(kept.join(QLatin1Char(' ')));
    }
    return out;
}

QString nextSignal(const Page& page, const QUuid& bus) {
    const QStringList names = electrical::busNamesAt(page, bus);
    if (names.isEmpty()) {
        return {};
    }
    QHash<QString, int> taken;
    for (const electrical::Label& l : page.labels) {
        ++taken[l.text];
    }
    const QStringList all = electrical::signalsOf(names.front());
    return *std::ranges::min_element(all, {}, [&](const QString& signal) { return taken.value(signal); });
}

QStringList unusedSignals(const Design& design, const QUuid& page, const QUuid& label) {
    const int number = pageAt(design.circuit, page);
    QStringList out;
    if (number < 0) {
        return out;
    }
    const auto& labels = design.circuit.pages[number].labels;
    const auto it = std::ranges::find(labels, label, &electrical::Label::id);
    if (it == labels.end()) {
        return out;
    }
    const NameScopes scopes(design.circuit);
    QSet<std::pair<NameScope, QString>> used;
    QSet<QUuid> withPins;
    for (const Net& net : design.circuit.nets) {
        if (!net.pins.isEmpty()) {
            withPins.insert(net.id);
        }
    }
    for (const NetName& name : namesOf(design.circuit, *design.symbols)) {
        if (withPins.contains(name.net)) {
            used.insert({name.scope, name.signal});
        }
    }
    for (const QString& signal : electrical::signalsOf(it->text)) {
        if (!used.contains({scopes.of(number, *it, signal), signal})) {
            out << signal;
        }
    }
    return out;
}

} // namespace bl::board
