#include "board/CircuitCheck.h"

#include "board/Numbering.h"
#include "board/Pieces.h"
#include "doc/BoardConnectors.h"
#include "electrical/PageEdit.h"
#include "electrical/PartValue.h"
#include "electrical/Quantity.h"

#include <QObject>

#include <algorithm>
#include <array>
#include <map>
#include <unordered_map>

namespace bl::board {
namespace {

using electrical::kPinKinds;
using electrical::Symbol;
using enum PinKind;

constexpr int kMostNamed = 4; // pins in one sentence

struct PinFacts {
    PinKind kind = Unspecified;
    QString name;
    int unit = 1;
};
using SymbolPins = QHash<QString, PinFacts>; // by number

// What the check needs to know of a part. When it changes, the nets on it are looked at again.
struct PartFacts {
    QString reference, symbol;
    QList<Reference> references;
    bool fitted = true;
    bool brings = false; // a supply, from outside
    bool passes = false; // one on, from pin to pin
    bool drives = true;  // an input, through its passive pins

    bool operator==(const PartFacts&) const = default;
};

QString prefixOf(const QString& reference) {
    qsizetype end = 0;
    while (end < reference.size() && reference.at(end).isLetter()) {
        ++end;
    }
    return reference.first(end).toUpper();
}

bool among(const QString& prefix, std::initializer_list<const char*> all) {
    return std::ranges::any_of(all, [&](const char* one) { return prefix == QLatin1String(one); });
}

PartFacts factsOf(const Component& c) {
    PartFacts f{c.reference, c.symbol, c.references, !c.doNotFit};
    const QString prefix = prefixOf(c.reference);
    f.brings = doc::isConnector((prefix + QLatin1Char('1')).toStdString(), c.footprint.toStdString()); // it may have no number yet
    f.passes = among(prefix, {"F", "FB", "L", "D", "Q", "S", "SW", "JP", "K", "T"});
    f.drives = !among(prefix, {"C", "TP", "H", "MH"});
    if (prefix == QLatin1String("R")) {
        const auto ohms = electrical::amountOf(c.value, electrical::Quantity::Resistance);
        f.passes = ohms && *ohms <= 10;
    }
    return f;
}

// A pin that takes the negative supply lies on ground as often as not, and many symbols say "takes a supply" of a ground pin.
bool canBeGround(const QString& name) {
    const QString n = name.toUpper();
    return n.contains(QLatin1String("GND")) || n.startsWith(QLatin1String("VSS")) || n.startsWith(QLatin1String("VEE")) || n.startsWith(u'-') ||
           n.endsWith(u'-') || n == QLatin1String("0V") || n == QLatin1String("EP") || n == QLatin1String("PAD");
}

// --- words ---------------------------------------------------------------------------------------------

QString roleOf(PinKind kind) {
    switch (kind) {
    case Input: return QObject::tr("an input");
    case Output: return QObject::tr("an output");
    case Bidirectional: return QObject::tr("in and output");
    case TriState: return QObject::tr("a tri-state output");
    case OpenCollector: return QObject::tr("an open collector");
    case OpenEmitter: return QObject::tr("an open emitter");
    case PowerInput: return QObject::tr("takes a supply");
    case PowerOutput: return QObject::tr("gives a supply");
    case Ground: return QObject::tr("ground");
    case NotConnected: return QObject::tr("must stay open");
    case Passive: return QObject::tr("passive");
    case Unspecified: break;
    }
    return QObject::tr("not said what it is");
}

QString listOf(QStringList names) {
    const auto more = names.size() - kMostNamed;
    if (more > 1) { // "and 1 more" is no shorter than its name
        return QObject::tr("%1 and %2 more").arg(names.first(kMostNamed).join(QStringLiteral(", "))).arg(more);
    }
    const QString last = names.takeLast();
    return names.isEmpty() ? last : QObject::tr("%1 and %2").arg(names.join(QStringLiteral(", ")), last);
}

QString idText(const QUuid& id) { return id.toString(QUuid::WithoutBraces); }

QString idText(const PinRef& pin) {
    QString text;
    for (const QUuid& box : pin.path) {
        text += idText(box) + QLatin1Char('/');
    }
    return text + idText(pin.component) + QLatin1Char('.') + pin.number;
}

QString keyFor(CircuitFault fault, QStringList of) {
    of.sort();
    of.prepend(QString::fromLatin1(keyOf(fault)));
    return of.join(QLatin1Char(' '));
}

// --- names that are one slip apart ---------------------------------------------------------------------

enum class Slip { None, Case, Edge, Inside }; // where a letter differs: an end often means something, as in GND and AGND

bool areOpposites(QChar a, QChar b) { // letters that tell a pair or a row apart
    static const QStringList rows{"TR", "PN", "PM", "HL", "IO", "LR", "RGB", "RGW", "UVW", "XYZ", "ABCDEFGH"};
    return std::ranges::any_of(rows, [&](const QString& row) { return row.contains(a) && row.contains(b); });
}

Slip slipBetween(const QString& one, const QString& other) {
    const QString a = one.toUpper(), b = other.toUpper();
    if (a == b) {
        return Slip::Case;
    }
    const QString &longer = a.size() >= b.size() ? a : b, &shorter = a.size() >= b.size() ? b : a;
    if (shorter.size() < 3 || longer.size() - shorter.size() > 1) {
        return Slip::None;
    }
    qsizetype from = 0, same = 0;
    while (from < shorter.size() && longer.at(from) == shorter.at(from)) {
        ++from;
    }
    while (same < shorter.size() - from && longer.at(longer.size() - 1 - same) == shorter.at(shorter.size() - 1 - same)) {
        ++same;
    }
    const qsizetype rest = longer.size() - from - same;
    const auto at = [&](qsizetype i) { return longer.at(from + i); };
    const bool edge = from == 0 || same == 0;
    if (longer.size() > shorter.size()) {
        return rest == 1 && at(0).isLetter() ? (edge ? Slip::Edge : Slip::Inside) : Slip::None;
    }
    if (rest == 1) {
        const QChar x = at(0), y = shorter.at(from);
        return x.isLetter() && y.isLetter() && !areOpposites(x, y) ? (edge ? Slip::Edge : Slip::Inside) : Slip::None;
    }
    // Two letters that have changed places.
    return rest == 2 && at(0).isLetter() && at(1).isLetter() && at(0) == shorter.at(from + 1) && at(1) == shorter.at(from) ? Slip::Inside : Slip::None;
}

struct Alike {
    int one = 0, other = 0; // by place in the list of names
    Slip slip = Slip::None;
};

// Two such names have a text in common once each of them has lost a letter, or none.
std::vector<Alike> alikeAmong(const std::vector<DrawnName>& names) {
    std::unordered_multimap<size_t, int> known;
    known.reserve(names.size() * 8);
    std::vector<Alike> out;
    for (int i = 0; i < static_cast<int>(names.size()); ++i) {
        const DrawnName& name = names[static_cast<std::size_t>(i)];
        const QString upper = name.signal.toUpper();
        QSet<size_t> keys{qHash(upper)};
        for (qsizetype n = 0; n < upper.size() && upper.size() >= 3; ++n) {
            keys.insert(qHash(QString(upper).remove(n, 1)));
        }
        QSet<int> met;
        for (const size_t key : std::as_const(keys)) {
            const auto [from, to] = known.equal_range(key);
            for (auto it = from; it != to; ++it) {
                met.insert(it->second);
            }
        }
        for (const int j : std::as_const(met)) {
            const DrawnName& other = names[static_cast<std::size_t>(j)];
            // Names in different blocks have nothing to do with each other. Supplies hold in all.
            if (other.signal == name.signal || (other.block != name.block && !other.supply && !name.supply)) {
                continue;
            }
            if (const Slip slip = slipBetween(name.signal, other.signal); slip != Slip::None) {
                out.push_back({j, i, slip});
            }
        }
        for (const size_t key : std::as_const(keys)) {
            known.emplace(key, i);
        }
    }
    std::ranges::sort(out, {}, [](const Alike& a) { return std::pair(a.one, a.other); });
    return out;
}

} // namespace

// --- the check -----------------------------------------------------------------------------------------

struct CircuitCheck::State {
    struct Looked { // at one net
        QList<PinRef> pins;
        QString name;
        bool given = false, marked = false;
        QList<std::pair<QString, PinKind>> supplies; // that are drawn on it

        bool needs = false;  // a supply pin is on it
        bool source = false; // something on it gives a supply, or may bring one in
        bool ground = false;
        QList<PinRef> takers; // the supply pins
        std::vector<std::pair<int, Path>> through; // parts that let a supply through
        std::vector<CircuitFinding> found;
        int round = 0;
    };
    struct Place {
        int unit = 0;
        QUuid page, symbol;
    };

    // What the last list was made from. Lists that still share their contents have not changed.
    bool any = false;
    Design design;
    QHash<QUuid, int> at; // the components
    std::vector<PartFacts> parts;
    QHash<const Symbol*, SymbolPins> symbolPins;
    QHash<QUuid, Looked> nets;
    QMultiHash<QUuid, Place> places; // by component
    std::vector<DrawnName> names;
    std::vector<Alike> alike;
    std::vector<CircuitFinding> ofParts;
    QList<CircuitFinding> out;
    int round = 0, looked = 0;

    // --- what is known of parts and pins

    const SymbolPins& pinsOf(const QString& name) {
        static const SymbolPins none;
        const Symbol* symbol = design.symbols->find(name);
        if (!symbol) {
            return none;
        }
        auto it = symbolPins.find(symbol);
        if (it == symbolPins.end()) {
            SymbolPins pins;
            for (int unit = 1; unit <= symbol->units.size(); ++unit) {
                for (const Pin& pin : symbol->units.at(unit - 1).pins) {
                    pins.insert(pin.number, {pin.kind, pin.name, unit});
                }
            }
            it = symbolPins.insert(symbol, std::move(pins));
        }
        return *it;
    }

    PinFacts factsOf(const PinRef& pin) {
        const int i = at.value(pin.component, -1);
        if (i < 0) {
            return {};
        }
        PinFacts facts = pinsOf(parts[static_cast<std::size_t>(i)].symbol).value(pin.number);
        if (!parts[static_cast<std::size_t>(i)].fitted) { // nothing is there
            facts.kind = Passive;
        }
        return facts;
    }

    QString partName(const PinRef& pin) const {
        const Component* c = at.contains(pin.component) ? &design.circuit.components.at(at.value(pin.component)) : nullptr;
        return c ? referenceOf(design.circuit, *c, pin.path) : QObject::tr("a part that is gone");
    }

    QString pinName(const PinRef& pin) {
        const QString name = factsOf(pin).name;
        return (name.isEmpty() || name == pin.number ? QObject::tr("pin %1 of %2").arg(pin.number, partName(pin))
                                                     : QObject::tr("pin %1 (%3) of %2").arg(pin.number, partName(pin), name));
    }

    QString pinNames(const QList<PinRef>& pins) {
        QStringList all;
        for (const PinRef& pin : pins) {
            all << (all.size() < kMostNamed + 1 ? pinName(pin) : QString()); // the rest is only counted
        }
        return listOf(all);
    }

    static QString capital(QString text) {
        if (!text.isEmpty()) {
            text[0] = text.at(0).toUpper();
        }
        return text;
    }

    // --- one net

    void look(const Net& net, Looked& l) {
        ++looked;
        l.needs = l.source = l.ground = false;
        l.takers.clear();
        l.through.clear();
        l.found.clear();
        std::array<QList<PinRef>, kPinKinds> by;
        bool driven = net.given && !l.supplies.isEmpty();
        for (const auto& [name, kind] : l.supplies) {
            l.ground |= kind == Ground || canBeGround(name);
        }
        for (const PinRef& pin : net.pins) {
            const PinFacts facts = factsOf(pin);
            by[static_cast<std::size_t>(facts.kind)].append(pin);
            const int i = at.value(pin.component, -1);
            if (i < 0) {
                continue;
            }
            const PartFacts& part = parts[static_cast<std::size_t>(i)];
            if (part.fitted && facts.kind == Passive) {
                l.source |= part.brings;
                driven |= part.drives;
                if (part.passes) {
                    l.through.emplace_back(i, pin.path);
                }
            }
            driven |= facts.kind != Input && facts.kind != Passive;
        }
        const auto of = [&](PinKind kind) -> const QList<PinRef>& { return by[static_cast<std::size_t>(kind)]; };
        l.ground |= !of(Ground).isEmpty();
        l.source |= !of(PowerOutput).isEmpty() || !of(Output).isEmpty() || !of(OpenEmitter).isEmpty();
        for (const PinRef& pin : of(PowerInput)) {
            if (!l.ground) { // on ground it is fed, or it is a clash
                l.takers.append(pin);
            }
        }
        l.needs = !l.takers.isEmpty();

        for (int a = 0; a < kPinKinds; ++a) {
            for (int b = a; b < kPinKinds; ++b) {
                clash(net, l, by, static_cast<PinKind>(a), static_cast<PinKind>(b));
            }
        }
        if (!driven && net.pins.size() > 1 && !of(Input).isEmpty()) {
            add(l, net, CircuitFault::InputOpen, of(Input), {idText(net.id)},
                QObject::tr("Nothing drives %1: only %2 is on it.").arg(called(net), pinNames(of(Input))),
                QObject::tr("Connect an output, or a resistor to a supply or to ground. An open input takes up whatever is around it."));
        }
        if (net.pins.size() == 1 && !l.needs && !l.marked && of(NotConnected).isEmpty()) {
            add(l, net, CircuitFault::OnePin, net.pins, {idText(net.pins.front())},
                net.given ? QObject::tr("Only %1 is on the net %2.").arg(pinNames(net.pins), net.name)
                          : QObject::tr("A wire from %1 leads nowhere.").arg(pinNames(net.pins)),
                net.given ? QObject::tr("Connect another pin, or correct the name if it should be that of another net.")
                          : QObject::tr("Draw the wire to where it should end, or take it away and mark the pin as not connected."));
        }
        if (net.pins.isEmpty()) {
            add(l, net, CircuitFault::OnePin, {}, {idText(net.id)}, QObject::tr("No pin is on the net %1.").arg(net.name),
                QObject::tr("Draw a wire from a pin to it, or take the name away."));
        }
    }

    static QString called(const Net& net) { return net.given ? QObject::tr("the net %1").arg(net.name) : QObject::tr("this net"); }

    void add(Looked& l, const Net& net, CircuitFault fault, const QList<PinRef>& pins, const QStringList& key, const QString& text, const QString& help,
             FindingWeight most = FindingWeight::Error) {
        CircuitFinding f{.fault = fault, .weight = most, .text = text, .help = help, .net = net.id, .pins = pins, .key = keyFor(fault, key)};
        l.found.push_back(std::move(f));
    }

    // The pins of two kinds that may not be on one net. The smaller side is what is wrong: one output on a ground with fifty pins is one
    // finding, and stays the same one when a pin is added to the ground.
    void clash(const Net& net, Looked& l, const std::array<QList<PinRef>, kPinKinds>& by, PinKind a, PinKind b) {
        const FindingWeight weight = design.circuitRules.pair(a, b);
        if (weight == FindingWeight::Off) {
            return;
        }
        const auto none = [](const auto& list) { return list.isEmpty(); };
        QList<PinRef> one = by[static_cast<std::size_t>(a)], other = by[static_cast<std::size_t>(b)];
        // A supply or ground symbol stands for a pin of its kind.
        QStringList symbols[2];
        for (const auto& [name, kind] : l.supplies) {
            const PinKind is = kind == Ground || canBeGround(name) ? Ground : PowerInput;
            if (is == a) {
                symbols[0] << name;
            } else if (is == b) {
                symbols[1] << name;
            }
        }
        const auto fine = [&](QList<PinRef>& pins, PinKind kind, PinKind against) {
            if (kind == PowerInput && against == Ground) {
                pins.removeIf([&](const PinRef& pin) { return canBeGround(factsOf(pin).name); });
            }
        };
        fine(one, a, b);
        fine(other, b, a);
        if (a == b) {
            // One part may have the same output on several pins: of one name in one unit, or all that give a supply.
            if (a != NotConnected) {
                QSet<QString> seen;
                one.removeIf([&](const PinRef& pin) {
                    const PinFacts facts = factsOf(pin);
                    if (facts.name.isEmpty() && a != PowerOutput) {
                        return false;
                    }
                    const QString own = a == PowerOutput ? QString() : QString::number(facts.unit) + facts.name;
                    const QString key = idText(PinRef{pin.path, pin.component, own});
                    const bool again = seen.contains(key);
                    seen.insert(key);
                    return again;
                });
            }
            if (one.size() < 2) {
                return;
            }
            add(l, net, CircuitFault::PinsClash, one, keys(one, a, b, net),
                a == Output ? QObject::tr("%1 outputs are joined: %2.").arg(one.size()).arg(pinNames(one))
                            : QObject::tr("%1 pins that may not meet are joined: %2 (%3).").arg(one.size()).arg(pinNames(one), roleOf(a)),
                helpFor(a, b), weight);
            return;
        }
        if ((none(one) && none(symbols[0])) || (none(other) && none(symbols[1])) || (none(one) && none(other))) {
            return; // two symbols: see SuppliesMeet
        }
        const bool first = !one.isEmpty() && (other.isEmpty() || one.size() <= other.size());
        const QList<PinRef>&wrong = first ? one : other, &rest = first ? other : one;
        const QStringList& names = symbols[first ? 1 : 0];
        const PinKind is = first ? a : b, against = first ? b : a;
        const QString met = !names.isEmpty() ? names.join(QStringLiteral(", ")) : pinNames(rest);
        add(l, net, CircuitFault::PinsClash, wrong, keys(wrong, a, b, net),
            (is == NotConnected ? QObject::tr("%1 must stay open, and is connected to %3.").arg(capital(pinNames(wrong)), met)
             : !names.isEmpty() ? QObject::tr("%1 (%2) is on the net of %3.").arg(capital(pinNames(wrong)), roleOf(is), met)
                                : QObject::tr("%1 (%2) is joined to %3 (%4).").arg(capital(pinNames(wrong)), roleOf(is), met, roleOf(against))),
            helpFor(a, b), weight);
    }

    static QStringList keys(const QList<PinRef>& pins, PinKind a, PinKind b, const Net& net) {
        const auto word = [](PinKind kind) { return QString::fromLatin1(electrical::keyOf(kind)); };
        QStringList out{idText(net.id), word(a) + QLatin1Char('+') + word(b)};
        for (const PinRef& pin : pins) {
            out << idText(pin);
        }
        return out;
    }

    static QString helpFor(PinKind a, PinKind b) {
        if (a == NotConnected || b == NotConnected) {
            return QObject::tr("Take the wire off: the maker of the part wants this pin left alone.");
        }
        if ((a == PowerInput && b == Ground) || (a == PowerOutput && b == Ground)) {
            return QObject::tr("Connect the pin to its supply. If it belongs on ground, change what the pin does in its symbol.");
        }
        return QObject::tr("Take one of them off the net. If they never work at the same time, ignore this and say why.");
    }

    // --- all of it

    void follow(const Design& next, const Drawn& drawn) {
        looked = 0;
        if (any && design.circuit.nets == next.circuit.nets && design.circuit.pages == next.circuit.pages && design.circuit.components == next.circuit.components &&
            design.circuit.blocks == next.circuit.blocks && design.symbols == next.symbols && design.footprints == next.footprints &&
            design.circuitRules == next.circuitRules) {
            return; // only the board is another one
        }
        ++round;
        const Design before = std::exchange(design, next);
        const bool otherSymbols = !any || before.symbols != design.symbols;
        if (otherSymbols) {
            symbolPins.clear();
        }
        const bool otherPairs = !any || before.circuitRules.pairs != design.circuitRules.pairs;
        const bool otherParts = otherSymbols || !before.circuit.components.isSharedWith(design.circuit.components);
        QSet<QUuid> changed; // parts whose nets have to be looked at again
        bool boxes = before.circuit.blocks != design.circuit.blocks || before.circuit.pages.size() != design.circuit.pages.size(), moved = boxes;
        for (qsizetype i = 0; i < design.circuit.pages.size() && !boxes; ++i) {
            const Page &was = before.circuit.pages.at(i), &is = design.circuit.pages.at(i);
            boxes |= was.id != is.id || was.block != is.block || (!was.uses.isSharedWith(is.uses) && was.uses != is.uses);
            moved |= boxes || (!was.symbols.isSharedWith(is.symbols) && was.symbols != is.symbols);
        }
        if (otherParts) {
            const auto wasAt = std::exchange(at, {});
            const auto were = std::exchange(parts, {});
            at.reserve(design.circuit.components.size());
            parts.reserve(static_cast<std::size_t>(design.circuit.components.size()));
            for (const Component& c : std::as_const(design.circuit.components)) {
                const int was = wasAt.value(c.id, -1);
                at.insert(c.id, static_cast<int>(parts.size()));
                parts.push_back(board::factsOf(c));
                if (was < 0 || were[static_cast<std::size_t>(was)] != parts.back()) {
                    changed.insert(c.id);
                }
            }
        }
        const bool all = !any || otherSymbols || otherPairs || (boxes && !design.circuit.blocks.isEmpty());
        if (moved || otherParts || !any) {
            places.clear();
            places.reserve(design.circuit.components.size());
            for (const Page& page : std::as_const(design.circuit.pages)) {
                for (const electrical::PlacedSymbol& s : page.symbols) {
                    places.insert(s.part, {s.unit, page.id, s.id});
                }
            }
            lookAtParts(drawn);
        } else if (before.footprints != design.footprints) {
            lookAtParts(drawn);
        }

        QHash<QUuid, QList<std::pair<QString, PinKind>>> supplies;
        for (const DrawnName& name : drawn.names) {
            if (name.supply && !name.net.isNull()) {
                supplies[name.net].append({name.signal, *name.supply});
            }
        }
        for (const Net& net : std::as_const(design.circuit.nets)) {
            Looked& l = nets[net.id];
            const auto own = supplies.value(net.id);
            const bool same = l.round > 0 && !all && l.name == net.name && l.given == net.given && l.marked == net.openMark && l.supplies == own &&
                              (l.pins.isSharedWith(net.pins) || l.pins == net.pins) &&
                              (changed.isEmpty() || std::ranges::none_of(net.pins, [&](const PinRef& pin) { return changed.contains(pin.component); }));
            l.round = round;
            if (!same) {
                l.pins = net.pins;
                l.name = net.name;
                l.given = net.given;
                l.marked = net.openMark;
                l.supplies = own;
                look(net, l);
            }
        }
        nets.removeIf([&](QHash<QUuid, Looked>::iterator it) { return it.value().round != round; });
        lookAtNames(drawn);
        gather(drawn);
        any = true;
    }

    void lookAtParts(const Drawn&) {
        ofParts.clear();
        const auto add = [&](CircuitFault fault, const Component& c, QStringList key, const QString& text, const QString& help) {
            CircuitFinding f{.fault = fault, .text = text, .help = help, .key = keyFor(fault, key << idText(c.id))};
            f.pins.append(PinRef{{}, c.id, {}});
            ofParts.push_back(std::move(f));
        };
        for (const Component& c : std::as_const(design.circuit.components)) {
            const QString prefix = prefixOf(c.reference), name = c.reference.isEmpty() ? QObject::tr("A component") : c.reference;
            const Symbol* symbol = design.symbols->find(c.symbol);
            if (!symbol) {
                add(CircuitFault::NoSymbol, c, {}, QObject::tr("%1 has no symbol, so nothing can be connected to it.").arg(name),
                    c.symbol.isEmpty() ? QObject::tr("Place the component again from the library.")
                                       : QObject::tr("The design has no symbol \"%1\". Update the component from the library.").arg(c.symbol));
            }
            if (c.footprint.isEmpty() || !design.footprints.contains(c.footprint)) {
                add(CircuitFault::NoFootprint, c, {}, c.footprint.isEmpty() ? QObject::tr("%1 has no footprint, so it cannot go on the board.").arg(name)
                                                                          : QObject::tr("The footprint \"%2\" of %1 is not in the design.").arg(name, c.footprint),
                    QObject::tr("Choose a footprint in Edit Component."));
            }
            if (c.value.trimmed().isEmpty() && c.partNumber.trimmed().isEmpty() && !among(prefix, {"TP", "H", "MH", "FID", "JP"})) {
                add(CircuitFault::NoValue, c, {}, QObject::tr("%1 has neither a value nor a part number.").arg(name),
                    QObject::tr("Give it one in Edit Component. Without it nobody knows what to buy."));
            }
        }
        for (const auto& [id, units] : waitingPieces(design)) {
            const Component& c = design.circuit.components.at(at.value(id));
            const Symbol* symbol = design.symbols->find(c.symbol);
            QStringList names, key;
            bool supply = false;
            for (const int unit : units) {
                names << nameOf(design, c, unit);
                key << QString::number(unit);
                supply |= std::ranges::any_of(symbol->units.at(unit - 1).pins, [](const Pin& pin) { return pin.kind == PowerInput || pin.kind == Ground; });
            }
            add(CircuitFault::PieceMissing, c, key,
                supply ? QObject::tr("%1 is not placed, so %2 has no supply.").arg(listOf(names), c.reference)
                       : QObject::tr("%1 is not placed, so its pins are open.").arg(listOf(names)),
                QObject::tr("Place it. Tie the inputs of a gate that is not used to ground or to a supply."));
        }
        // Said once for all parts of one name.
        std::map<QString, QList<QUuid>> wrong;
        const auto problems = referenceProblems(design.circuit);
        for (const Component& c : std::as_const(design.circuit.components)) {
            if (problems.contains(c.id)) {
                const bool waits = c.reference.isEmpty() || c.reference.endsWith(u'?');
                wrong[waits ? c.reference + idText(c.id) : problems.value(c.id)].append(c.id);
            }
        }
        for (const auto& [why, ids] : wrong) {
            const Component& c = design.circuit.components.at(at.value(ids.front()));
            QStringList key;
            for (const QUuid& id : ids.sliced(1)) {
                key << idText(id);
            }
            const bool waits = c.reference.isEmpty() || c.reference.endsWith(u'?');
            add(CircuitFault::Reference, c, key, waits ? QObject::tr("%1 has no number yet.").arg(c.reference.isEmpty() ? QObject::tr("A component") : c.reference) : problems.value(c.id),
                QObject::tr("Number the components, or type another reference in Edit Component."));
            for (const QUuid& id : ids.sliced(1)) {
                ofParts.back().pins.append(PinRef{{}, id, {}});
            }
        }
    }

    void lookAtNames(const Drawn& drawn) {
        const bool same = any && std::ranges::equal(names, drawn.names, [](const DrawnName& a, const DrawnName& b) {
                              return a.signal == b.signal && a.block == b.block && a.supply.has_value() == b.supply.has_value();
                          });
        names = drawn.names;
        if (!same) {
            alike = alikeAmong(names);
        }
    }

    // Supplies go through fuses and the like. Ground is no way: everything lies on it.
    QSet<QUuid> unfed() const {
        QHash<QUuid, int> number;
        std::vector<int> up;
        std::vector<char> fed;
        const auto root = [&](int i) {
            while (up[static_cast<std::size_t>(i)] != i) {
                i = up[static_cast<std::size_t>(i)] = up[static_cast<std::size_t>(up[static_cast<std::size_t>(i)])];
            }
            return i;
        };
        if (std::ranges::none_of(nets, [](const Looked& l) { return l.needs && !l.source; })) {
            return {};
        }
        QHash<std::pair<int, Path>, int> first; // the net a part was met on
        for (const auto& [id, l] : nets.asKeyValueRange()) {
            if (l.ground) {
                continue;
            }
            const int own = static_cast<int>(up.size());
            number.insert(id, own);
            up.push_back(own);
            fed.push_back(l.source);
            for (const auto& part : l.through) {
                const auto [it, isNew] = first.tryEmplace(part, own);
                if (!isNew) {
                    const int a = root(*it), b = root(own);
                    up[static_cast<std::size_t>(a)] = b;
                    fed[static_cast<std::size_t>(b)] |= fed[static_cast<std::size_t>(a)];
                }
            }
        }
        QSet<QUuid> out;
        for (const auto& [id, l] : nets.asKeyValueRange()) {
            if (l.needs && !fed[static_cast<std::size_t>(root(number.value(id)))]) {
                out.insert(id);
            }
        }
        return out;
    }

    void gather(const Drawn& drawn) {
        out.clear();
        const auto put = [&](CircuitFinding f) { out.append(std::move(f)); };
        const QSet<QUuid> without = unfed();
        for (const Net& net : std::as_const(design.circuit.nets)) {
            const auto it = nets.constFind(net.id);
            for (const CircuitFinding& f : it->found) {
                put(f);
            }
            if (without.contains(net.id)) {
                put({.fault = CircuitFault::SupplyOpen,
                     .text = QObject::tr("Nothing feeds %1, and %2 takes its supply from it.").arg(called(net), pinNames(it->takers)),
                     .help = QObject::tr("Connect it to the output of a regulator, to a battery or to a connector. If it is fed in another way, ignore this and say how."),
                     .net = net.id,
                     .pins = it->takers,
                     .key = keyFor(CircuitFault::SupplyOpen, {idText(net.id)})});
            }
        }
        for (const OpenPin& open : drawn.open) {
            const int i = at.value(open.pin.component, -1);
            if (open.marked || i < 0 || !parts[static_cast<std::size_t>(i)].fitted) {
                continue;
            }
            const PinKind kind = factsOf(open.pin).kind;
            if (kind == NotConnected || among(prefixOf(parts[static_cast<std::size_t>(i)].reference), {"H", "MH", "FID"})) {
                continue;
            }
            const CircuitFault fault = kind == PowerInput || kind == Ground ? CircuitFault::SupplyOpen : kind == Input ? CircuitFault::InputOpen : CircuitFault::PinOpen;
            put({.fault = fault,
                 .text = QObject::tr("%1 (%2) is connected to nothing.").arg(capital(pinName(open.pin)), roleOf(kind)),
                 .help = fault == CircuitFault::SupplyOpen ? QObject::tr("Connect it. A part without its supply, or without one of its grounds, does not work.")
                         : fault == CircuitFault::InputOpen ? QObject::tr("Connect it, or tie it to a supply or to ground. If the maker allows it to stay open, mark it as not connected.")
                                                            : QObject::tr("Connect it, or mark it as not connected if it should stay open."),
                 .pins = {open.pin},
                 .key = keyFor(fault, {idText(open.pin)})});
        }
        out += QList<CircuitFinding>(ofParts.begin(), ofParts.end());
        for (const Alike& a : alike) {
            const DrawnName &one = names[static_cast<std::size_t>(a.one)], &other = names[static_cast<std::size_t>(a.other)];
            if (one.net == other.net) {
                continue; // joined after all
            }
            const auto pinsOn = [&](const DrawnName& name) { const auto it = nets.constFind(name.net); return it == nets.cend() ? qsizetype(0) : it->pins.size(); };
            const qsizetype pins[2]{pinsOn(one), pinsOn(other)};
            // Many names differ by one letter on purpose. It is a slip when one of them stands there without a partner.
            if (a.slip != Slip::Case && std::min(pins[0], pins[1]) > 1 && (a.slip == Slip::Edge || std::min(one.times, other.times) > 1)) {
                continue;
            }
            const bool first = std::tuple(one.times, pins[0]) < std::tuple(other.times, pins[1]);
            const DrawnName &rare = first ? one : other, &known = first ? other : one;
            put({.fault = CircuitFault::NamesAlike,
                 .text = a.slip == Slip::Case ? QObject::tr("%1 and %2 differ only in capital letters, and are two nets.").arg(rare.signal, known.signal)
                                              : QObject::tr("%1 is nearly the same as %2, and is another net.").arg(rare.signal, known.signal),
                 .help = QObject::tr("Correct the name if they are meant to be one net."),
                 .item = rare.item,
                 .net = rare.net,
                 .key = keyFor(CircuitFault::NamesAlike, {one.signal, other.signal})});
        }
        for (const BusGap& gap : drawn.gaps) {
            put({.fault = CircuitFault::BusGap,
                 .text = QObject::tr("No wire takes %1 from the bus %2.").arg(listOf(gap.missing), gap.bus),
                 .help = QObject::tr("Draw the wires that are missing, or name only the signals the bus has."),
                 .item = gap.item,
                 .key = keyFor(CircuitFault::BusGap, QStringList{idText(gap.item)} + gap.missing)});
        }
        for (const Finding& f : drawn.findings) {
            if (f.kind == Finding::NoSymbol && std::ranges::any_of(ofParts, [&](const CircuitFinding& own) { return own.fault == CircuitFault::NoSymbol; })) {
                continue; // said of the part
            }
            const CircuitFault fault = f.kind == Finding::MarkInUse ? CircuitFault::MarkInUse : f.kind == Finding::SuppliesMeet ? CircuitFault::SuppliesMeet
                                       : f.kind == Finding::NoSymbol ? CircuitFault::NoSymbol : CircuitFault::Drawing;
            put({.fault = fault,
                 .text = f.text.endsWith(u'.') ? f.text : f.text + QLatin1Char('.'),
                 .help = fault == CircuitFault::MarkInUse      ? QObject::tr("Take the mark away, or the wire.")
                         : fault == CircuitFault::SuppliesMeet ? QObject::tr("Take them apart. If they are one supply, give it one name.")
                                                               : QObject::tr("Correct the drawing there, or take it away."),
                 .item = f.item,
                 .key = keyFor(fault, fault == CircuitFault::Drawing ? QStringList{idText(f.item), f.text} : QStringList{idText(f.item)})});
        }
        finish();
    }

    void finish() {
        const CircuitRules& rules = design.circuitRules;
        QSet<QUuid> wanted;
        out.removeIf([&](const CircuitFinding& f) { return rules.weight(f.fault) == FindingWeight::Off; });
        for (CircuitFinding& f : out) {
            f.weight = std::min(f.weight, rules.weight(f.fault));
            if (!rules.ignored.isEmpty()) {
                f.ignored = rules.ignored.value(f.key);
            }
            if (f.item.isNull() && !f.pins.isEmpty()) { // the symbol with the first of its pins
                const PinRef& pin = f.pins.front();
                const Component* c = at.contains(pin.component) ? &design.circuit.components.at(at.value(pin.component)) : nullptr;
                const Symbol* symbol = c ? design.symbols->find(c->symbol) : nullptr;
                for (auto it = places.constFind(pin.component); it != places.cend() && it.key() == pin.component; ++it) {
                    const bool has = symbol && it->unit >= 1 && it->unit <= symbol->units.size() &&
                                     std::ranges::any_of(symbol->units.at(it->unit - 1).pins, [&](const Pin& own) { return own.number == pin.number; });
                    if (f.item.isNull() || has) {
                        f.item = it->symbol;
                        f.page = it->page;
                    }
                }
            } else if (f.item.isNull() && !f.net.isNull()) { // a name without pins
                const auto it = std::ranges::find(names, f.net, &DrawnName::net);
                f.item = it == names.end() ? QUuid() : it->item;
            }
            if (f.page.isNull() && !f.item.isNull()) {
                wanted.insert(f.item);
            }
        }
        if (!wanted.isEmpty()) {
            QHash<QUuid, QUuid> where;
            for (const Page& page : std::as_const(design.circuit.pages)) {
                const auto note = [&](const auto& list) {
                    for (const auto& one : list) {
                        if (wanted.contains(one.id)) {
                            where.insert(one.id, page.id);
                        }
                    }
                };
                note(page.symbols), note(page.lines), note(page.junctions), note(page.labels), note(page.supplies), note(page.openMarks), note(page.uses);
            }
            for (CircuitFinding& f : out) {
                if (f.page.isNull()) {
                    f.page = where.value(f.item);
                }
            }
        }
        std::ranges::stable_sort(out, {}, [](const CircuitFinding& f) { return std::pair(f.fault, f.weight == FindingWeight::Error ? 0 : 1); });
    }
};

CircuitCheck::CircuitCheck() : m(std::make_unique<State>()) {}
CircuitCheck::~CircuitCheck() = default;
int CircuitCheck::looked() const { return m->looked; }

const QList<CircuitFinding>& CircuitCheck::follow(const Design& design, const Drawn& drawn) {
    m->follow(design, drawn);
    return m->out;
}

QString summaryOf(const QList<CircuitFinding>& findings) {
    int errors = 0, warnings = 0;
    for (const CircuitFinding& f : findings) {
        if (f.ignored.isEmpty()) {
            ++(f.weight == FindingWeight::Error ? errors : warnings);
        }
    }
    QStringList parts;
    if (errors) {
        parts << (errors == 1 ? QObject::tr("1 error") : QObject::tr("%1 errors").arg(errors));
    }
    if (warnings) {
        parts << (warnings == 1 ? QObject::tr("1 warning") : QObject::tr("%1 warnings").arg(warnings));
    }
    return parts.isEmpty() ? QObject::tr("Nothing found") : parts.join(QStringLiteral(", "));
}

bool ignoreFinding(Design& design, const QString& key, const QString& reason) {
    auto& ignored = design.circuitRules.ignored;
    if (reason.trimmed().isEmpty()) {
        return ignored.remove(key) > 0;
    }
    ignored.insert(key, reason.trimmed());
    return true;
}

bool markOpen(Design& design, const CircuitFinding& finding) {
    bool any = false;
    if (finding.fault != CircuitFault::PinOpen && finding.fault != CircuitFault::InputOpen && finding.fault != CircuitFault::SupplyOpen) {
        return false;
    }
    for (const PinRef& pin : finding.pins) {
        const Component* c = component(design.circuit, pin.component);
        for (Page& page : design.circuit.pages) {
            for (const electrical::PlacedSymbol& s : std::as_const(page.symbols)) {
                if (!c || s.part != c->id) {
                    continue;
                }
                for (const Pin& own : design.symbols->pins(c->symbol, s.unit)) {
                    if (own.number == pin.number && finding.net.isNull()) {
                        page.openMarks.append({QUuid::createUuid(), s.pose.apply(own.at)});
                        any = true;
                    }
                }
            }
        }
    }
    return any;
}

} // namespace bl::board
