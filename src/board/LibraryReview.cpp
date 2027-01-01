#include "board/LibraryReview.h"

#include "board/BoardDocument.h"
#include "board/Parts.h"
#include "board/Taken.h"
#include "planar/BoxIndex.h"

#include <QDir>
#include <algorithm>
#include <cmath>

namespace bl::board {
namespace {

[[noreturn]] void stop(const QString& reason) {
    throw std::runtime_error(reason.toStdString());
}

// Only what is not there stands in the way. A component without a body, say, can be used all the same.
QStringList missingIn(const WholePart& whole) {
    QStringList out;
    if (!whole.part.symbol.isEmpty() && !whole.symbol)
        out << QObject::tr("The symbol %1 is missing.").arg(whole.part.symbol);
    for (const auto& choice : whole.part.footprints) {
        if (!whole.footprints.contains(choice.footprint))
            out << QObject::tr("The footprint %1 is missing.").arg(choice.footprint);
        if (!choice.model.isEmpty() && !whole.models.contains(choice.model))
            out << QObject::tr("The 3D body %1 is missing.").arg(choice.model);
    }
    return out;
}

int placeOf(const LibraryPart& part, const QString& footprint) {
    for (int i = 0; i < part.footprints.size(); ++i)
        if (part.footprints[i].footprint == footprint)
            return i;
    return -1; // the designer has chosen another one
}

QString pointText(Point p) {
    return QStringLiteral("(%1, %2) mm").arg(planar::toMm(p.x)).arg(planar::toMm(p.y));
}

// Index both track ends once for the whole review. An end can just touch
// the edge of a pad even when its centre is outside it.
struct Ends {
    planar::BoxIndex index;
    std::vector<const Track*> tracks;
    explicit Ends(const Design& design) : tracks(design.layout.tracks.sorted()) {
        int key = 0;
        for (const auto* track : tracks) {
            Point radius{track->width / 2, track->width / 2};
            for (auto at : {track->from, track->to})
                index.put(key++, {at - radius, at + radius});
        }
    }
};

void impact(LibraryChange& change, const Design& design, const Parts& parts, const LibraryPart& old,
            const Ends& ends) {
    const auto& next = change.source;
    for (const auto* placement : design.layout.placements.sorted()) {
        const auto* c = parts.component(placement->component);
        if (!c || c->part != change.name)
            continue;
        const int was = placeOf(old, c->footprint), is = followingFootprint(old, was, next.part);
        if (is < 0)
            continue;
        const auto& footprint = *next.footprints.value(next.part.footprints[is].footprint);
        const auto reference = referenceOf(design, *placement);
        const auto add = [&](const QString& area, const QString& item, const QString& before, const QString& after) {
            change.differences.append(PartDifference{area, item, before, after, was, is});
        };
        QHash<QString, QList<Pad>> available;
        for (const auto& pad : footprint.pads)
            available[pad.number].append(placement->place.apply(pad));
        for (const auto& now : parts.pads(*placement)) {
            if (now.pad.number.isEmpty())
                continue;
            auto& choices = available[now.pad.number];
            const bool removed = choices.empty();
            Pad pad;
            if (!removed) {
                // Several mounting feet can have one number.
                auto found = std::ranges::min_element(choices, {}, [&](const Pad& p) {
                    auto delta = p.at - now.pad.at;
                    return std::hypot(double(delta.x), double(delta.y));
                });
                pad = *found;
                choices.erase(found);
            }
            if (!removed && now.pad == pad)
                continue;
            const auto label = reference + "." + now.pad.number;
            if (removed || pad.at != now.pad.at)
                add("pad", label, pointText(now.pad.at), removed ? QObject::tr("Removed") : pointText(pad.at));
            const auto before = copperOf(now.pad);
            const auto after = removed ? planar::Area{} : copperOf(pad);
            for (int key : ends.index.meeting(before.bounds())) {
                const auto* track = ends.tracks[key / 2];
                const auto on = [&](const Pad& p) {
                    return p.hole || (!track->layer.inner && track->layer.bottom == p.bottom);
                };
                if (!on(now.pad))
                    continue;
                const auto at = key % 2 ? track->to : track->from;
                const planar::Circle end{at, track->width / 2};
                if (planar::distance(end, before).nm <= 0 &&
                    (removed || !on(pad) || planar::distance(end, after).nm > 0))
                    add("track", QObject::tr("Track at %1").arg(label), QObject::tr("Ends at %1").arg(pointText(at)),
                        QObject::tr("Would miss the pad"));
            }
        }
    }
}

QList<Field> defaults(const LibraryPart& part) {
    auto fields = part.fields;
    if (!part.numbers.empty() && part.family == Quantity::None && !part.numbers.front().maker.isEmpty())
        fields.append({QObject::tr("Maker"), part.numbers.front().maker});
    return fields;
}

// A value or field the designer has overridden stays theirs.
void follow(Component& c, const LibraryPart& old, const LibraryPart& next) {
    if (c.symbol == old.symbol)
        c.symbol = next.symbol;
    if (const int i = followingFootprint(old, placeOf(old, c.footprint), next); i >= 0)
        c.footprint = next.footprints[i].footprint;
    if (c.value == old.value)
        c.value = next.value;
    auto number = [](const LibraryPart& item) {
        return item.family == Quantity::None ? item.numbers.value(0).number : QString();
    };
    if (c.partNumber == number(old))
        c.partNumber = number(next);
    const auto before = defaults(old), now = defaults(next);
    for (const auto& field : before) {
        auto current = std::ranges::find(c.fields, field);
        if (current == c.fields.end())
            continue;
        auto fresh = std::ranges::find(now, field.name, &Field::name);
        if (fresh == now.end())
            c.fields.erase(current);
        else
            *current = *fresh;
    }
    for (const auto& field : now) {
        if (std::ranges::find(before, field.name, &Field::name) == before.end() &&
            std::ranges::find(c.fields, field.name, &Field::name) == c.fields.end())
            c.fields.append(field);
    }
}

// Puts the library's copies in place of the design's. What only the old ones used goes with them, so
// that the new ones have the same names and nothing piles up.
void takeOver(Design& design, const QList<const LibraryChange*>& changes) {
    QMap<QString, LibraryPart> old;
    for (const auto* change : changes)
        old.insert(change->name, *design.parts.take(change->name));
    QSet<QString> symbols, footprints, models; // that something else uses
    for (const auto& part : std::as_const(design.parts)) {
        symbols.insert(part->symbol);
        for (const auto& choice : part->footprints) {
            footprints.insert(choice.footprint);
            models.insert(choice.model);
        }
    }
    for (const auto& page : std::as_const(design.circuit.pages))
        for (const auto& supply : page.supplies)
            symbols.insert(supply.symbol);
    for (const auto& c : std::as_const(design.circuit.components)) {
        const auto part = old.constFind(c.part);
        if (part == old.cend() || part->symbol != c.symbol)
            symbols.insert(c.symbol);
        if (part == old.cend() || !part->choice(c.footprint))
            footprints.insert(c.footprint);
    }
    auto drawn = std::make_shared<electrical::SymbolSet>(*design.symbols);
    for (const auto& part : std::as_const(old)) {
        if (!symbols.contains(part.symbol))
            drawn->remove(part.symbol);
        for (const auto& choice : part.footprints) {
            if (!footprints.contains(choice.footprint))
                design.footprints.remove(choice.footprint);
            if (!models.contains(choice.model))
                design.models.remove(choice.model);
        }
    }
    design.symbols = std::move(drawn);
    for (const auto* change : changes) {
        auto source = change->source;
        source.part.name = change->name;
        keep(design, source);
    }
    for (auto& c : design.circuit.components)
        if (const auto part = old.constFind(c.part); part != old.cend())
            follow(c, *part, *design.parts.value(c.part));
}

// A pin that stands elsewhere in the new symbol leaves its wire, or meets another one.
void rewire(LibraryChange& change, const Design& design, const Parts& parts) {
    Design trial = design;
    takeOver(trial, {&change});
    settle(trial);
    const auto ours = [&](const PinRef& pin) {
        const auto* c = parts.component(pin.component);
        return c && c->part == change.name;
    };
    QHash<PinRef, const Net*> after;
    for (const auto& net : std::as_const(trial.circuit.nets))
        for (const auto& pin : net.pins)
            if (ours(pin))
                after.insert(pin, &net);
    const auto others = [&](const Net& net) {
        QSet<PinRef> out;
        for (const auto& pin : net.pins)
            if (!ours(pin))
                out.insert(pin);
        return out;
    };
    for (const auto& net : design.circuit.nets) {
        if (net.pins.size() < 2 && !net.given)
            continue;
        for (const auto& pin : net.pins) {
            if (!ours(pin))
                continue;
            const auto* now = after.value(pin);
            const bool alone = !now || (now->pins.size() < 2 && !now->given);
            if (!alone && now->given == net.given &&
                (net.given ? now->name == net.name : others(*now) == others(net)))
                continue;
            change.differences.append(
                PartDifference{"wire", referenceOf(design.circuit, *parts.component(pin.component), pin.path) + "." + pin.number,
                               QObject::tr("On %1").arg(net.name),
                               alone ? QObject::tr("Would leave its wire") : QObject::tr("Would be on %1").arg(now->name)});
        }
    }
}
} // namespace

LibraryReview::LibraryReview(const Design& design, const Libraries& libraries) : m_before(design) {
    Parts parts(design);
    std::optional<Ends> ends;
    QHash<QString, QList<const Component*>> uses;
    for (const auto& component : design.circuit.components)
        uses[component.part].append(&component);
    for (const auto& item : design.parts) {
        const auto used = uses.value(item->name);
        if (item->library.isNull() || used.empty())
            continue;
        LibraryChange change{.name = item->name};
        for (const auto* component : used) {
            if (component->references.empty())
                change.references << component->reference;
            for (const auto& reference : component->references)
                change.references << reference.text;
        }
        const auto found = libraries.find(PartKey{item->library, item->original});
        if (!found) {
            change.problem =
                QObject::tr("The library or its entry %1 is missing. The design still has its copy.")
                    .arg(item->original);
            m_changes.append(std::move(change));
            continue;
        }
        change.source = found->library->whole(*found->part);
        change.differences = differencesBetween(wholePart(design, *item), change.source);
        if (change.differences.empty())
            continue;
        auto problems = missingIn(change.source);
        if (!change.source.symbol && problems.empty())
            problems << QObject::tr("The new component has no symbol.");
        QSet<QUuid> ids;
        for (const auto* component : used) {
            ids.insert(component->id);
            const int place = placeOf(*item, component->footprint);
            if (place >= 0 && followingFootprint(*item, place, change.source.part) < 0)
                problems << QObject::tr("%1 uses the footprint %2, which the library no longer offers. Choose "
                                        "another one for it first.")
                                .arg(component->reference, component->footprint);
        }
        if (change.source.symbol)
            for (const auto& page : design.circuit.pages)
                for (const auto& symbol : page.symbols)
                    if (ids.contains(symbol.part) && symbol.unit > change.source.symbol->units.size())
                        problems << QObject::tr("A unit on the drawing is missing in the new symbol.");
        problems.removeDuplicates();
        change.problem = problems.join("\n");
        if (problems.empty()) {
            if (std::ranges::any_of(change.differences, [](const auto& d) { return d.area == "symbol"; }))
                rewire(change, design, parts);
            if (!ends)
                ends.emplace(design);
            impact(change, design, parts, *item, *ends);
        }
        m_changes.append(std::move(change));
    }
}

int LibraryReview::apply(BoardDocument& board, const std::optional<QSet<QString>>& only) const {
    if (!sameInput(m_before, board.design()))
        stop(QObject::tr("The board changed. Compare again."));
    auto left = only.value_or(QSet<QString>{});
    QList<const LibraryChange*> taken;
    for (const auto& change : m_changes) {
        if (only && !left.remove(change.name))
            continue;
        if (change.problem.isEmpty())
            taken.append(&change);
        else if (only)
            stop(QObject::tr("Cannot update %1: %2").arg(change.name, change.problem));
    }
    if (!left.empty())
        stop(QObject::tr("Cannot update %1: nothing is different, or it is not on this board.").arg(*left.cbegin()));
    if (taken.empty())
        return 0;
    board.transact(QObject::tr("Update from Library"), [&](Design& design) {
        takeOver(design, taken);
        return true;
    });
    return int(taken.size());
}

bool publishCopy(const Design& design, const QString& name, Libraries& libraries, const QUuid& folder,
                 bool replace) {
    const auto part = design.parts.value(name);
    if (!part)
        stop(QObject::tr("There is no component called %1 in this design.").arg(name));
    auto whole = withPlainNames(wholePart(design, *part));
    if (const auto missing = missingIn(whole); !missing.empty())
        stop(missing.join("\n"));
    const auto key = part->original.isEmpty() ? part->name : part->original;
    const auto* entry = folder.isNull() ? &libraries.entries().at(1) : libraries.entry(folder);
    if (!entry || (entry->library && entry->library->readOnly()))
        stop(QObject::tr("Choose a writable library."));
    if (QDir(entry->folder).exists()) {
        const auto library = Library::read(entry->folder);
        if (const auto existing = library->find(key)) {
            const auto saved = library->whole(*existing);
            const auto changes = differencesBetween(saved, whole);
            if (changes.empty() && missingIn(saved).empty())
                return false;
            if (!replace) {
                constexpr int most = 6;
                QStringList lines{QObject::tr("A different component called %1 is there already.").arg(key)};
                for (const auto& change : changes.first(std::min<qsizetype>(most, changes.size())))
                    lines << QObject::tr("%1: %2 would become %3").arg(change.item, change.before, change.after);
                if (changes.size() > most)
                    lines << QObject::tr("and %1 more").arg(changes.size() - most);
                throw ReplacementRequired(lines.join("\n").toStdString());
            }
        }
    }
    whole.part.name = key;
    libraries.save(whole, folder);
    return true;
}

} // namespace bl::board
