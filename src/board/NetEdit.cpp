#include "board/NetEdit.h"

#include "board/Component.h"
#include "board/PageLook.h"
#include "core/NameOrder.h"
#include "electrical/BusName.h"
#include "electrical/LineIndex.h"

#include <QObject>

#include <algorithm>
#include <map>

namespace bl::board {

using electrical::isBus;
using electrical::Label;
using electrical::LineIndex;
using electrical::Side;
using electrical::signalsOf;

// --- what an edit does -----------------------------------------------------------------------------------

namespace {

QString listed(QStringList names) {
    std::ranges::sort(names, [](const QString& a, const QString& b) { return compareNames(a, b) < 0; });
    if (names.size() > 6) {
        names = names.mid(0, 5) << QObject::tr("%1 more").arg(names.size() - 5);
    }
    const QString last = names.isEmpty() ? QString() : names.takeLast();
    return names.isEmpty() ? last : QObject::tr("%1 and %2").arg(names.join(QStringLiteral(", ")), last);
}

} // namespace

QString NetEffect::text() const {
    QStringList all;
    for (const QStringList& nets : joined) {
        all << QObject::tr("Joins %1.").arg(listed(nets));
    }
    for (const Parted& net : parted) {
        if (net.now.isEmpty()) {
            all << QObject::tr("%1 is gone, and its pins are open.").arg(net.net);
        } else if (net.now.size() == 1) {
            all << QObject::tr("Pins of %1 are open now.").arg(net.net);
        } else {
            all << QObject::tr("%1 falls apart into %2.").arg(net.net, listed(net.now));
        }
    }
    if (all.size() > 4) {
        const auto more = all.size() - 3;
        all = all.mid(0, 3) << QObject::tr("And %n more change(s) of nets.", nullptr, static_cast<int>(more));
    }
    return all.join(QLatin1Char(' '));
}

NetEffect effectOf(const Circuit& before, const Circuit& after) {
    NetEffect effect;
    QHash<PinRef, int> now;
    for (int i = 0; i < after.nets.size(); ++i) {
        for (const PinRef& pin : after.nets[i].pins) {
            now.insert(pin, i);
        }
    }
    QSet<QUuid> parts;
    for (const Component& c : after.components) {
        parts.insert(c.id);
    }
    std::vector<QList<int>> from(after.nets.size()); // nets of before, by net
    for (int i = 0; i < before.nets.size(); ++i) {
        const Net& net = before.nets[i];
        QList<int> to;
        bool open = false;
        for (const PinRef& pin : net.pins) {
            const int at = now.value(pin, -1);
            open |= at < 0 && parts.contains(pin.component);
            if (at >= 0 && !to.contains(at)) {
                to << at;
                from[at] << i;
            }
        }
        // A net of one pin that lost its wire was no connection.
        if (to.size() > 1 || (open && net.pins.size() > 1)) {
            NetEffect::Parted parted{net.name, {}, open};
            for (const int at : to) {
                parted.now << after.nets[at].name;
            }
            effect.parted << parted;
        }
    }
    for (const QList<int>& nets : from) {
        if (nets.size() < 2) {
            continue;
        }
        QStringList names;
        int given = 0;
        for (const int i : nets) {
            names << before.nets[i].name;
            given += before.nets[i].given;
        }
        effect.joined << names;
        effect.joinsNames |= given > 1;
    }
    return effect;
}

Trial tried(const Design& design, const std::function<bool(Design&)>& change) {
    Trial trial{.design = design};
    trial.done = change(trial.design);
    if (trial.done) {
        trial.drawn = settle(trial.design);
        trial.effect = effectOf(design.circuit, trial.design.circuit);
    } else {
        trial.design = design;
    }
    return trial;
}

// --- what is there ---------------------------------------------------------------------------------------

Side sideOf(Side side, const electrical::Pose& pose) {
    const Point way = side == Side::Left ? Point{-1, 0} : side == Side::Right ? Point{1, 0} : side == Side::Top ? Point{0, 1} : Point{0, -1};
    const Point now = pose.apply(way) - pose.at;
    return now.x < 0 ? Side::Left : now.x > 0 ? Side::Right : now.y > 0 ? Side::Top : Side::Bottom;
}

Meeting meetingAt(const Design& design, const Drawn& drawn, const QUuid& page, Point at) {
    Meeting out;
    const int number = pageAt(design.circuit, page);
    if (number < 0) {
        return out;
    }
    const Page& on = design.circuit.pages[number];
    for (const electrical::Line& l : on.lines) {
        if (LineIndex::on(l, at) && (out.line.isNull() || out.bus)) { // a wire before a bus
            out.bus = l.bus;
            out.wire = !l.bus;
            out.line = l.id;
        }
    }
    const auto pinsOf = pinsIn(design);
    PinRef found;
    for (const electrical::PlacedSymbol& s : on.symbols) {
        const Point near = at - s.pose.at;
        if (std::max(std::abs(near.x), std::abs(near.y)) > electrical::kSymbolLimit) {
            continue;
        }
        for (const Pin& pin : pinsOf(s)) {
            if (s.pose.apply(pin.at) == at && out.pin.isEmpty()) {
                const Component* c = component(design.circuit, s.part);
                out.symbol = s.id;
                out.pin = (c ? c->reference : QString()) + QLatin1Char('.') + pin.number;
                out.side = sideOf(pin.side, s.pose);
                found = {{}, s.part, pin.number};
            }
        }
    }
    if (out.bus) {
        out.busNames = electrical::busNamesAt(on, out.line);
    }
    out.net = out.wire ? drawn.wireNets.value(out.line) : QUuid();
    for (const Net& net : design.circuit.nets) {
        const bool here = !out.net.isNull() ? net.id == out.net
                                            : !out.pin.isEmpty() && std::ranges::any_of(net.pins, [&](const PinRef& p) {
                                                  return p.component == found.component && p.number == found.number;
                                              });
        if (here) {
            out.net = net.id;
            out.name = net.name;
            out.named = net.given;
            break;
        }
    }
    return out;
}

bool isCalled(const QString& net, const QString& signal) { return net == signal || net.endsWith(QLatin1Char('/') + signal); }

QUuid netOf(const Design& design, const Drawn& drawn, const QUuid& page, const QUuid& item) {
    if (const auto it = drawn.wireNets.constFind(item); it != drawn.wireNets.cend()) {
        return *it;
    }
    const int number = pageAt(design.circuit, page);
    if (number < 0) {
        return {};
    }
    const Page& on = design.circuit.pages[number];
    for (const Label& l : on.labels) {
        if (l.id == item && !isBus(l.text)) {
            return meetingAt(design, drawn, page, l.at).net;
        }
    }
    for (const electrical::Supply& s : on.supplies) {
        if (s.id == item) {
            return meetingAt(design, drawn, page, s.pose.at).net;
        }
    }
    return {};
}

std::optional<Point> nameSnap(const Design& design, const Page& page, Point at, double reach, bool bus) {
    if (!bus) {
        return electrical::wireSnap(page, wireSpace(design, page), at, reach);
    }
    Page buses;
    for (electrical::Line l : page.lines) {
        if (l.bus) {
            l.bus = false;
            buses.lines.append(l);
        }
    }
    return electrical::wireSnap(buses, {}, at, reach);
}

Point spotFor(const Page& page, const std::vector<Point>& path, const QString& text, bool looseEnd) {
    if (looseEnd || path.size() < 2) {
        return path.back();
    }
    constexpr std::int64_t kStep = electrical::kGrid;
    const std::int64_t needs = static_cast<std::int64_t>(lengthOf({.text = text}) / planar::toMm(kStep)) + 1;
    const LineIndex same(page.lines, isBus(text)), others(page.lines, !isBus(text));
    Point best = path.front();
    std::int64_t bestRank = -1;
    for (std::size_t i = 1; i < path.size(); ++i) {
        const auto [a, b] = std::minmax(path[i - 1], path[i]);
        const Point along = b - a;
        const std::int64_t steps = (along.x + along.y) / kStep;
        const std::int64_t rank = 4 * std::min(steps, needs + 2) + 2 * (along.y == 0) + (steps > needs);
        if ((along.x && along.y) || steps < 1 || rank <= bestRank) {
            continue;
        }
        const auto crossings = [&](const LineIndex& index, std::int64_t k) { // the path itself may be among the lines already
            const Point at = a + (along.x ? Point{k * kStep, 0} : Point{0, k * kStep});
            int count = 0;
            index.through(at, [&](int n) {
                const Point way = page.lines[n].to - page.lines[n].from;
                count += way.x * along.y != way.y * along.x && (&index != &same || (page.lines[n].from != at && page.lines[n].to != at));
            });
            return count;
        };
        const auto above = [&](std::int64_t k) { // what stands where the letters are, one step beside the wire
            const Point at = a + (along.x ? Point{k * kStep, kStep} : Point{-kStep, k * kStep});
            int count = 0;
            for (const LineIndex* index : {&same, &others}) {
                index->through(at, [&](int) { ++count; });
            }
            return count;
        };
        const std::int64_t wanted = std::max<std::int64_t>(steps > 1 ? 1 : 0, (steps - needs) / 2);
        std::int64_t least = -1;
        for (std::int64_t k = 0; k <= steps; ++k) {
            if (crossings(same, k)) {
                continue;
            }
            std::int64_t cost = std::abs(k - wanted) + 10 * std::max<std::int64_t>(0, k + needs - steps);
            for (std::int64_t t = k - 1; t <= k + needs; ++t) { // what would run through the text
                cost += 1000 * (crossings(same, t) + crossings(others, t)) + (t >= k ? 100 * above(t) : 0);
            }
            if (least < 0 || cost < least) {
                least = cost;
                best = a + (along.x ? Point{k * kStep, 0} : Point{0, k * kStep});
                bestRank = rank;
            }
        }
    }
    return best;
}

QUuid addLabel(Design& design, const QUuid& page, Point at, const QString& text, bool onPage, std::optional<int> turns) {
    const int number = pageAt(design.circuit, page);
    if (number < 0 || text.trimmed().isEmpty()) {
        return {};
    }
    const Meeting there = meetingAt(design, {}, page, at);
    Page& on = design.circuit.pages[number];
    Label label{.id = QUuid::createUuid(), .at = at, .text = text.trimmed(), .onPage = onPage};
    label.turns = turns.value_or(turnsFor(on, label, there.pin.isEmpty() ? std::nullopt : std::optional(there.side))) & 3;
    on.labels.append(label);
    return label.id;
}

QUuid addSupply(Design& design, const QUuid& page, const electrical::Pose& pose, const QString& name, const electrical::Symbol& symbol) {
    const int number = pageAt(design.circuit, page);
    if (number < 0 || name.trimmed().isEmpty()) {
        return {};
    }
    const QString kept = keepOwn(design, symbol);
    electrical::Supply supply{QUuid::createUuid(), name.trimmed(), kept, pose};
    design.circuit.pages[number].supplies.append(supply);
    return supply.id;
}

// --- another name ----------------------------------------------------------------------------------------

QString wordFor(NetPlace::Kind kind) {
    switch (kind) {
    case NetPlace::Kind::Port: return QObject::tr("Port");
    case NetPlace::Kind::Bus: return QObject::tr("Bus");
    case NetPlace::Kind::Supply: return QObject::tr("Supply");
    case NetPlace::Kind::BoxPin: return QObject::tr("Pin of a block");
    case NetPlace::Kind::New: return QObject::tr("New label");
    default: return QObject::tr("Label");
    }
}

namespace {

using Change = std::pair<NameScope, QString>; // where a name holds, and the name
using Changes = QHash<Change, QString>;       // to the one that takes its place

// A bus that is renamed as a whole is written as it was typed.
struct Whole {
    QStringList signalNames;
    QString to;
};

// Writes other names wherever the old ones stand and mean these nets.
QList<NetPlace> rewrite(Design& design, const Changes& changes, const Whole& whole = {}) {
    QList<NetPlace> places;
    const Circuit before = design.circuit;
    const NameScopes scopes(before);
    const auto changed = [&](const QString& text, auto&& scopeOf) -> QString { // empty: it stays
        QStringList now = signalsOf(text);
        const QStringList was = now;
        for (QString& signal : now) {
            signal = changes.value({scopeOf(signal), signal}, signal);
        }
        if (now == was) {
            return {};
        }
        return !isBus(text) ? now.value(0) : was == whole.signalNames ? whole.to : electrical::busNameFor(now);
    };
    for (int p = 0; p < before.pages.size(); ++p) {
        const Page& page = before.pages[p];
        for (int i = 0; i < page.labels.size(); ++i) {
            const Label& label = page.labels[i];
            const QString now = changed(label.text, [&](const QString& signal) { return scopes.of(p, label, signal); });
            if (!now.isEmpty()) {
                const auto kind = label.port ? NetPlace::Kind::Port : isBus(label.text) ? NetPlace::Kind::Bus : NetPlace::Kind::Label;
                places.append({kind, page.id, label.id, label.text, now});
                design.circuit.pages[p].labels[i].text = now;
            }
        }
        for (int i = 0; i < page.supplies.size(); ++i) {
            const electrical::Supply& supply = page.supplies[i];
            if (const QString now = changes.value({{.supply = true}, supply.name}); !now.isEmpty() && now != supply.name) {
                places.append({NetPlace::Kind::Supply, page.id, supply.id, supply.name, now});
                design.circuit.pages[p].supplies[i].name = now;
            }
        }
        for (int i = 0; i < page.uses.size(); ++i) {
            const electrical::BlockUse& use = page.uses[i];
            for (int k = 0; k < use.pins.size(); ++k) {
                const QString now = changed(use.pins[k].name, [&](const QString& signal) { return scopes.inside(use.block, signal); });
                if (!now.isEmpty()) {
                    places.append({NetPlace::Kind::BoxPin, page.id, use.id, use.pins[k].name, now});
                    design.circuit.pages[p].uses[i].pins[k].name = now;
                }
            }
        }
    }
    return places;
}

const Net* netWith(const Circuit& circuit, const QUuid& id) {
    const auto it = std::ranges::find(circuit.nets, id, &Net::id);
    return it == circuit.nets.end() ? nullptr : &*it;
}

QString plainNameProblem(const QString& name) {
    if (name.isEmpty()) {
        return QObject::tr("A net needs a name.");
    }
    if (isBus(name)) {
        return QObject::tr("%1 is the name of a bus, and this is one net.").arg(name);
    }
    return electrical::faultOf(name);
}

// Where a net nobody has named can get a label: in the middle of its longest wire, or on a pin.
struct Spot {
    QUuid page;
    Point at;
};
std::optional<Spot> spotOn(const Design& design, const QUuid& net) {
    const Drawn drawn = [&] {
        Design draft = design;
        return settle(draft);
    }();
    std::optional<Spot> best;
    std::int64_t longest = -1;
    for (const Page& page : design.circuit.pages) {
        const LineIndex wires(page.lines, false);
        for (const electrical::Line& l : page.lines) {
            if (l.bus || !drawn.wireNets.contains(l.id, net)) {
                continue;
            }
            const Point along = l.to - l.from;
            const bool straight = along.x == 0 || along.y == 0;
            const std::int64_t length = std::abs(along.x) + std::abs(along.y), rank = 2 * length + (along.y == 0); // level ones first
            if (rank <= longest) {
                continue;
            }
            // From the middle outwards, where no other wire crosses.
            const std::int64_t steps = straight ? length / electrical::kGrid : 0;
            Point at = l.from;
            for (std::int64_t i = 0; i <= steps; ++i) {
                const std::int64_t k = (steps / 2 + (i % 2 ? (i + 1) / 2 : steps - i / 2 + 1)) % (steps + 1);
                const Point p = l.from + Point{(along.x > 0) - (along.x < 0), (along.y > 0) - (along.y < 0)};
                const Point step = p - l.from, there = l.from + Point{step.x * k * electrical::kGrid, step.y * k * electrical::kGrid};
                int count = 0;
                wires.through(there, [&](int) { ++count; });
                if (count == 1) {
                    at = there;
                    break;
                }
            }
            longest = rank;
            best = Spot{page.id, at};
        }
    }
    if (best) {
        return best;
    }
    const Net* it = netWith(design.circuit, net);
    const auto pinsOf = pinsIn(design);
    for (const Page& page : design.circuit.pages) {
        for (const electrical::PlacedSymbol& s : page.symbols) {
            for (const Pin& pin : pinsOf(s)) {
                if (it && std::ranges::any_of(it->pins, [&](const PinRef& p) { return p.component == s.part && p.number == pin.number; })) {
                    return Spot{page.id, s.pose.apply(pin.at)};
                }
            }
        }
    }
    return {};
}

// After the names are written anew: works out the nets, which keep their ids and their classes, and says what else there is.
void finish(Design& design, const Design& before, const QList<NetName>& names, const Changes& changes, Renaming& done) {
    // A net without pins is only found again by its name.
    QHash<QUuid, const NetName*> winners;
    for (const NetName& name : names) {
        if (!winners.contains(name.net)) {
            winners.insert(name.net, &name);
        }
    }
    for (Net& net : design.circuit.nets) {
        const NetName* name = winners.value(net.id);
        const QString now = name ? changes.value({name->scope, name->signal}) : QString();
        if (!now.isEmpty() && net.pins.isEmpty()) {
            net.name = name->full.chopped(name->signal.size()) + now;
        }
    }
    const Drawn drawn = settle(design);
    done.effect = effectOf(before.circuit, design.circuit);
    const NetClasses& classes = before.circuit.classes;
    QStringList kept;
    for (const Net& net : before.circuit.nets) {
        const Net* now = netWith(design.circuit, net.id);
        if (now && now->name != net.name && now->pins == net.pins && classes.of(net) != design.circuit.classes.of(*now)) {
            design.circuit.classes.assigned.insert(net.id, classes.of(net));
            kept << QObject::tr("%1 stays in the class %2, which it had by its name.").arg(now->name, classes.of(net));
        }
    }
    if (kept.size() > 2) {
        kept = {QObject::tr("%n nets stay in the classes they had by their names.", nullptr, static_cast<int>(kept.size()))};
    }
    done.notes += kept;
    // A block that is drawn once and used several times.
    for (const Block& block : before.circuit.blocks) {
        int uses = 0;
        for (const Page& page : before.circuit.pages) {
            uses += static_cast<int>(std::ranges::count(page.uses, block.id, &electrical::BlockUse::block));
        }
        const bool inside = std::ranges::any_of(done.places, [&](const NetPlace& place) {
            const int page = pageAt(before.circuit, place.page);
            return page >= 0 && before.circuit.pages[page].block == block.id && place.kind != NetPlace::Kind::Supply;
        });
        if (uses > 1 && inside) {
            done.notes << QObject::tr("The block %1 is used %2 times: the name changes in each.").arg(block.name).arg(uses);
        }
    }
}

} // namespace

Renaming renameNet(Design& design, const QUuid& net, const QString& name, const QString& written) {
    Renaming done;
    done.to = name.trimmed();
    const Net* it = netWith(design.circuit, net);
    if (!it) {
        done.problem = QObject::tr("That net is not there any more.");
        return done;
    }
    done.from = it->name;
    done.problem = plainNameProblem(done.to);
    if (!done.problem.isEmpty()) {
        return done;
    }
    const Design before = design;
    const QList<NetName> all = namesOf(before.circuit, *before.symbols);
    QList<NetName> own;
    std::ranges::copy_if(all, std::back_inserter(own), [&](const NetName& n) { return n.net == net; });
    if (own.isEmpty()) {
        const auto spot = spotOn(design, net);
        if (!spot) {
            done.problem = QObject::tr("There is no place for a label on %1.").arg(done.from);
            return done;
        }
        const QUuid label = addLabel(design, spot->page, spot->at, done.to);
        done.places.append({NetPlace::Kind::New, spot->page, label, {}, done.to});
        finish(design, before, all, {}, done);
        return done;
    }
    Changes changes;
    if (!written.isEmpty() && own.front().signal != written) { // a name it has besides
        for (const NetName& n : own) {
            if (n.signal == written && written != done.to) {
                changes.insert({n.scope, n.signal}, done.to);
            }
        }
        done.from = written;
        done.places = rewrite(design, changes);
        finish(design, before, all, changes, done);
        return done;
    }
    if (own.front().signal == done.to) {
        return done; // it is called so
    }
    for (qsizetype count = 1; count <= own.size(); ++count) {
        changes.insert({own[count - 1].scope, own[count - 1].signal}, done.to);
        design = before;
        done.places = rewrite(design, changes);
        done.notes.clear();
        finish(design, before, all, changes, done);
        // Another of its names can come before the new one. Then that one changes as well.
        const QList<NetName> now = namesOf(design.circuit, *design.symbols);
        const auto here = [&](const NetName& n) {
            return n.signal == done.to && (n.scope == own.front().scope || n.scope.supply || n.scope.page < 0);
        };
        const auto mine = std::ranges::find_if(now, here);
        const auto first = mine == now.end() ? mine : std::ranges::find(now, mine->net, &NetName::net);
        if (first == now.end() || first->signal == done.to) {
            break;
        }
    }
    QStringList left;
    for (const NetName& n : own) {
        if (!n.port && !changes.contains({n.scope, n.signal}) && !left.contains(n.signal)) {
            left << n.signal;
        }
    }
    if (!left.isEmpty()) {
        done.notes << QObject::tr("Its other name %1 stays where it is written.").arg(listed(left));
    }
    return done;
}

Renaming renameBus(Design& design, const QUuid& page, const QUuid& label, const QString& name) {
    Renaming done;
    done.to = name.trimmed();
    const int number = pageAt(design.circuit, page);
    const auto& labels = number < 0 ? QList<Label>() : design.circuit.pages[number].labels;
    const auto it = std::ranges::find(labels, label, &Label::id);
    if (it == labels.end() || !isBus(it->text)) {
        done.problem = QObject::tr("That is not the name of a bus.");
        return done;
    }
    const Label was = *it;
    done.from = was.text;
    if (done.to.isEmpty()) {
        done.problem = QObject::tr("A bus needs a name.");
        return done;
    }
    if (!isBus(done.to)) {
        const QString longer = electrical::faultOf(done.to).isEmpty() ? electrical::withStem(was.text, done.to) : QString();
        if (longer.isEmpty()) {
            done.problem = QObject::tr("A bus needs the names of its signals, such as D[0..7] or I2C{SDA SCL}.");
            return done;
        }
        done.to = longer;
    }
    done.problem = electrical::faultOf(done.to);
    const QStringList from = signalsOf(was.text), to = signalsOf(done.to);
    if (done.problem.isEmpty() && from.size() != to.size()) {
        done.problem = QObject::tr("%1 has %2 signals and %3 has %4.").arg(was.text).arg(from.size()).arg(done.to).arg(to.size());
    }
    if (!done.problem.isEmpty()) {
        return done;
    }
    const NameScopes scopes(design.circuit);
    Changes changes;
    for (qsizetype i = 0; i < from.size(); ++i) {
        if (from[i] != to[i]) {
            changes.insert({scopes.of(number, was, from[i]), from[i]}, to[i]);
        }
    }
    const Design before = design;
    const QList<NetName> all = namesOf(before.circuit, *before.symbols);
    done.places = rewrite(design, changes, {from, done.to});
    finish(design, before, all, changes, done);
    return done;
}

} // namespace bl::board
