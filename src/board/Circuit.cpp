#include "board/NameScope.h"

#include "electrical/Json.h"
#include "electrical/PageBuses.h"

#include <QObject>
#include <QSet>

#include <algorithm>
#include <map>
#include <numeric>
#include <unordered_map>

namespace bl::board {
namespace {

using electrical::BlockUse;
using electrical::Joints;
using electrical::Label;
using electrical::PinKind;
using electrical::PlacedSymbol;

constexpr int kMostInstances = 10'000; // of blocks in blocks

// The circuit itself, or one use of a block.
struct Instance {
    Path path;
    QString name; // "Left/", with a stroke at its end
    QHash<QUuid, int> inside; // by box: the instance it shows
};

// What a piece of wire is called by, or a signal that only buses know.
struct Name {
    int node = 0, depth = -1; // -1: a supply, which wins; then all pages before one, and what is outside before what is in a block
    QString text; // with the boxes one goes through, or its page
    int instance = 0;
    NameScope scope;
    QString signal, drawn; // as it stands on the page; `drawn` can be the name of a bus
    QUuid item; // where it was met first
    int times = 1; // it is written
    PinKind kind = PinKind::PowerInput; // of a supply: what the pin of its symbol is
};

struct FoundMark {
    int node = 0;
    QUuid item;
    int pin = -1; // in the list of those found; -1: it stands on none
};
struct Tap { // the end of a wire on a bus
    int node = 0, bus = 0;
    QUuid item;
};

struct FoundPin {
    int node = 0, instance = 0, component = 0;
    QString number;
};

struct Key { // a name in one instance; -1: everywhere
    int instance = 0, page = -1; // -1: all pages
    QString text;
    bool operator==(const Key&) const = default;
};
size_t qHash(const Key& key, size_t seed) { return qHashMulti(seed, key.instance, key.page, key.text); }

struct PinKey {
    int instance = 0, component = 0;
    QString number;
    bool operator==(const PinKey&) const = default;
};
size_t qHash(const PinKey& key, size_t seed) { return qHashMulti(seed, key.instance, key.component, key.number); }

class Connector {
public:
    Connector(const Circuit& circuit, const PinSource& source) : m_circuit(circuit), m_source(source), m_scopes(circuit) {}

    Connections run(QList<NetName>* names = nullptr) {
        prepare();
        for (int i = 0; i < static_cast<int>(m_instances.size()); ++i) { // grows while blocks are found
            for (int page : m_pagesOf.value(m_blocks[i])) {
                addPage(i, page);
            }
        }
        collect();
        nameNets();
        findFaults();
        keepIds();
        listNames();
        for (const auto& [line, piece] : m_lines) {
            const int net = m_group[root(piece)];
            if (net >= 0) m_out.wireNets.insert(line, m_out.nets[net].id);
        }
        for (const Name& name : m_names) {
            if (const int net = names ? netAt(name.node) : -1; net >= 0) {
                names->append({m_out.nets[net].id, name.instance < 0 ? Path() : m_instances[name.instance].path, name.scope, name.signal,
                               name.text, name.instance > 0 && m_scopes.isPort(m_blocks[name.instance], name.signal), name.depth});
            }
        }
        return std::move(m_out);
    }

private:
    int node() {
        m_up.push_back(static_cast<int>(m_up.size()));
        return m_up.back();
    }
    int root(int i) {
        while (m_up[i] != i) {
            i = m_up[i] = m_up[m_up[i]];
        }
        return i;
    }
    void join(int a, int b) {
        a = root(a), b = root(b);
        m_up[std::max(a, b)] = std::min(a, b);
    }
    void find(const QUuid& item, const QString& text, Finding::Kind kind = Finding::Unclear) { m_out.findings.append({item, text, kind}); }
    int netAt(int node) { return m_group[root(node)]; } // once they are collected: its place in the list, or -1

    void prepare() {
        for (int i = 0; i < m_circuit.components.size(); ++i) {
            m_component.insert(m_circuit.components[i].id, i);
        }
        for (const Block& b : m_circuit.blocks) {
            m_blockName.insert(b.id, b.name);
        }
        const auto pinsOf = [&](const PlacedSymbol& s) -> std::span<const Pin> {
            const int c = m_component.value(s.part, -1);
            return c < 0 ? std::span<const Pin>() : m_source.pins(m_circuit.components[c].symbol, s.unit);
        };
        for (int i = 0; i < m_circuit.pages.size(); ++i) {
            const Page& page = m_circuit.pages[i];
            m_pagesOf[page.block].push_back(i);
            m_joints.push_back(electrical::jointsOf(page, pinsOf));
        }
        m_instances.push_back({});
        m_blocks.push_back({});
    }

    // The signal of that name in an instance: everything called so there is one net.
    int named(int instance, const NameScope& scope, const QString& signal, const QUuid& item, const QString& drawn) {
        const int in = scope.supply ? -1 : instance;
        const auto [it, isNew] = m_named.tryEmplace(Key{in, scope.supply ? -1 : scope.page, signal}, 0);
        if (isNew) {
            *it = node();
            Name name{*it, -1, signal, in, scope, signal, drawn, item};
            if (!scope.supply) {
                name.depth = 2 * static_cast<int>(m_instances[in].path.size()) + (scope.page >= 0);
                name.text = m_instances[in].name + (scope.page < 0 ? QString() : m_scopes.pageName(scope.page) + QLatin1Char('/')) + signal;
            }
            m_nameAt.insert(*it, static_cast<int>(m_names.size()));
            m_names.push_back(std::move(name));
        } else {
            ++m_names[m_nameAt.value(*it)].times;
        }
        return *it;
    }

    int enter(int instance, const BlockUse& use, bool first) {
        const Instance& outer = m_instances[instance];
        bool again = use.block == m_blocks[instance] || !m_blockName.contains(use.block);
        for (int up = instance; up > 0 && !again; up = m_outer[up]) {
            again = m_blocks[up] == use.block;
        }
        if (again || m_instances.size() >= kMostInstances) {
            if (first) {
                find(use.id, again ? QObject::tr("The block of \"%1\" is missing, or inside itself").arg(use.name)
                                   : QObject::tr("Too many blocks inside blocks"));
            }
            return -1;
        }
        Instance inner{outer.path, outer.name + use.name + QLatin1Char('/'), {}};
        inner.path.append(use.id);
        const int at = static_cast<int>(m_instances.size());
        m_instances[instance].inside.insert(use.id, at);
        m_instances.push_back(std::move(inner));
        m_blocks.push_back(use.block);
        m_outer.resize(m_instances.size());
        m_outer[at] = instance;
        return at;
    }

    void addPage(int instance, int index) {
        const Page& page = m_circuit.pages[index];
        const Joints& joints = m_joints[index];
        const bool first = !m_seen.contains(index); // what is wrong with a page is said once
        m_seen.insert(index);
        const int base = static_cast<int>(m_up.size());
        for (int size : joints.wires) {
            m_drawn.resize(node() + 1);
            m_drawn.back() = size;
        }
        for (int i = 0; i < page.lines.size(); ++i) {
            if (!page.lines[i].bus) m_lines.emplace_back(page.lines[i].id, base + joints.lines[i]);
        }

        for (int s = 0; s < page.symbols.size(); ++s) {
            const int c = m_component.value(page.symbols[s].part, -1);
            if (c < 0) {
                continue;
            }
            const Component& component = m_circuit.components[c];
            const auto pins = m_source.pins(component.symbol, page.symbols[s].unit);
            if (first && pins.empty()) {
                find(page.symbols[s].id, QObject::tr("The symbol of %1 is missing, or has no unit %2")
                                             .arg(component.reference)
                                             .arg(page.symbols[s].unit),
                     Finding::NoSymbol);
            }
            for (std::size_t p = 0; p < pins.size(); ++p) {
                const int at = base + joints.pins[s][p];
                const auto [it, isNew] = m_pins.tryEmplace(PinKey{instance, c, pins[p].number}, at);
                if (isNew) {
                    m_found.push_back({at, instance, c, pins[p].number});
                } else {
                    join(*it, at); // a pin drawn twice is still one pin
                }
            }
        }

        std::vector<std::vector<std::pair<QUuid, std::vector<int>>>> onBus(joints.buses.size()); // what each item calls its signals
        const auto call = [&](const QUuid& item, const QString& text, int piece, int scope, auto&& scopeOf) {
            if (!electrical::isBus(text)) {
                join(named(scope, scopeOf(text), text, item, text), base + piece);
                return;
            }
            auto& own = onBus[piece].emplace_back(item, std::vector<int>()).second;
            for (const QString& signal : electrical::signalsOf(text)) {
                own.push_back(named(scope, scopeOf(signal), signal, item, text));
            }
            if (first && scope == instance) { // a label, and not the box of a block
                m_busNames.push_back({item, text, own});
            }
        };
        for (int i = 0; i < page.labels.size(); ++i) {
            const Label& label = page.labels[i];
            const bool bus = electrical::isBus(label.text);
            const int piece = joints.labels[i];
            if (label.text.isEmpty()) {
                if (first) {
                    find(label.id, QObject::tr("A label has no name"));
                }
                continue;
            }
            call(label.id, label.text, piece, instance, [&](const QString& signal) { return m_scopes.of(index, label, signal); });
            if (!bus) {
                m_called.push_back(base + piece);
            }
            if (first && (bus ? joints.buses : joints.wires)[piece] < 2 && !touchesPin(joints, bus ? -1 : piece)) {
                find(label.id, bus ? QObject::tr("The label %1 is not on a bus").arg(label.text)
                                   : QObject::tr("The label %1 is not on a wire").arg(label.text));
            }
        }
        for (int i = 0; i < page.supplies.size(); ++i) {
            m_called.push_back(base + joints.supplies[i]);
            const electrical::Supply& supply = page.supplies[i];
            const int known = static_cast<int>(m_names.size());
            join(named(-1, {.supply = true}, supply.name, supply.id, supply.name), m_called.back());
            if (static_cast<int>(m_names.size()) > known) {
                const auto pins = m_source.pins(supply.symbol, 1);
                m_names.back().kind = pins.empty() ? PinKind::PowerInput : pins.front().kind;
            }
        }
        for (int piece : joints.openMarks) {
            m_marks.push_back(base + piece);
        }
        if (first && !page.openMarks.isEmpty()) {
            findMarks(page, joints, base, instance);
        }
        for (int i = 0; i < page.uses.size(); ++i) {
            const BlockUse& use = page.uses[i];
            const int inner = enter(instance, use, first);
            if (inner < 0) {
                continue;
            }
            const auto& ports = m_scopes.ports(use.block);
            for (int p = 0; p < use.pins.size(); ++p) {
                const QString& name = use.pins[p].name;
                const QStringList signalNames = electrical::signalsOf(name);
                if (first && !std::ranges::all_of(signalNames, [&](const QString& s) { return ports.contains(s); })) {
                    find(use.id, QObject::tr("The block %1 has no port %2").arg(m_blockName.value(use.block), name));
                }
                if (!name.isEmpty()) {
                    call(use.id, name, joints.blockPins[i][p], inner, [&](const QString& signal) { return m_scopes.inside(use.block, signal); });
                }
            }
        }
        for (const auto& items : onBus) {
            for (std::size_t i = 1; i < items.size(); ++i) {
                const auto &a = items[0].second, &b = items[i].second;
                for (std::size_t n = 0; n < std::min(a.size(), b.size()); ++n) {
                    join(a[n], b[n]);
                }
                if (first && a.size() != b.size()) {
                    find(items[i].first, QObject::tr("%1 signals meet a bus of %2").arg(b.size()).arg(a.size()));
                }
            }
        }
        if (first && !onBus.empty()) {
            findTaps(page, joints, base, onBus);
        }
    }

    // Which pin each "not connected" mark stands on.
    void findMarks(const Page& page, const Joints& joints, int base, int instance) {
        std::map<planar::Point, int> pinAt;
        for (const electrical::OpenMark& mark : page.openMarks) {
            pinAt[mark.at] = -1;
        }
        QHash<PinKey, int> found;
        for (int i = 0; i < static_cast<int>(m_found.size()); ++i) {
            if (m_found[i].instance == instance) {
                found.insert(PinKey{instance, m_found[i].component, m_found[i].number}, i);
            }
        }
        for (const PlacedSymbol& s : page.symbols) {
            const int c = m_component.value(s.part, -1);
            for (const Pin& pin : c < 0 ? std::span<const Pin>() : m_source.pins(m_circuit.components[c].symbol, s.unit)) {
                if (const auto at = pinAt.find(s.pose.apply(pin.at)); at != pinAt.end()) {
                    at->second = found.value(PinKey{instance, c, pin.number}, -1);
                }
            }
        }
        for (int i = 0; i < page.openMarks.size(); ++i) {
            m_openMarks.push_back({base + joints.openMarks[i], page.openMarks[i].id, pinAt.at(page.openMarks[i].at)});
        }
    }

    // A wire that ends on a bus is not joined to it: it belongs to the bus by its name. So one without a name looks connected and
    // is not.
    void findTaps(const Page& page, const Joints& joints, int base,
                  const std::vector<std::vector<std::pair<QUuid, std::vector<int>>>>& onBus) {
        std::vector<int> number(joints.buses.size(), -1); // of the bus in m_buses
        for (int i = 0; i < page.lines.size(); ++i) {
            if (const int piece = joints.lines[i]; page.lines[i].bus && number[piece] < 0) {
                number[piece] = static_cast<int>(m_buses.size());
                auto& own = m_buses.emplace_back();
                for (const auto& [item, nodes] : onBus[piece]) {
                    own.insert(own.end(), nodes.begin(), nodes.end());
                }
                if (own.empty()) {
                    find(page.lines[i].id, QObject::tr("A bus has no name, so it stands for no signals"));
                }
            }
        }
        for (const auto& [wire, bus] : electrical::tapsOf(page)) {
            m_taps.push_back({base + joints.lines[wire], number[joints.lines[bus]], page.lines[wire].id});
        }
    }

    static bool touchesPin(const Joints& joints, int piece) {
        return piece >= 0 && std::ranges::any_of(joints.pins, [&](const auto& own) { return std::ranges::find(own, piece) != own.end(); });
    }

    // Puts the pins together that are joined, in the order they were met.
    void collect() {
        m_drawn.resize(m_up.size());
        std::vector<int> drawn(m_up.size()), pins(m_up.size()), group(m_up.size(), -1);
        std::vector<char> marked(m_up.size());
        for (std::size_t i = 0; i < m_up.size(); ++i) {
            drawn[root(static_cast<int>(i))] += m_drawn[i];
        }
        for (int mark : m_marks) {
            marked[root(mark)] = true;
        }
        for (const FoundPin& pin : m_found) {
            ++pins[root(pin.node)];
        }
        const auto netOf = [&](int at) -> Net& {
            if (group[at] < 0) {
                group[at] = static_cast<int>(m_out.nets.size());
                m_out.nets.append(Net{.openMark = marked[at] != 0});
                m_out.nets.last().pins.reserve(pins[at]);
            }
            return m_out.nets[group[at]];
        };
        for (const FoundPin& pin : m_found) {
            const int at = root(pin.node);
            PinRef ref{m_instances[pin.instance].path, m_circuit.components[pin.component].id, pin.number};
            if (drawn[at] == 0 && pins[at] == 1) {
                m_out.open.append({std::move(ref), marked[at] != 0});
            } else {
                netOf(at).pins.append(std::move(ref));
            }
        }
        for (int piece : m_called) { // a name is a net before a pin is on it
            netOf(root(piece));
        }
        m_group = std::move(group);
    }

    // Of several names the supply's wins, then the outermost, then one for all pages, then the first in the alphabet.
    void nameNets() {
        auto& best = m_best;
        best.resize(m_out.nets.size());
        for (const Name& name : m_names) {
            const int at = netAt(name.node);
            if (at >= 0 && (!best[at] || std::tie(name.depth, name.text) < std::tie(best[at]->depth, best[at]->text))) {
                best[at] = &name;
            }
        }
        QSet<QString> taken;
        for (std::size_t i = 0; i < best.size(); ++i) {
            if (best[i]) {
                // A label can read like the way to a name in a block or on a page, and still be another net.
                QString name = best[i]->text;
                for (int n = 2; taken.contains(name); ++n) {
                    name = QStringLiteral("%1 (%2)").arg(best[i]->text).arg(n);
                }
                taken.insert(name);
                m_out.nets[i].name = name;
                m_out.nets[i].given = true;
            }
        }
    }

    // What can only be told once all is joined.
    void findFaults() {
        for (const FoundMark& mark : m_openMarks) {
            if (mark.pin < 0) {
                find(mark.item, QObject::tr("A \"not connected\" mark stands on no pin"));
            } else if (const int net = netAt(mark.node); net >= 0) {
                const FoundPin& pin = m_found[mark.pin];
                const QString name = m_out.nets[net].given ? QObject::tr("to %1").arg(m_out.nets[net].name) : QObject::tr("to a wire");
                find(mark.item, QObject::tr("Pin %1 of %2 is marked as not connected, and is connected %3")
                                    .arg(pin.number, m_circuit.components[pin.component].reference, name),
                     Finding::MarkInUse);
            }
        }
        for (const Tap& tap : m_taps) {
            const auto& own = m_buses[tap.bus];
            if (!own.empty() && std::ranges::none_of(own, [&](int node) { return root(node) == root(tap.node); })) {
                find(tap.item, QObject::tr("A wire ends on a bus and has the name of none of its signals, so it is not connected to it"));
            }
        }
        findNames();
    }

    // Nets with several names. A block's port has one inside and one outside: that is what ports are for.
    void findNames() {
        QHash<int, std::vector<const Name*>> all;
        for (const Name& name : m_names) {
            if (const int net = netAt(name.node); net >= 0 && !(name.instance > 0 && m_scopes.isPort(m_blocks[name.instance], name.signal))) {
                all[net].push_back(&name);
            }
        }
        struct Pair {
            const Name *first, *other;
            int nets = 0;
        };
        std::vector<Pair> pairs; // said once for a bus with many signals, and for a block used twice
        QHash<std::pair<QUuid, QUuid>, int> known;
        for (int net = 0; net < m_out.nets.size(); ++net) {
            const auto names = all.constFind(net);
            if (names == all.cend() || names->size() < 2) {
                continue;
            }
            for (const Name* other : *names) {
                // The one that wins among those beside it: names further out or in are met through ports.
                const Name* first = other;
                for (const Name* name : *names) {
                    if ((name->instance == other->instance || name->depth < 0) &&
                        std::tie(name->depth, name->text) < std::tie(first->depth, first->text)) {
                        first = name;
                    }
                }
                if (first->signal != other->signal) {
                    const auto [it, isNew] = known.tryEmplace(std::minmax(first->item, other->item), static_cast<int>(pairs.size()));
                    if (isNew) {
                        pairs.push_back({first, other});
                    }
                    ++pairs[*it].nets;
                }
            }
        }
        for (const auto& [first, other, nets] : pairs) {
            if (nets > 1 && first->drawn != first->signal && other->drawn != other->signal) {
                find(other->item, QObject::tr("One bus has two names, %1 and %2. Its nets are called as in %1").arg(first->drawn, other->drawn));
            } else if (first->depth < 0 && other->depth < 0) {
                find(other->item, QObject::tr("The supplies %1 and %2 are connected. The net is called %1").arg(first->signal, other->signal),
                     Finding::SuppliesMeet);
            } else {
                find(other->item, QObject::tr("One net has two names, %1 and %2. It is called %1").arg(first->signal, other->signal));
            }
        }
    }

    // For the electrical check, once the nets have their ids.
    void listNames() {
        QSet<std::pair<QUuid, QString>> seen; // a block used twice says the same twice
        for (const Name& name : m_names) {
            const QUuid block = name.instance < 0 ? QUuid() : m_blocks[name.instance];
            const QString key = QString::number(name.scope.supply ? -2 : name.scope.page) + QLatin1Char(' ') + name.signal;
            if (seen.contains({block, key})) {
                continue;
            }
            seen.insert({block, key});
            const int net = netAt(name.node);
            m_out.names.push_back({net < 0 ? QUuid() : m_out.nets[net].id, name.item, block, name.signal, name.times,
                                   name.scope.supply ? std::optional(name.kind) : std::nullopt});
        }
        QSet<int> told; // the same bus has a label on each of its pages
        for (const BusName& bus : m_busNames) {
            BusGap gap{bus.item, bus.text, {}};
            bool isNew = false;
            const QStringList signalNames = electrical::signalsOf(bus.text);
            for (std::size_t i = 0; i < bus.nodes.size(); ++i) {
                if (netAt(bus.nodes[i]) < 0) {
                    gap.missing << signalNames.at(static_cast<qsizetype>(i));
                    isNew |= !told.contains(root(bus.nodes[i]));
                    told.insert(root(bus.nodes[i]));
                }
            }
            if (isNew) {
                m_out.gaps.push_back(std::move(gap));
            }
        }
    }

    void keepIds() {
        const QList<Net>& old = m_circuit.nets;
        QList<Net>& now = m_out.nets;
        QHash<PinRef, int> was;
        was.reserve(m_pins.size());
        for (int i = 0; i < old.size(); ++i) {
            for (const PinRef& pin : old[i].pins) {
                was.insert(pin, i);
            }
        }
        struct Claim {
            bool sameName = false;
            int shared = 0, old = 0, now = 0;
        };
        std::vector<Claim> claims;
        std::vector<int> shared(old.size()), touched;
        for (int i = 0; i < now.size(); ++i) {
            for (const PinRef& pin : std::as_const(now)[i].pins) {
                if (const auto it = was.constFind(pin); it != was.cend() && shared[*it]++ == 0) {
                    touched.push_back(*it);
                }
            }
            for (int o : touched) {
                const Net &a = old[o], &b = std::as_const(now)[i];
                claims.push_back({a.given && b.given && a.name == b.name, std::exchange(shared[o], 0), o, i});
            }
            touched.clear();
        }
        std::ranges::sort(claims, [](const Claim& a, const Claim& b) {
            return std::tuple(!a.sameName, -a.shared, a.old, a.now) < std::tuple(!b.sameName, -b.shared, b.old, b.now);
        });
        std::vector<int> from(now.size(), -1), to(old.size(), -1);
        for (const Claim& c : claims) {
            if (from[c.now] < 0 && to[c.old] < 0) {
                from[c.now] = c.old, to[c.old] = c.now;
            }
        }
        QHash<QString, int> byName;
        for (int i = static_cast<int>(old.size()); i-- > 0;) {
            if (to[i] < 0 && old[i].given) {
                byName.insert(old[i].name, i);
            }
        }
        QSet<QString> taken;
        int number = 0;
        for (int i = 0; i < now.size(); ++i) {
            const Net& net = std::as_const(now)[i];
            if (from[i] < 0 && net.given) {
                if (const auto it = byName.constFind(net.name); it != byName.cend() && to[*it] < 0) {
                    from[i] = *it, to[*it] = i;
                }
            }
            if (net.given) {
                taken.insert(net.name);
            }
        }
        for (const Net& net : old) {
            if (!net.given) {
                number = std::max(number, net.name.mid(1).toInt());
            }
        }

        // The old ones in their order, then the new ones.
        std::vector<int> order(now.size());
        std::iota(order.begin(), order.end(), 0);
        const auto place = [&](int i) { return from[i] < 0 ? static_cast<int>(old.size()) : from[i]; };
        std::ranges::stable_sort(order, {}, place);
        QList<Net> nets;
        nets.reserve(now.size());
        for (int i : order) {
            Net& net = nets.emplace_back(std::move(now[i]));
            const Net* before = from[i] < 0 ? nullptr : &old[from[i]];
            net.id = before ? before->id : QUuid::createUuid();
            if (!net.given && before && !before->given && !taken.contains(before->name)) {
                net.name = before->name;
            } else if (!net.given) {
                do {
                    net.name = QStringLiteral("N%1").arg(++number);
                } while (taken.contains(net.name));
            }
            if (before && before->pins == net.pins) {
                net.pins = before->pins; // shared with it
            }
        }
        for (int o = 0; o < old.size(); ++o) {
            if (to[o] < 0) {
                m_out.replaced.insert(old[o].id, {});
            }
        }
        for (const Claim& c : claims) {
            if (auto it = m_out.replaced.find(old[c.old].id); it != m_out.replaced.end() && it->isNull()) {
                *it = from[c.now] < 0 ? QUuid() : old[from[c.now]].id;
            }
        }
        now = std::move(nets);
        std::vector<int> moved(order.size()); // whoever asks for a net by its pieces finds it in its new place
        for (std::size_t i = 0; i < order.size(); ++i) {
            moved[order[i]] = static_cast<int>(i);
        }
        for (int& net : m_group) {
            net = net < 0 ? net : moved[net];
        }
    }

    const Circuit& m_circuit;
    const PinSource& m_source;
    Connections m_out;
    std::vector<std::pair<QUuid, int>> m_lines;

    QHash<QUuid, int> m_component;
    QHash<QUuid, QString> m_blockName;
    QHash<QUuid, std::vector<int>> m_pagesOf;
    const NameScopes m_scopes;
    std::vector<Joints> m_joints; // by page
    QSet<int> m_seen;

    std::vector<Instance> m_instances;
    std::vector<QUuid> m_blocks; // by instance
    std::vector<int> m_outer;    // by instance

    std::vector<int> m_up;    // by node: another one it is joined with
    std::vector<int> m_drawn; // by node: lines, names, supplies and box pins on it
    std::vector<int> m_called; // pieces with a label or a supply
    std::vector<int> m_marks, m_group;
    std::vector<Name> m_names;
    QHash<int, int> m_nameAt; // by node
    struct BusName {
        QUuid item;
        QString text;
        std::vector<int> nodes; // of its signals
    };
    std::vector<BusName> m_busNames;
    std::vector<const Name*> m_best; // by net: the name it has
    std::vector<FoundPin> m_found;
    std::vector<FoundMark> m_openMarks;
    std::vector<std::vector<int>> m_buses; // the signals of each
    std::vector<Tap> m_taps;
    QHash<Key, int> m_named;
    QHash<PinKey, int> m_pins;
};

} // namespace

size_t qHash(const PinRef& pin, size_t seed) { return qHashMulti(seed, pin.path, pin.component, pin.number); }

Connections connect(const Circuit& circuit, const PinSource& pins) { return Connector(circuit, pins).run(); }

QList<NetName> namesOf(const Circuit& circuit, const PinSource& pins) {
    QList<NetName> names;
    Connector(circuit, pins).run(&names);
    std::ranges::stable_sort(names, [](const NetName& a, const NetName& b) { return std::tie(a.depth, a.full) < std::tie(b.depth, b.full); });
    return names;
}

const Component* component(const Circuit& circuit, const QUuid& id) {
    const auto it = std::ranges::find(circuit.components, id, &Component::id);
    return it == circuit.components.end() ? nullptr : &*it;
}

std::vector<PartUse> usesOf(const Circuit& circuit) {
    QHash<QUuid, const Component*> components;
    for (const Component& c : circuit.components) {
        components.insert(c.id, &c);
    }
    struct Drawn {
        std::vector<const Component*> parts;
        std::vector<const BlockUse*> uses;
    };
    QHash<QUuid, Drawn> blocks{{QUuid(), {}}};
    for (const Block& b : circuit.blocks) {
        blocks.insert(b.id, {});
    }
    QSet<std::pair<QUuid, QUuid>> seen; // a part of several units is drawn several times
    QSet<QUuid> drawn;
    for (const Page& page : circuit.pages) {
        const auto here = blocks.find(page.block);
        for (const PlacedSymbol& s : page.symbols) {
            const Component* c = components.value(s.part);
            if (c) {
                drawn.insert(c->id);
            }
            if (c && here != blocks.end() && !seen.contains({page.block, c->id})) {
                seen.insert({page.block, c->id});
                here->parts.push_back(c);
            }
        }
        if (here != blocks.end()) {
            for (const BlockUse& use : page.uses) {
                here->uses.push_back(&use);
            }
        }
    }
    std::vector<PartUse> all;
    struct Open {
        Path path;
        QList<QUuid> blocks; // one is in, from the outside
    };
    std::vector<Open> open{{{}, {QUuid()}}};
    for (std::size_t i = 0; i < open.size(); ++i) {
        const Open at = open[i];
        const auto here = blocks.constFind(at.blocks.last());
        for (const Component* c : here->parts) {
            all.push_back({at.path, c});
        }
        for (const BlockUse* use : here->uses) { // the same are left out as for the nets
            if (blocks.contains(use->block) && !at.blocks.contains(use->block) && open.size() < kMostInstances) {
                open.push_back({at.path + Path{use->id}, at.blocks + QList<QUuid>{use->block}});
            }
        }
    }
    for (const Component& c : circuit.components) {
        if (!drawn.contains(c.id)) {
            all.push_back({{}, &c});
        }
    }
    return all;
}

QString referenceOf(const Circuit& circuit, const Component& component, const Path& path) {
    for (const Reference& own : component.references) {
        if (own.path == path) {
            return own.text;
        }
    }
    QString before;
    for (const QUuid& id : path) {
        for (const Page& page : circuit.pages) {
            const auto it = std::ranges::find(page.uses, id, &BlockUse::id);
            if (it != page.uses.end()) {
                before += it->name + QLatin1Char('/');
                break;
            }
        }
    }
    return before + component.reference;
}

bool holds(const Circuit& circuit, const QUuid& block, const QUuid& inner) {
    QList<QUuid> open{block};
    for (int i = 0; i < open.size(); ++i) {
        if (open[i] == inner) {
            return true;
        }
        for (const Page& page : circuit.pages) {
            if (page.block != open[i]) {
                continue;
            }
            for (const BlockUse& use : page.uses) {
                if (!open.contains(use.block)) {
                    open.append(use.block);
                }
            }
        }
    }
    return false;
}

// --- files ---------------------------------------------------------------------------------------------

using namespace electrical::files;

namespace {
json pathJson(const Path& path) {
    auto out = json::array();
    for (const QUuid& id : path) {
        out.push_back(text(id));
    }
    return out;
}
Path pathFrom(const json& j, const char* key) {
    Path path;
    each(j, key, [&](const json& id) { path.append(idFrom(id)); });
    return path;
}
} // namespace

json toJson(const Circuit& circuit) {
    json j{{"schema", kCircuitSchema}, {"classes", toJson(circuit.classes)}};
    if (circuit.numbering != NumberingRule()) {
        j["numbering"] = toJson(circuit.numbering);
    }
    auto& components = j["components"] = json::array();
    for (const Component& c : circuit.components) {
        json& o = components.emplace_back(json{{"id", text(c.id)}, {"reference", text(c.reference)}});
        const auto put = [&](const char* key, const QString& s) {
            if (!s.isEmpty()) {
                o[key] = text(s);
            }
        };
        put("value", c.value);
        put("partNumber", c.partNumber);
        put("symbol", c.symbol);
        put("footprint", c.footprint);
        put("part", c.part);
        if (c.doNotFit) {
            o["doNotFit"] = true;
        }
        for (const Field& f : c.fields) {
            o["fields"].push_back({{"name", text(f.name)}, {"value", text(f.value)}});
        }
        for (const Reference& r : c.references) {
            o["references"].push_back({{"path", pathJson(r.path)}, {"text", text(r.text)}});
        }
        if (c.fresh) {
            o["fresh"] = true;
        }
        if (c.locked) {
            o["locked"] = true;
        }
        if (c.alternatives) {
            json& all = o["alternatives"] = json::array();
            for (const MakerNumber& n : *c.alternatives) {
                all.push_back({{"maker", text(n.maker)}, {"number", text(n.number)}});
            }
        }
    }
    auto& blocks = j["blocks"] = json::array();
    for (const Block& b : circuit.blocks) {
        blocks.push_back({{"id", text(b.id)}, {"name", text(b.name)}});
    }
    auto& pages = j["pages"] = json::array();
    for (const Page& page : circuit.pages) {
        pages.push_back(electrical::toJson(page));
    }
    auto& nets = j["nets"] = json::array();
    for (const Net& net : circuit.nets) {
        json& o = nets.emplace_back(json{{"id", text(net.id)}, {"name", text(net.name)}});
        if (net.given) {
            o["given"] = true;
        }
        if (net.openMark) {
            o["openMark"] = true;
        }
        for (const PinRef& pin : net.pins) {
            json& p = o["pins"].emplace_back(json{{"part", text(pin.component)}, {"pin", text(pin.number)}});
            if (!pin.path.isEmpty()) {
                p["path"] = pathJson(pin.path);
            }
        }
    }
    return j;
}

Circuit circuitFrom(const json& j) {
    if (const int schema = value(j, "schema", 0); schema != kCircuitSchema) {
        refuse(schema > kCircuitSchema ? "the circuit was saved by a newer BrokenLiquid" : "the circuit's \"schema\" cannot be read");
    }
    Circuit circuit;
    QSet<QUuid> ids;
    const auto once = [&](const QUuid& id) {
        if (ids.contains(id)) {
            refuse("two things have the id " + text(id));
        }
        ids.insert(id);
        return id;
    };
    each(j, "components", [&](const json& o) {
        Component c;
        c.id = once(id(o, "id"));
        c.reference = string(o, "reference");
        c.value = string(o, "value");
        c.partNumber = string(o, "partNumber");
        c.symbol = string(o, "symbol");
        c.footprint = string(o, "footprint");
        c.part = string(o, "part");
        c.doNotFit = value(o, "doNotFit", false);
        each(o, "fields", [&](const json& f) { c.fields.append({string(f, "name"), string(f, "value")}); });
        each(o, "references", [&](const json& r) { c.references.append({pathFrom(r, "path"), string(r, "text")}); });
        c.fresh = value(o, "fresh", false);
        c.locked = value(o, "locked", false);
        if (o.contains("alternatives")) {
            c.alternatives.emplace();
            each(o, "alternatives", [&](const json& n) { c.alternatives->append({string(n, "maker"), string(n, "number")}); });
        }
        circuit.components.append(std::move(c));
    });
    const QSet<QUuid> components = ids;
    QSet<QUuid> blocks;
    each(j, "blocks", [&](const json& o) {
        circuit.blocks.append({once(id(o, "id")), string(o, "name")});
        blocks.insert(circuit.blocks.constLast().id);
    });
    each(j, "pages", [&](const json& o) {
        const Page page = electrical::pageFrom(o);
        const auto check = [&](const auto& list) {
            for (const auto& item : list) {
                once(item.id);
            }
        };
        once(page.id);
        check(page.symbols), check(page.lines), check(page.junctions), check(page.labels), check(page.supplies);
        check(page.openMarks), check(page.uses), check(page.tables);
        for (const PlacedSymbol& s : page.symbols) {
            if (!components.contains(s.part)) {
                refuse("a symbol on the page " + text(page.name) + " belongs to no part");
            }
        }
        if (!page.block.isNull() && !blocks.contains(page.block)) {
            refuse("the page " + text(page.name) + " belongs to a block that is not there");
        }
        for (const BlockUse& use : page.uses) {
            if (!blocks.contains(use.block)) {
                refuse("the box " + text(use.name) + " shows a block that is not there");
            }
        }
        circuit.pages.append(page);
    });
    for (const Block& b : circuit.blocks) {
        for (const Page& page : circuit.pages) {
            for (const BlockUse& use : page.uses) {
                if (page.block == b.id && holds(circuit, use.block, b.id)) {
                    refuse("the block " + text(b.name) + " is inside itself");
                }
            }
        }
    }
    each(j, "nets", [&](const json& o) {
        Net net{once(id(o, "id")), string(o, "name"), value(o, "given", false), value(o, "openMark", false), {}};
        each(o, "pins", [&](const json& p) { net.pins.append({pathFrom(p, "path"), id(p, "part"), string(p, "pin")}); });
        circuit.nets.append(std::move(net));
    });
    if (j.contains("numbering")) {
        circuit.numbering = numberingFrom(j.at("numbering"));
    }
    if (j.contains("classes")) {
        circuit.classes = classesFrom(j.at("classes"));
        QSet<QUuid> nets;
        for (const auto& net : std::as_const(circuit.nets)) nets.insert(net.id);
        for (const auto& key : circuit.classes.assigned.keys()) {
            if (!nets.contains(key)) circuit.classes.assigned.remove(key); // merged by hand, for example
        }
    }
    return circuit;
}

} // namespace bl::board
