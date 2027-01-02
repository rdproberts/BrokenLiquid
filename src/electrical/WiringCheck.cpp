#include "electrical/WiringCheck.h"

#include "doc/BoardConnectors.h"
#include "electrical/WiringDocument.h"

#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <map>

namespace bl::electrical {
namespace {

struct End { // a pin with what is known of it
    const Device* device = nullptr;
    const DevicePin* pin = nullptr;
    Said said; // by its kind, or else by its name
    int plug = -1, place = 0; // which connector, and the how manieth pin of it; 0: its number is none

    const QString& name() const { return pin->signal.isEmpty() ? pin->name : pin->signal; }
};

QString tell(const End& e) {
    const QString at = e.device->tag + QLatin1Char('.') + e.pin->number;
    return e.name().isEmpty() ? at : QObject::tr("%1 (%2)").arg(e.name(), at);
}

QString mm(double value) { return QString::number(value, 'f', value < 10 ? 2 : 1).remove(QRegularExpression(QStringLiteral("\\.?0+$"))); }

bool differ(const Said& a, const Said& b) { // in voltage, by more than what names round off
    return a.volts && b.volts && std::abs(*a.volts - *b.volts) > 0.051 * std::max(std::abs(*a.volts), std::abs(*b.volts));
}

// Whether two pins look as if they belonged together. Null: their names do not say.
std::optional<bool> belong(const End& a, const End& b) {
    if (!a.name().isEmpty() && a.name().compare(b.name(), Qt::CaseInsensitive) == 0) {
        return a.said.meaning != SignalMeaning::Sends && a.said.meaning != SignalMeaning::Receives;
    }
    using enum SignalMeaning;
    const SignalMeaning x = a.said.meaning, y = b.said.meaning;
    if (x != Nothing && y != Nothing) {
        return x == Sends ? y == Receives : x == Receives ? y == Sends : x == y && !differ(a.said, b.said);
    }
    return a.name().isEmpty() || b.name().isEmpty() ? std::nullopt : std::optional(false);
}

// K1, K01 and k-1 are the same to somebody who reads a list aloud.
QString spoken(const QString& tag) {
    QString out;
    for (const QChar c : tag.toCaseFolded()) {
        if (c.isSpace() || c == QLatin1Char('-') || c == QLatin1Char('_') || c == QLatin1Char('.')) {
            continue;
        }
        if (c.isDigit() && !out.isEmpty() && out.back() == QLatin1Char('0') && (out.size() == 1 || !out.at(out.size() - 2).isDigit())) {
            out.chop(1); // zeros in front of a number
        }
        out += c;
    }
    return out;
}

QString keyed(WiringFault fault, std::initializer_list<QUuid> ids) {
    QStringList parts{QString::fromLatin1(keyOf(fault))};
    for (const QUuid& id : ids) {
        parts << id.toString(QUuid::WithoutBraces);
    }
    return parts.join(QLatin1Char('|'));
}

class Look {
public:
    Look(const WiringDocument& document, const WiringFit& fit) : m_doc(document), m_p(document.project()), m_rules(document.project().rules), m_fit(fit) {
        m_ends.reserve(2 * m_p.wires.size());
        QHash<QString, Said> known;
        const auto said = [&](const QString& name) {
            const auto it = known.constFind(name);
            return it != known.cend() ? *it : *known.insert(name, saidBy(name, m_rules.words));
        };
        for (const Device& d : m_p.devices) {
            QHash<QString, int> plugs;
            for (const DevicePin& pin : d.pins) {
                End e{&d, &pin, said(pin.signal.isEmpty() ? pin.name : pin.signal)};
                if (pin.kind == PinKind::Ground) {
                    e.said = {SignalMeaning::Ground, {}};
                } else if (pin.kind == PinKind::PowerInput || pin.kind == PinKind::PowerOutput) {
                    e.said.meaning = SignalMeaning::Supply;
                } else if (pin.kind == PinKind::Input || pin.kind == PinKind::Output) {
                    e.said = {pin.kind == PinKind::Input ? SignalMeaning::Receives : SignalMeaning::Sends, {}};
                }
                const qsizetype dot = pin.number.lastIndexOf(QLatin1Char('.'));
                e.place = QStringView(pin.number).mid(dot + 1).toInt();
                const QString plug = pin.number.left(std::max<qsizetype>(dot, 0));
                auto at = plugs.constFind(plug);
                if (at == plugs.cend()) {
                    at = plugs.insert(plug, static_cast<int>(m_plugs.size()));
                    m_plugs.push_back({plug.isEmpty() ? d.tag : d.tag + QLatin1Char('.') + plug, {}});
                }
                e.plug = *at;
                m_plugs[static_cast<std::size_t>(e.plug)].pins.insert(e.place, pin.id);
                m_ends.insert(pin.id, e);
            }
        }
        for (const Wire& w : m_p.wires) {
            m_wires.insert(w.id, &w);
            for (const QUuid& end : {w.from, w.to}) {
                if (!end.isNull()) {
                    m_on[end] << &w;
                }
            }
        }
    }

    QList<WiringFinding> all() {
        joined();
        plugs();
        pins();
        wires();
        alike();
        fit();
        files();
        std::ranges::stable_sort(m_found, [](const WiringFinding& a, const WiringFinding& b) {
            return std::pair(a.fault, -int(a.weight)) < std::pair(b.fault, -int(b.weight));
        });
        return std::move(m_found);
    }

private:
    struct Plug {
        QString name;
        QHash<int, QUuid> pins; // by their place
    };

    void add(WiringFinding f, FindingWeight most = FindingWeight::Error) {
        f.weight = std::min(m_rules.weight(f.fault), most);
        if (f.weight != FindingWeight::Off) {
            f.ignored = m_rules.ignored.value(f.key);
            m_found << std::move(f);
        }
    }
    const End* end(const QUuid& id) const {
        const auto it = m_ends.constFind(id);
        return it == m_ends.cend() ? nullptr : &*it;
    }
    QStringList numbers(const QList<QUuid>& wires) const {
        QStringList out;
        for (const QUuid& id : wires) {
            if (out.size() == 6 && wires.size() > 7) {
                out << QObject::tr("%1 more").arg(wires.size() - 6);
                break;
            }
            out << (m_wires.contains(id) ? m_wires.value(id)->number : QString());
        }
        return out;
    }
    QList<QUuid> idsOn(const QUuid& pin) const {
        QList<QUuid> ids;
        for (const Wire* w : m_on.value(pin)) {
            ids << w->id;
        }
        return ids;
    }
    QString wireText(const QList<QUuid>& wires) const {
        return wires.size() == 1 ? QObject::tr("Wire %1").arg(numbers(wires).front()) : QObject::tr("Wires %1").arg(numbers(wires).join(QStringLiteral(", ")));
    }

    // Two things that may not be on one signal: the wires that join them directly, or else the first two.
    template <class Bad> void meet(const Signal& signal, WiringFault fault, FindingWeight most, const End& one, const End& other, const QString& how, const QString& help, Bad&& bad) {
        bool direct = false;
        for (const QUuid& id : signal.wires) {
            const Wire& w = *m_wires.value(id);
            const End *a = end(w.from), *b = end(w.to);
            if (a && b && a != b && (bad(*a, *b) || bad(*b, *a))) {
                direct = true;
                add({fault, {}, QObject::tr("Wire %1 joins %2 to %3.").arg(w.number, tell(*a), tell(*b)), help, {id}, {a->pin->id, b->pin->id}, {}, keyed(fault, {id, a->pin->id, b->pin->id}), {}}, most);
            }
        }
        if (!direct) {
            QList<QUuid> both;
            for (const End* e : {&one, &other}) {
                both << idsOn(e->pin->id);
            }
            add({fault, {}, how.arg(tell(one), tell(other)), help, both, {one.pin->id, other.pin->id}, {}, keyed(fault, {one.pin->id, other.pin->id}), {}}, most);
        }
    }

    void joined() {
        for (const Signal& signal : m_doc.connections().groups) {
            if (signal.pins.size() < 2) {
                continue;
            }
            const End *ground = nullptr, *supply = nullptr, *volts = nullptr, *others = nullptr, *sends = nullptr;
            std::array<const End*, kPinKinds> first{};
            std::array<const End*, kPinKinds> second{};
            bool sentTwice = false, onlyReceives = true;
            const End* sendsToo = nullptr;
            const End* receives = nullptr;
            const End* receivesToo = nullptr;
            for (const QUuid& id : signal.pins) {
                const End& e = *end(id);
                const auto kind = static_cast<std::size_t>(e.pin->kind);
                (first[kind] ? second[kind] : first[kind]) = second[kind] ? second[kind] : &e;
                switch (e.said.meaning) {
                case SignalMeaning::Ground: ground = ground ? ground : &e; break;
                case SignalMeaning::Supply:
                    supply = supply ? supply : &e;
                    if (e.said.volts) {
                        volts = volts ? volts : &e;
                        others = !others && differ(volts->said, e.said) ? &e : others;
                    }
                    break;
                case SignalMeaning::Sends:
                    if (!sends) {
                        sends = &e;
                    } else if (e.device != sends->device && !sentTwice && !(e.pin->kind == PinKind::Output && sends->pin->kind == PinKind::Output)) {
                        sentTwice = true;
                        sendsToo = &e;
                    }
                    break;
                case SignalMeaning::Receives:
                    if (!receives) {
                        receives = &e;
                    } else if (e.device != receives->device) {
                        receivesToo = receivesToo ? receivesToo : &e;
                    }
                    break;
                case SignalMeaning::Nothing: break;
                }
                onlyReceives &= e.said.meaning == SignalMeaning::Receives;
            }
            if (ground && supply) {
                meet(signal, WiringFault::SupplyToGround, FindingWeight::Error, *supply, *ground, QObject::tr("%1 is joined to %2."),
                     QObject::tr("This shorts the supply as soon as it is switched on. Compare the pins with the drawings of both sides and move the wire."),
                     [](const End& a, const End& b) { return a.said.meaning == SignalMeaning::Supply && b.said.meaning == SignalMeaning::Ground; });
            }
            if (others) {
                meet(signal, WiringFault::SuppliesMeet, FindingWeight::Error, *volts, *others, QObject::tr("%1 is joined to %2, which has another voltage."),
                     QObject::tr("The higher one can destroy what runs on the lower one. Move the wire to the supply of the same voltage."),
                     [](const End& a, const End& b) { return a.said.meaning == SignalMeaning::Supply && b.said.meaning == SignalMeaning::Supply && differ(a.said, b.said); });
            }
            for (int a = 0; a < kPinKinds; ++a) {
                for (int b = a; b < kPinKinds; ++b) {
                    const auto one = static_cast<PinKind>(a), other = static_cast<PinKind>(b);
                    const End* x = first[static_cast<std::size_t>(a)];
                    const End* y = a == b ? second[static_cast<std::size_t>(a)] : first[static_cast<std::size_t>(b)];
                    const FindingWeight weight = m_rules.pairs.of(one, other);
                    if (!x || !y || weight == FindingWeight::Off || one == PinKind::NotConnected || other == PinKind::NotConnected) {
                        continue; // the last ones are told of by themselves
                    }
                    if (x->said.meaning == SignalMeaning::Ground ? y->said.meaning == SignalMeaning::Supply : x->said.meaning == SignalMeaning::Supply && y->said.meaning == SignalMeaning::Ground) {
                        continue; // said already
                    }
                    const bool supplies = one == PinKind::PowerOutput && other == PinKind::PowerOutput;
                    if (supplies && others) {
                        continue;
                    }
                    meet(signal, supplies ? WiringFault::SuppliesMeet : WiringFault::PinsClash, weight, *x, *y,
                         supplies ? QObject::tr("%1 and %2 both give power, and are joined.") : QObject::tr("%1 is joined to %2."),
                         supplies ? QObject::tr("One feeds the other. Leave one of them out, or put diodes or a switch between them.")
                                  : QObject::tr("One is \"%1\", the other \"%2\". Check which way the signal goes, or ignore this if only one of them is active at a time.").arg(titleOf(one), titleOf(other)),
                         [&](const End& p, const End& q) { return p.pin->kind == one && q.pin->kind == other; });
                }
            }
            const QString direction = QObject::tr("One side usually sends where the other receives. If both names are meant from the same side, as on a cable, ignore this.");
            if (sentTwice) {
                add({WiringFault::SameDirection, {}, QObject::tr("%1 and %2 both seem to send.").arg(tell(*sends), tell(*sendsToo)), direction, idsOn(sends->pin->id),
                     {sends->pin->id, sendsToo->pin->id}, {}, keyed(WiringFault::SameDirection, {sends->pin->id, sendsToo->pin->id}), {}});
            } else if (onlyReceives && receivesToo) {
                add({WiringFault::SameDirection, {}, QObject::tr("%1 and %2 both seem to receive, and nothing sends.").arg(tell(*receives), tell(*receivesToo)), direction, idsOn(receives->pin->id),
                     {receives->pin->id, receivesToo->pin->id}, {}, keyed(WiringFault::SameDirection, {receives->pin->id, receivesToo->pin->id}), {}});
            }
        }
    }

    void plugs() {
        struct Line {
            const End *a, *b;
            const Wire* wire;
        };
        std::map<std::pair<int, int>, std::vector<Line>> between;
        for (const Wire& w : m_p.wires) {
            const End *a = end(w.from), *b = end(w.to);
            if (a && b && a->plug != b->plug) {
                if (a->plug > b->plug) {
                    std::swap(a, b);
                }
                between[{a->plug, b->plug}].push_back({a, b, &w});
            }
        }
        for (const auto& [key, lines] : between) {
            const Plug &one = m_plugs[static_cast<std::size_t>(key.first)], &other = m_plugs[static_cast<std::size_t>(key.second)];
            if (lines.size() < 2) {
                continue;
            }
            const int sum = lines.front().a->place + lines.front().b->place;
            int now = 0, straight = 0;
            bool turned = lines.size() >= 3;
            for (const Line& l : lines) {
                turned &= l.a->place > 0 && l.b->place > 0 && l.a->place + l.b->place == sum;
                now += belong(*l.a, *l.b).value_or(false);
                const End* across = end(other.pins.value(l.a->place));
                straight += across && belong(*l.a, *across).value_or(false);
            }
            if (turned && straight > now && straight >= 2) {
                QList<QUuid> wires;
                for (const Line& l : lines) {
                    wires << l.wire->id;
                }
                add({WiringFault::PlugTurned, {}, QObject::tr("%1 and %2 look as if one of them were counted from the wrong end.").arg(one.name, other.name),
                     QObject::tr("The wires go from the first pin to the last, and the names of the signals would match the other way round. Look where pin 1 is on both plugs, and turn the numbers round on one side."),
                     wires, {}, lines.front().a->device->id, keyed(WiringFault::PlugTurned, {lines.front().a->device->id, lines.front().b->device->id}) + QLatin1Char('|') + one.name + QLatin1Char('|') + other.name, {}});
                continue;
            }
            // SDA to SCL, and SCL to SDA.
            QHash<QString, const Line*> byName;
            for (const Line& l : lines) {
                byName.insert(l.a->name().toCaseFolded(), &l);
            }
            for (const Line& l : lines) {
                const QString a = l.a->name().toCaseFolded(), b = l.b->name().toCaseFolded();
                const Line* back = a.isEmpty() || b.isEmpty() || a >= b ? nullptr : byName.value(b);
                if (!back || back->b->name().toCaseFolded() != a) {
                    continue;
                }
                const auto hasWay = [](const End& e) { return e.said.meaning == SignalMeaning::Sends || e.said.meaning == SignalMeaning::Receives; };
                const auto isPower = [](const End& e) { return e.said.meaning == SignalMeaning::Ground || e.said.meaning == SignalMeaning::Supply; };
                if ((hasWay(*l.a) && hasWay(*l.b)) || (isPower(*l.a) && isPower(*l.b))) {
                    continue; // as it should be, or told of already
                }
                add({WiringFault::NamesCrossed, {}, QObject::tr("%1 and %2 have changed places between %3 and %4.").arg(l.a->name(), l.b->name(), one.name, other.name),
                     QObject::tr("Wire %1 goes to %2, and wire %3 to %4. Exchange the two on one side.").arg(l.wire->number, tell(*l.b), back->wire->number, tell(*back->b)),
                     {l.wire->id, back->wire->id}, {}, {}, keyed(WiringFault::NamesCrossed, {l.wire->id, back->wire->id}), {}});
            }
        }
    }

    void pins() {
        if (m_p.wires.isEmpty()) {
            return; // nothing is wired yet
        }
        for (const Device& d : m_p.devices) {
            const WiringFit::Place place = m_fit.devices.value(d.id);
            const auto isWired = [&](const DevicePin& pin) { return m_on.contains(pin.id); };
            if (!d.pins.isEmpty() && std::ranges::none_of(d.pins, isWired)) {
                add({WiringFault::PinOpen, {}, QObject::tr("%1 has no wire.").arg(d.tag), QObject::tr("Connect it, or take it out of the project."), {}, {}, d.id, keyed(WiringFault::PinOpen, {d.id}), {}});
                continue;
            }
            const End* ground = nullptr;
            bool grounded = false;
            for (const DevicePin& pin : d.pins) {
                const End& e = *end(pin.id);
                const QList<QUuid> on = idsOn(pin.id);
                if (e.said.meaning == SignalMeaning::Ground) {
                    grounded |= !on.isEmpty();
                    ground = ground ? ground : &e;
                }
                if (pin.kind == PinKind::NotConnected && !on.isEmpty()) {
                    add({WiringFault::PinInUse, {}, QObject::tr("%1 on %2, which must stay open.").arg(wireText(on), tell(e)), QObject::tr("The maker says that this pin is not to be connected. Move the wire."), on, {pin.id}, {},
                         keyed(WiringFault::PinInUse, {pin.id}), {}});
                }
                const bool asks = pin.kind == PinKind::PowerInput || pin.kind == PinKind::Ground || pin.kind == PinKind::Input;
                if (asks && on.isEmpty()) {
                    add({WiringFault::PinOpen, {}, QObject::tr("%1 has no wire.").arg(tell(e)),
                         pin.kind == PinKind::Input ? QObject::tr("An open input can be anything. Connect it to what drives it.") : QObject::tr("The device needs it to work. Connect it."), {}, {pin.id}, {},
                         keyed(WiringFault::PinOpen, {pin.id}), {}});
                    grounded |= pin.kind == PinKind::Ground; // that is said then
                }
                const bool connector = place.connector || !pin.source.isEmpty() || doc::isConnector(d.tag.toStdString(), {});
                const int takes = place.wiresPerPin > 0 ? place.wiresPerPin : connector ? 1 : 0;
                if (takes && on.size() > takes) {
                    add({WiringFault::PinFull, {}, QObject::tr("%1 has %2 wires: %3.").arg(tell(e)).arg(on.size()).arg(numbers(on).join(QStringLiteral(", "))),
                         place.wiresPerPin > 0 ? QObject::tr("Its terminal takes %1. Join the wires in a splice, and lead one wire from there.").arg(takes)
                                               : QObject::tr("Most terminals of plugs take one. Join the wires in a splice, or say in the electrical data of the part how many it takes."),
                         on, {pin.id}, {}, keyed(WiringFault::PinFull, {pin.id}) + QLatin1Char('|') + QString::number(on.size()), {}});
                }
            }
            if (ground && !grounded) {
                add({WiringFault::PinOpen, {}, QObject::tr("%1 has wires, and none on its ground.").arg(d.tag), QObject::tr("Signals need a common ground to come back through. Connect %1, or ignore this if it gets its ground elsewhere.").arg(tell(*ground)), {},
                     {ground->pin->id}, {}, keyed(WiringFault::PinOpen, {d.id, ground->pin->id}), {}});
            }
        }
    }

    void wires() {
        QSet<QUuid> bundled;
        for (const Harness& h : m_p.harnesses) {
            bundled.unite(QSet<QUuid>(h.wires.begin(), h.wires.end()));
        }
        const auto ends = [&](const QUuid& id) {
            if (const End* e = end(id)) {
                return tell(*e);
            }
            const auto splice = std::ranges::find(m_p.splices, id, &Splice::id);
            return splice == m_p.splices.end() ? QString() : splice->tag;
        };
        for (const Wire& w : m_p.wires) {
            if (w.from.isNull() || w.to.isNull() || w.from == w.to) {
                const QUuid& there = w.from.isNull() ? w.to : w.from;
                add({WiringFault::WireOpen, {},
                     there.isNull() ? QObject::tr("Wire %1 is connected to nothing.").arg(w.number)
                     : w.from == w.to ? QObject::tr("Wire %1 begins and ends at %2.").arg(w.number, ends(there))
                                      : QObject::tr("Wire %1 begins at %2 and ends nowhere.").arg(w.number, ends(there)),
                     QObject::tr("Give both ends in the connection table, or delete the wire."), {w.id}, {}, {}, keyed(WiringFault::WireOpen, {w.id}), {}});
            }
            if (!m_p.harnesses.isEmpty() && !bundled.contains(w.id)) {
                add({WiringFault::NoHarness, {}, QObject::tr("Wire %1 is in no harness.").arg(w.number), QObject::tr("It is in no parts list and no drawing of a harness. Name its harness in the connection table."), {w.id}, {}, {},
                     keyed(WiringFault::NoHarness, {w.id}), {}});
            }
            const WireType* type = w.type.isEmpty() ? nullptr : m_p.types.wire(w.type);
            const std::optional<WireSize> size = type ? std::optional(type->size) : w.size;
            if (!size) {
                continue;
            }
            for (const QUuid& id : {w.from, w.to}) {
                const End* e = end(id);
                const auto place = e ? m_fit.devices.constFind(e->device->id) : m_fit.devices.cend();
                if (place == m_fit.devices.cend() || !place->copper) {
                    continue;
                }
                const double copper = size->mm2();
                const bool thick = copper > 1.05 * place->copper->most; // AWG and mm² have no sizes in common
                if (thick || copper < 0.95 * place->copper->least) {
                    add({WiringFault::WireSize, {}, (thick ? QObject::tr("Wire %1 with %2 is too thick for the terminal of %3.") : QObject::tr("Wire %1 with %2 is too thin for the terminal of %3.")).arg(w.number, textOf(*size), tell(*e)),
                         QObject::tr("Its part names %1. Choose another wire or another terminal.").arg(place->sizes), {w.id}, {id}, {}, keyed(WiringFault::WireSize, {w.id, id}) + QLatin1Char('|') + textOf(*size), {}});
                }
            }
        }
    }

    void alike() {
        QHash<QString, std::pair<QString, QUuid>> tags, numbers;
        const auto compare = [&](auto& seen, const QString& name, const QUuid& id, bool wire) {
            const QString heard = spoken(name);
            const auto before = seen.constFind(heard);
            if (before == seen.cend()) {
                seen.insert(heard, {name, id});
                return;
            }
            const QUuid other = before->second;
            add({WiringFault::Alike, {}, (wire ? QObject::tr("The wires %1 and %2 have nearly the same number.") : QObject::tr("%1 and %2 have nearly the same tag.")).arg(before->first, name),
                 QObject::tr("Somebody who reads them on a label or a list will take one for the other. Rename one."), wire ? QList<QUuid>{other, id} : QList<QUuid>{}, {}, wire ? QUuid{} : id, keyed(WiringFault::Alike, {other, id}), {}});
        };
        for (const Device& d : m_p.devices) compare(tags, d.tag, d.id, false);
        for (const Splice& s : m_p.splices) compare(tags, s.tag, s.id, false);
        for (const Cable& c : m_p.cables) compare(tags, c.tag, c.id, false);
        for (const Wire& w : m_p.wires) compare(numbers, w.number, w.id, true);
        QHash<QList<QUuid>, const Device*> places;
        for (const Device& d : m_p.devices) {
            if (d.component.isEmpty()) {
                continue;
            }
            if (const Device* before = places.value(d.component)) {
                add({WiringFault::Alike, {}, QObject::tr("%1 and %2 are the same component of the assembly.").arg(before->tag, d.tag), QObject::tr("Match one of them with another component in the Harness panel."), {}, {}, d.id,
                     keyed(WiringFault::Alike, {before->id, d.id}), {}});
            } else {
                places.insert(d.component, &d);
            }
        }
    }

    void fit() {
        QHash<QUuid, QString> names;
        for (const Harness& h : m_p.harnesses) {
            names.insert(h.id, h.name);
            if (m_fit.old.contains(h.id)) {
                add({WiringFault::HarnessOld, {}, QObject::tr("Harness %1 is not as the connection table has it.").arg(h.name), QObject::tr("Choose Update Harness in the Harness panel of the assembly."), {}, {}, h.id, keyed(WiringFault::HarnessOld, {h.id}), {}});
            }
            if (const QString why = m_fit.missing.value(h.id); !why.isEmpty()) {
                add({WiringFault::FileMissing, {}, QObject::tr("The part of harness %1 is missing: %2.").arg(h.name, why), QObject::tr("Put the file back to where it was. Until then, nothing is known of its bends and clips."), {}, {}, h.id,
                     keyed(WiringFault::FileMissing, {h.id}), {}});
            }
        }
        for (const WiringFit::Bundle& b : m_fit.bundles) {
            add({WiringFault::BundleSize, {}, QObject::tr("The bundle of harness %1 is %2 mm thick at %3, which holds %4 mm.").arg(names.value(b.harness), mm(b.diameter), b.clip, mm(b.holds)),
                 QObject::tr("Take a larger clip, or lead some of the wires another way. The thickness is worked out from the diameters of the wires."), b.wires, {}, b.harness,
                 keyed(WiringFault::BundleSize, {b.harness}) + QLatin1Char('|') + b.clip, {}});
        }
        for (const WiringFit::Bend& b : m_fit.bends) {
            add({WiringFault::BendTight, {}, QObject::tr("%1 in harness %2: a bend has a radius of %3 mm, and needs %4 mm.").arg(wireText(b.wires), names.value(b.harness), mm(b.radius), mm(b.required)),
                 QObject::tr("Move the guides or the clip at that place, or give the run more length. The harness part shows where it is."), b.wires, {}, b.harness, keyed(WiringFault::BendTight, {b.harness, b.wires.value(0)}), {}});
        }
        if (m_p.assembly.id.isNull() || (!m_fit.assembly && !m_doc.assemblyProblem().isEmpty())) {
            return;
        }
        for (const Device& d : m_p.devices) {
            const auto place = m_fit.devices.constFind(d.id);
            if (d.component.isEmpty() || (place != m_fit.devices.cend() && !place->found)) {
                add({WiringFault::NoComponent, {}, (d.component.isEmpty() ? QObject::tr("%1 is matched with no component of the assembly.") : QObject::tr("The component of %1 is gone from the assembly.")).arg(d.tag),
                     QObject::tr("Match it in the Harness panel. Without a component its wires have no way and no length."), {}, {}, d.id, keyed(WiringFault::NoComponent, {d.id}), {}});
            }
        }
    }

    void files() {
        if (const QString& why = m_doc.assemblyProblem(); !why.isEmpty() && !m_fit.assembly) { // it may be open from elsewhere
            add({WiringFault::FileMissing, {}, why, QObject::tr("Until then, nothing is known of the terminals, clips and bends."), {}, {}, {}, keyed(WiringFault::FileMissing, {m_p.assembly.id}), {}});
        }
        for (const Device& d : m_p.devices) {
            if (const QString why = m_doc.boardProblems().value(d.id); !why.isEmpty()) {
                add({WiringFault::FileMissing, {}, QObject::tr("%1: %2").arg(d.tag, why), QObject::tr("Put the file back to where it was, or remove the device and add the board again."), {}, {}, d.id, keyed(WiringFault::FileMissing, {d.id}), {}});
            }
        }
        for (const BoardChange& c : m_doc.boardChanges()) {
            QList<QUuid> on = c.pin.isNull() ? QList<QUuid>{} : idsOn(c.pin);
            const bool stays = c.kind == BoardChange::Kind::Gone && !on.isEmpty();
            add({WiringFault::BoardOld, {}, textOf(m_p, c) + QLatin1Char('.'),
                 stays ? QObject::tr("The pin is gone from the board. Move its wires to another one.") : QObject::tr("Look at the wires, and choose Update from Board to take it over."), on, c.pin.isNull() ? QList<QUuid>{} : QList<QUuid>{c.pin}, c.device,
                 keyed(WiringFault::BoardOld, {c.device}) + QLatin1Char('|') + c.number + QLatin1Char('|') + c.now, {}});
        }
    }

    const WiringDocument& m_doc;
    const Project& m_p;
    const WiringRules& m_rules;
    const WiringFit& m_fit;
    QHash<QUuid, End> m_ends;
    QHash<QUuid, const Wire*> m_wires;
    QHash<QUuid, QList<const Wire*>> m_on; // by pin and splice
    std::vector<Plug> m_plugs;
    QList<WiringFinding> m_found;
};

} // namespace

QList<WiringFinding> wiringFindings(const WiringDocument& project, const WiringFit& fit) { return Look(project, fit).all(); }

QString summaryOf(const QList<WiringFinding>& findings) {
    int counts[3]{};
    for (const WiringFinding& f : findings) {
        counts[int(f.weight)] += f.ignored.isEmpty();
    }
    return countedFindings(counts[int(FindingWeight::Error)], counts[int(FindingWeight::Warning)]);
}

QString pinText(const Project& project, const QUuid& id) {
    for (const Device& d : project.devices) {
        const auto pin = std::ranges::find(d.pins, id, &DevicePin::id);
        if (pin != d.pins.end()) {
            return tell(End{&d, &*pin, {}});
        }
    }
    return {};
}

} // namespace bl::electrical
