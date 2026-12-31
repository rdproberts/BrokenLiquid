#include "board/CircuitCopy.h"

#include "board/Component.h"
#include "board/NetEdit.h"
#include "core/NameOrder.h"
#include "electrical/BusName.h"

#include <QCryptographicHash>
#include <QObject>
#include <QRegularExpression>

#include <algorithm>
#include <nlohmann/json.hpp>

namespace bl::board {

using electrical::BlockUse;

namespace {

// Everything a component is made of, copied from one design to another. `clash` is told the kind of a thing, its name and the one
// it has now, where something else has its name.
using Clash = std::function<void(const QString& kind, const QString& name, const QString& now)>;

void bring(Design& design, const Design& from, Component& c, const Clash& clash = {}) {
    const auto told = [&](const QString& kind, const QString& name, const QString& now) {
        if (clash && name != now) {
            clash(kind, name, now);
        }
        return now;
    };
    const QString symbolWord = QObject::tr("symbol"), footprintWord = QObject::tr("footprint");
    if (const auto part = from.parts.value(c.part)) {
        const auto old = std::ranges::find(part->footprints, c.footprint, &FootprintChoice::footprint);
        const qsizetype at = old == part->footprints.end() ? -1 : old - part->footprints.begin();
        const bool sameSymbol = c.symbol == part->symbol;
        c.part = told(QObject::tr("component"), c.part, keep(design, wholePart(from, *part)));
        const LibraryPart& now = *design.parts[c.part];
        c.symbol = sameSymbol ? told(symbolWord, c.symbol, now.symbol) : c.symbol;
        for (qsizetype i = 0; i < part->footprints.size(); ++i) {
            told(footprintWord, part->footprints[i].footprint, now.footprints[i].footprint);
            told(QObject::tr("3D body"), part->footprints[i].model, now.footprints[i].model);
        }
        c.footprint = at >= 0 ? now.footprints[at].footprint : c.footprint;
        if (sameSymbol && at >= 0) {
            return;
        }
    }
    if (const electrical::Symbol* symbol = from.symbols->find(c.symbol)) {
        c.symbol = told(symbolWord, c.symbol, keepOwn(design, *symbol));
    }
    if (const auto footprint = from.footprints.value(c.footprint)) {
        c.footprint = told(footprintWord, c.footprint, keepOwn(design, *footprint));
    }
}

bool isFree(const Circuit& circuit, const QString& reference) {
    return std::ranges::none_of(circuit.components, [&](const Component& c) {
        return c.reference == reference || std::ranges::any_of(c.references, [&](const Reference& r) { return r.text == reference; });
    });
}

QSet<QUuid> partsOn(const Page& page) {
    QSet<QUuid> parts;
    for (const electrical::PlacedSymbol& s : page.symbols) {
        parts.insert(s.part);
    }
    return parts;
}

const Block* blockIn(const Circuit& circuit, const QUuid& id) {
    const auto it = std::ranges::find(circuit.blocks, id, &Block::id);
    return it == circuit.blocks.end() ? nullptr : &*it;
}

// Takes the components and symbols of a page along, and the blocks whose boxes are on it.
void takeAlong(Design& out, const Design& design, Page page) {
    for (const QUuid& id : partsOn(page)) {
        const Component* c = component(design.circuit, id);
        if (c && !component(out.circuit, id)) {
            Component own = *c;
            own.references.clear(); // those are of uses of its block somewhere else
            bring(out, design, own);
            out.circuit.components.append(std::move(own));
        }
    }
    for (electrical::Supply& s : page.supplies) {
        if (const electrical::Symbol* symbol = design.symbols->find(s.symbol)) {
            s.symbol = keepOwn(out, *symbol);
        }
    }
    const QList<BlockUse> uses = page.uses;
    out.circuit.pages.append(std::move(page));
    for (const BlockUse& use : uses) {
        const Block* block = blockIn(design.circuit, use.block);
        if (!block || blockIn(out.circuit, use.block)) {
            continue;
        }
        out.circuit.blocks.append(*block);
        for (const Page& inside : design.circuit.pages) {
            if (inside.block == use.block) {
                takeAlong(out, design, inside);
            }
        }
    }
}

// A block as it is drawn, whatever its ids are, what its components are numbered and what the design calls their symbols: two with
// the same content are one block.
QByteArray contentOf(const Design& design, const QUuid& block) {
    QByteArray text;
    QHash<QByteArray, int> known; // ids, by when they came
    const auto add = [&](nlohmann::json j) {
        static const QRegularExpression ids(QStringLiteral("[0-9a-f]{8}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{4}-[0-9a-f]{12}"));
        const QString all = QString::fromStdString(j.dump());
        qsizetype from = 0;
        for (const QRegularExpressionMatch& id : ids.globalMatch(all)) {
            const QByteArray name = id.captured().toLatin1();
            const auto it = known.constFind(name);
            const int number = it == known.cend() ? *known.insert(name, static_cast<int>(known.size())) : *it;
            text += all.sliced(from, id.capturedStart() - from).toUtf8() + '#' + QByteArray::number(number);
            from = id.capturedEnd();
        }
        text += all.sliced(from).toUtf8() + '\n';
    };
    const auto symbolText = [&](const QString& name) {
        const electrical::Symbol* found = design.symbols->find(name);
        electrical::Symbol symbol = found ? *found : electrical::Symbol();
        symbol.name.clear();
        return electrical::fileOf(symbol);
    };
    for (Page page : design.circuit.pages) {
        if (page.block != block) {
            continue;
        }
        for (electrical::Supply& s : page.supplies) {
            text += symbolText(s.symbol);
            s.symbol.clear();
        }
        QByteArray inside;
        for (const BlockUse& use : page.uses) {
            inside += contentOf(design, use.block);
        }
        add(electrical::toJson(page));
        text += inside;
        for (const electrical::PlacedSymbol& s : page.symbols) {
            const Component* c = component(design.circuit, s.part);
            if (!c) {
                continue;
            }
            nlohmann::json j{{"value", c->value.toStdString()}, {"partNumber", c->partNumber.toStdString()}, {"doNotFit", c->doNotFit}};
            for (const Field& f : c->fields) {
                j["fields"].push_back({f.name.toStdString(), f.value.toStdString()});
            }
            add(j);
            text += symbolText(c->symbol);
            if (const auto footprint = design.footprints.value(c->footprint)) {
                Footprint own = *footprint;
                own.name.clear();
                add(toJson(own));
            }
        }
    }
    return QCryptographicHash::hash(text, QCryptographicHash::Sha256).toHex();
}

// New names for the signals of a page, each another one that nothing in the design has.
QMap<QString, QString> freshNames(const Design& design, const Design& from, const Page& page) {
    QSet<QString> taken, supplies = NameScopes(design.circuit).supplies() | NameScopes(from.circuit).supplies();
    for (const Page& p : design.circuit.pages) {
        for (const electrical::Label& l : p.labels) {
            for (const QString& signal : electrical::signalsOf(l.text)) {
                taken.insert(signal);
            }
        }
    }
    taken += supplies;
    for (int copy = 2;; ++copy) {
        const QString number = QString::number(copy);
        const auto stem = [&](const QString& name) {
            const bool open = name.isEmpty() || name.endsWith(u'_');
            return name + (open ? QString() : QStringLiteral("_")) + number;
        };
        QMap<QString, QString> names;
        // Signals of a range or a list first: a wire that leaves D[0..7] as D3 has to stay D3 of it.
        for (const electrical::Label& l : page.labels) {
            if (!electrical::isBus(l.text)) {
                continue;
            }
            const QStringList all = electrical::signalsOf(l.text), now = electrical::signalsOf(electrical::withStems(l.text, [&](const QString& name, bool list) {
                return list ? stem(name) : stem(name) + u'_'; // D_2_0, as D_20 is taken for the twentieth
            }));
            for (qsizetype i = 0; i < all.size() && i < now.size(); ++i) {
                if (all.at(i) != now.at(i) && !supplies.contains(all.at(i)) && !names.contains(all.at(i))) {
                    names.insert(all.at(i), now.at(i));
                }
            }
        }
        for (const electrical::Label& l : page.labels) {
            for (const QString& signal : electrical::signalsOf(l.text)) {
                if (!supplies.contains(signal) && !names.contains(signal)) {
                    names.insert(signal, stem(signal));
                }
            }
        }
        QSet<QString> now;
        for (const QString& name : std::as_const(names)) {
            now.insert(name);
        }
        if (now.size() == names.size() && !now.intersects(taken)) {
            return names;
        }
    }
}

QString renamedLabel(const QString& text, const QMap<QString, QString>& names) {
    if (!electrical::isBus(text)) {
        const QString own = electrical::signalsOf(text).value(0);
        return names.value(own, text);
    }
    QStringList now;
    for (const QString& signal : electrical::signalsOf(text)) {
        now << names.value(signal, signal);
    }
    return electrical::busNameFor(now);
}

// Puts the blocks of an excerpt into the design, those it does not have.
class Blocks {
public:
    Blocks(Design& design, const Design& from, const Clash& clash, QStringList& notes) : m_design(design), m_from(from), m_clash(clash), m_notes(notes) {}

    // The block here that is the same as that one of the excerpt; null: there is none, and the excerpt does not have it either.
    QUuid here(const QUuid& id) {
        if (const auto known = m_known.constFind(id); known != m_known.cend()) {
            return *known;
        }
        return m_known[id] = found(id);
    }
    const QHash<QUuid, QUuid>& components() const { return m_components; }

private:
    QUuid found(const QUuid& id) {
        const Block* block = blockIn(m_from.circuit, id);
        const bool drawn = block && std::ranges::any_of(m_from.circuit.pages, [&](const Page& p) { return p.block == id; });
        const Block* own = blockIn(m_design.circuit, id);
        if (!block || (own && (!drawn || m_from.fileId == m_design.fileId))) {
            if (own && drawn && contentOf(m_from, id) != contentOf(m_design, id)) {
                m_notes << QObject::tr("The block %1 was changed after this was copied. The box shows it as it is now.").arg(own->name);
            }
            return own ? id : QUuid();
        }
        const QByteArray content = contentOf(m_from, id);
        if (own && contentOf(m_design, id) == content) {
            return id;
        }
        for (const Block& other : std::as_const(m_design.circuit).blocks) {
            if (contentOf(m_design, other.id) == content) {
                return other.id;
            }
        }
        Block now{own ? QUuid::createUuid() : id, block->name};
        for (int i = 2; std::ranges::find(std::as_const(m_design.circuit).blocks, now.name, &Block::name) != m_design.circuit.blocks.cend(); ++i) {
            now.name = QStringLiteral("%1 (%2)").arg(block->name).arg(i);
        }
        if (now.name != block->name) {
            m_clash(QObject::tr("block"), block->name, now.name);
        }
        m_design.circuit.blocks.append(now);
        for (Page page : m_from.circuit.pages) {
            if (page.block == id) {
                page.id = QUuid::createUuid();
                page.block = now.id;
                put(std::move(page));
            }
        }
        return now.id;
    }

    void put(Page page) {
        electrical::renew(page);
        for (electrical::PlacedSymbol& s : page.symbols) {
            QUuid& part = m_components[s.part];
            const Component* c = component(m_from.circuit, s.part);
            if (part.isNull() && c) {
                Component own = *c; // its reference is told apart from others by the box it is in
                part = own.id = QUuid::createUuid();
                bring(m_design, m_from, own, m_clash);
                m_design.circuit.components.append(std::move(own));
            }
            s.part = part;
        }
        page.symbols.removeIf([](const electrical::PlacedSymbol& s) { return s.part.isNull(); });
        for (electrical::Supply& s : page.supplies) {
            if (const electrical::Symbol* symbol = m_from.symbols->find(s.symbol)) {
                s.symbol = keepOwn(m_design, *symbol);
            }
        }
        for (BlockUse& u : page.uses) {
            u.block = here(u.block);
        }
        page.uses.removeIf([](const BlockUse& u) { return u.block.isNull(); });
        m_design.circuit.pages.append(std::move(page));
    }

    Design& m_design;
    const Design& m_from;
    const Clash& m_clash;
    QStringList& m_notes;
    QHash<QUuid, QUuid> m_known, m_components;
};

} // namespace

Design excerpt(const Design& design, const QUuid& page, const QSet<QUuid>& ids) {
    Design out;
    out.fileId = design.fileId; // where it is from
    out.units = design.units;
    out.drafting.symbols = design.drafting.symbols;
    const int number = pageAt(design.circuit, page);
    if (number < 0) {
        return out;
    }
    Page part = electrical::only(design.circuit.pages.at(number), ids);
    part.block = {};
    takeAlong(out, design, std::move(part));
    // In the order of the design, so that a copy numbers them the same way round.
    std::ranges::sort(out.circuit.components, {}, [&](const Component& c) { return component(design.circuit, c.id); });
    return out;
}

QSet<QUuid> withWires(const Design& design, const Page& page, const QSet<QUuid>& symbols) {
    const electrical::Joints joints = electrical::jointsOf(page, pinsIn(design));
    QSet<QUuid> out = symbols;
    // A piece of wire comes along when it is on pins of theirs, and on nothing else that has pins.
    std::vector<char> inside(joints.wires.size(), 0), outside(joints.wires.size(), 0);
    for (int s = 0; s < page.symbols.size(); ++s) {
        for (const int wire : joints.pins[static_cast<std::size_t>(s)]) {
            if (wire >= 0) {
                (symbols.contains(page.symbols.at(s).id) ? inside : outside)[static_cast<std::size_t>(wire)] = 1;
            }
        }
    }
    for (int u = 0; u < page.uses.size(); ++u) {
        for (std::size_t p = 0; p < joints.blockPins[static_cast<std::size_t>(u)].size(); ++p) {
            const int wire = joints.blockPins[static_cast<std::size_t>(u)][p];
            if (wire >= 0 && !electrical::isBus(page.uses.at(u).pins.at(static_cast<qsizetype>(p)).name)) {
                outside[static_cast<std::size_t>(wire)] = 1;
            }
        }
    }
    const auto comes = [&](int wire) { return wire >= 0 && inside[static_cast<std::size_t>(wire)] && !outside[static_cast<std::size_t>(wire)]; };
    for (int i = 0; i < page.lines.size(); ++i) {
        if (!page.lines.at(i).bus && comes(joints.lines[static_cast<std::size_t>(i)])) {
            out.insert(page.lines.at(i).id);
        }
    }
    for (int i = 0; i < page.labels.size(); ++i) {
        if (!electrical::isBus(page.labels.at(i).text) && comes(joints.labels[static_cast<std::size_t>(i)])) {
            out.insert(page.labels.at(i).id);
        }
    }
    for (int i = 0; i < page.supplies.size(); ++i) {
        if (comes(joints.supplies[static_cast<std::size_t>(i)])) {
            out.insert(page.supplies.at(i).id);
        }
    }
    for (int i = 0; i < page.openMarks.size(); ++i) {
        if (comes(joints.openMarks[static_cast<std::size_t>(i)])) {
            out.insert(page.openMarks.at(i).id);
        }
    }
    const electrical::Page chosen = electrical::only(page, out);
    for (const electrical::Junction& j : page.junctions) {
        const bool on = std::ranges::any_of(chosen.lines, [&](const electrical::Line& l) {
            const Point way = l.to - l.from, to = j.at - l.from;
            return way.x * to.y == way.y * to.x && std::min(l.from.x, l.to.x) <= j.at.x && j.at.x <= std::max(l.from.x, l.to.x) &&
                   std::min(l.from.y, l.to.y) <= j.at.y && j.at.y <= std::max(l.from.y, l.to.y);
        });
        if (on) {
            out.insert(j.id);
        }
    }
    return out;
}

Pasted pasteCircuit(Design& design, const QUuid& page, const Design& from, const PasteOptions& how) {
    Pasted out;
    if (pageAt(design.circuit, page) < 0 || from.circuit.pages.isEmpty()) {
        return out;
    }
    const auto note = [&](const QString& text) {
        if (!out.notes.contains(text)) {
            out.notes << text;
        }
    };
    const Clash clash = [&](const QString& kind, const QString& name, const QString& now) {
        note(QObject::tr("This design has another %1 called %2. The copy brings its own as %3.").arg(kind, name, now));
    };
    Page part = from.circuit.pages.front();
    electrical::transform(part, electrical::idsOn(part), how.by);
    electrical::renew(part);
    if (how.newNames) {
        const QMap<QString, QString> names = freshNames(design, from, part);
        for (electrical::Label& l : part.labels) {
            l.text = renamedLabel(l.text, names);
        }
        out.renamed = names;
    }
    const QSet<QUuid> drawn = partsOn(part);
    for (const Component& c : from.circuit.components) {
        if (!drawn.contains(c.id)) {
            continue; // of a block
        }
        Component own = c;
        own.id = QUuid::createUuid();
        out.components.insert(c.id, own.id);
        bring(design, from, own, clash);
        if (own.reference.isEmpty() || !isFree(design.circuit, own.reference)) {
            QString prefix = own.reference;
            while (!prefix.isEmpty() && prefix.back().isDigit()) {
                prefix.chop(1);
            }
            const electrical::Symbol* symbol = design.symbols->find(own.symbol);
            own.reference = nextReference(design.circuit, !prefix.isEmpty() ? prefix : symbol && !symbol->prefix.isEmpty() ? symbol->prefix : QStringLiteral("U"), page);
            own.fresh = true, own.locked = false; // it is not the one somebody named
        }
        design.circuit.components.append(std::move(own));
    }
    Blocks blocks(design, from, clash, out.notes);
    QList<QUuid> usedBlocks;
    for (const BlockUse& u : part.uses) {
        usedBlocks << blocks.here(u.block); // may add pages, so the page is looked up after it
    }
    Page& on = design.circuit.pages[pageAt(design.circuit, page)];
    QList<QUuid>& made = out.items;
    for (electrical::PlacedSymbol& s : part.symbols) {
        s.part = out.components.value(s.part);
        if (!s.part.isNull()) {
            made << s.id;
            on.symbols.append(std::move(s));
        }
    }
    for (electrical::Supply& s : part.supplies) {
        if (const electrical::Symbol* symbol = from.symbols->find(s.symbol)) {
            const QString now = keepOwn(design, *symbol);
            if (now != s.symbol) {
                clash(QObject::tr("symbol"), s.symbol, now);
            }
            s.symbol = now;
        }
    }
    for (qsizetype i = 0; i < part.uses.size(); ++i) {
        BlockUse& u = part.uses[i];
        u.block = usedBlocks.at(i);
        if (u.block.isNull()) {
            note(QObject::tr("The box %1 was left out: its block is not in this design.").arg(u.name));
            continue;
        }
        if (!on.block.isNull() && holds(design.circuit, u.block, on.block)) {
            note(QObject::tr("The box %1 was left out: this page belongs to its block, which cannot be inside itself.").arg(u.name));
            continue;
        }
        const QString wanted = u.name;
        for (int k = 2; std::ranges::find(on.uses, u.name, &BlockUse::name) != on.uses.end(); ++k) {
            u.name = QStringLiteral("%1 %2").arg(wanted).arg(k);
        }
        made << u.id;
        on.uses.append(std::move(u));
    }
    const auto add = [&](auto& list, auto& things) {
        for (auto& thing : things) {
            made << thing.id;
            list.append(std::move(thing));
        }
    };
    add(on.lines, part.lines);
    add(on.junctions, part.junctions);
    add(on.labels, part.labels);
    add(on.supplies, part.supplies);
    add(on.openMarks, part.openMarks);
    add(on.tables, part.tables);
    out.components.insert(blocks.components());
    return out;
}

QList<QUuid> paste(Design& design, const QUuid& page, const Design& from, const electrical::Pose& by) {
    return pasteCircuit(design, page, from, {.by = by}).items;
}

QStringList joinedBy(const Design& before, const Design& after, const Design& from, const Pasted& pasted) {
    QSet<QUuid> there; // components of before
    for (const Component& c : before.circuit.components) {
        there.insert(c.id);
    }
    const QSet<QUuid> items(pasted.items.begin(), pasted.items.end());
    QHash<std::pair<QUuid, QString>, const Net*> nets; // by pin; in a block that is used twice one use stands for all
    QStringList withOthers, supplies;
    const NameScopes scopes(after.circuit);
    QSet<QUuid> own(pasted.components.cbegin(), pasted.components.cend());
    for (const Net& net : after.circuit.nets) {
        bool mine = false, others = false;
        for (const PinRef& pin : net.pins) {
            const bool copy = (own.contains(pin.component) && !there.contains(pin.component)) ||
                              std::ranges::any_of(pin.path, [&](const QUuid& box) { return items.contains(box); });
            mine |= copy, others |= !copy;
            if (copy) {
                nets.tryEmplace({pin.component, pin.number}, &net);
            }
        }
        if (mine && others) {
            (scopes.supplies().contains(net.name) ? supplies : withOthers) << net.name;
        }
    }
    QStringList out;
    const auto sorted = [](QStringList names) {
        std::ranges::sort(names, [](const QString& a, const QString& b) { return compareNames(a, b) < 0; });
        constexpr qsizetype most = 12; // a longer list is read by nobody
        const qsizetype more = names.size() - most;
        return names.mid(0, most).join(QStringLiteral(", ")) + (more > 0 ? QObject::tr(" and %1 more").arg(more) : QString());
    };
    if (!withOthers.isEmpty()) {
        out << QObject::tr("Joined with nets that are here: %1.").arg(sorted(withOthers));
    }
    if (!supplies.isEmpty()) {
        out << QObject::tr("On the same supplies: %1.").arg(sorted(supplies));
    }
    QHash<const Net*, QSet<QUuid>> copies; // which nets of the excerpt each of them is
    QHash<QUuid, QString> names;
    for (const Net& net : connect(from.circuit, *from.symbols).nets) {
        names.insert(net.id, net.name);
        for (const PinRef& pin : net.pins) {
            if (const Net* now = pin.path.isEmpty() ? nets.value({pasted.components.value(pin.component), pin.number}) : nullptr) {
                copies[now].insert(net.id);
            }
        }
    }
    for (const Net& net : after.circuit.nets) { // in their order, so the same is said each time
        const QSet<QUuid> ids = copies.value(&net);
        if (ids.size() > 1) {
            QStringList all;
            for (const QUuid& id : ids) {
                all << names.value(id);
            }
            out << QObject::tr("These nets of the copy are one here: %1.").arg(sorted(all));
        }
    }
    if (const QString effect = effectOf(before.circuit, after.circuit).text(); !effect.isEmpty()) {
        out << effect;
    }
    return out;
}

} // namespace bl::board
