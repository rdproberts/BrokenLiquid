#include "board/Numbering.h"

#include "core/NameOrder.h"
#include "electrical/Json.h"

#include <QObject>
#include <QSet>

#include <algorithm>
#include <limits>

namespace bl::board {
namespace {

// Parts no further apart than this up or down stand in one row, however they are drawn.
constexpr std::int64_t kRow = 4 * electrical::kGrid;

struct Name {
    QString prefix;
    int number = -1; // none
};

Name partsOf(const QString& reference) {
    qsizetype end = reference.size();
    while (end > 0 && reference.at(end - 1) >= u'0' && reference.at(end - 1) <= u'9') {
        --end;
    }
    bool ok = false;
    const int number = reference.sliced(end).toInt(&ok);
    return {reference.first(end), ok ? number : -1};
}

// "R?" and nothing at all wait for a number.
bool waits(const QString& reference) { return reference.isEmpty() || reference.endsWith(u'?'); }

QString keyOf(const QString& reference) { return reference.toCaseFolded(); }

QString prefixOfSymbol(const Design& design, const Component& component) {
    const electrical::Symbol* symbol = design.symbols->find(component.symbol);
    return symbol && !symbol->prefix.isEmpty() ? symbol->prefix : QStringLiteral("U");
}

// The symbols of a page in the order people read them.
std::vector<const electrical::PlacedSymbol*> inOrder(const Page& page, bool down) {
    std::vector<const electrical::PlacedSymbol*> all;
    for (const electrical::PlacedSymbol& s : page.symbols) {
        all.push_back(&s);
    }
    const auto across = [down](const electrical::PlacedSymbol* s) { return down ? s->pose.at.x : -s->pose.at.y; }; // from row to row
    const auto along = [down](const electrical::PlacedSymbol* s) { return down ? -s->pose.at.y : s->pose.at.x; };
    std::ranges::stable_sort(all, {}, across);
    for (std::size_t from = 0; from < all.size();) {
        std::size_t to = from + 1;
        while (to < all.size() && across(all[to]) - across(all[from]) <= kRow) {
            ++to;
        }
        std::ranges::stable_sort(all.begin() + static_cast<std::ptrdiff_t>(from), all.begin() + static_cast<std::ptrdiff_t>(to), {}, along);
        from = to;
    }
    return all;
}

} // namespace

int startOf(const Circuit& circuit, const QUuid& page) {
    const NumberingRule& rule = circuit.numbering;
    if (!rule.byPage) {
        return rule.first;
    }
    if (const auto own = rule.pages.constFind(page); own != rule.pages.cend()) {
        return *own;
    }
    const auto it = std::ranges::find(circuit.pages, page, &Page::id);
    return it == circuit.pages.end() ? rule.first : 100 * static_cast<int>(it - circuit.pages.begin() + 1) + 1;
}

QString prefixOf(const Design& design, const Component& component) {
    const QString& reference = component.reference;
    QString letters = reference;
    if (waits(reference)) {
        while (letters.endsWith(u'?')) {
            letters.chop(1);
        }
        return letters.isEmpty() ? prefixOfSymbol(design, component) : letters;
    }
    const Name name = partsOf(reference);
    if (name.number < 0) {
        return reference == prefixOfSymbol(design, component) ? reference : QString();
    }
    // "J1A2" is made up of numbers in another way.
    return std::ranges::any_of(name.prefix, [](QChar c) { return c.isDigit(); }) ? QString()
           : name.prefix.isEmpty()                                              ? prefixOfSymbol(design, component)
                                                                                : name.prefix;
}

QString nextReference(const Circuit& circuit, const QString& prefix, const QUuid& page) {
    QSet<QString> taken;
    for (const Component& c : circuit.components) {
        taken.insert(keyOf(c.reference));
        for (const Reference& r : c.references) {
            taken.insert(keyOf(r.text));
        }
    }
    for (int i = startOf(circuit, page);; ++i) {
        if (const QString name = prefix + QString::number(i); !taken.contains(keyOf(name))) {
            return name;
        }
    }
}

std::vector<Renumbered> renumbered(const Design& design, Renumber which) {
    const Circuit& circuit = design.circuit;
    struct Place { // of a part, among those of its block
        int page = std::numeric_limits<int>::max(), rank = 0;
    };
    QHash<std::pair<QUuid, QUuid>, Place> places; // by block and component: one of several units may be on another page
    for (int p = 0; p < circuit.pages.size(); ++p) {
        const Page& page = circuit.pages.at(p);
        int rank = 0;
        for (const electrical::PlacedSymbol* s : inOrder(page, circuit.numbering.down)) {
            places.tryEmplace({page.block, s->part}, Place{p, rank++});
        }
    }
    QHash<QUuid, QUuid> blockOf; // by box
    for (const Page& page : circuit.pages) {
        for (const electrical::BlockUse& use : page.uses) {
            blockOf.insert(use.id, use.block);
        }
    }

    struct Entry {
        Renumbered part;
        const Component* component = nullptr;
        Place place;
        int use = 0; // of its block: one is numbered whole before the next
        bool open = false; // it gets a new one
    };
    std::vector<Entry> all;
    QList<Path> uses;
    QSet<QUuid> real;
    int index = 0;
    for (const PartUse& use : usesOf(circuit)) {
        if (uses.isEmpty() || uses.constLast() != use.path) { // they come use by use
            uses.append(use.path);
        }
        const auto place = places.constFind({use.path.isEmpty() ? QUuid() : blockOf.value(use.path.constLast()), use.component->id});
        Entry entry{.component = use.component, .place = place == places.cend() ? Place{.rank = index} : *place, .use = static_cast<int>(uses.size())};
        entry.part = {use.component->id, use.path, place == places.cend() ? -1 : place->page, referenceOf(circuit, *use.component, use.path), {}};
        entry.part.after = entry.part.before;
        all.push_back(std::move(entry));
        real.insert(use.component->id);
        ++index;
    }
    std::ranges::stable_sort(all, {}, [](const Entry& e) { return std::tuple(e.place.page, e.use, e.place.rank); });

    QSet<QString> taken;
    for (const Component& c : circuit.components) { // of blocks that nothing uses yet
        if (!real.contains(c.id)) {
            taken.insert(keyOf(c.reference));
        }
    }
    const auto keeps = [&](Entry& e) {
        e.part.kept = e.component->locked || prefixOf(design, *e.component).isEmpty();
        return e.part.kept;
    };
    for (Entry& e : all) {
        if (keeps(e)) {
            taken.insert(keyOf(e.part.before));
        }
    }
    const auto hasOwn = [](const Entry& e) {
        const auto& own = e.component->references; // none in any use: they are told apart by the names of the boxes
        return e.part.path.isEmpty() || own.isEmpty() || std::ranges::find(own, e.part.path, &Reference::path) != own.end();
    };
    for (Entry& e : all) {
        if (e.part.kept) {
            continue;
        }
        const QString key = keyOf(e.part.before);
        e.open = which == Renumber::All || e.component->fresh || waits(e.component->reference) || partsOf(e.part.before).number < 0 || !hasOwn(e) ||
                 taken.contains(key);
        if (!e.open) {
            taken.insert(key);
        }
    }
    QHash<std::pair<QString, int>, int> next; // by letters, and by page where each has its own start
    for (Entry& e : all) {
        if (!e.open) {
            continue;
        }
        const QString prefix = prefixOf(design, *e.component);
        const QUuid page = e.part.page < 0 ? QUuid() : circuit.pages.at(e.part.page).id;
        const auto [number, isNew] = next.tryEmplace({keyOf(prefix), circuit.numbering.byPage ? e.part.page : 0}, startOf(circuit, page));
        do {
            e.part.after = prefix + QString::number((*number)++);
        } while (taken.contains(keyOf(e.part.after)));
        taken.insert(keyOf(e.part.after));
    }

    std::vector<Renumbered> out;
    out.reserve(all.size());
    for (Entry& e : all) {
        out.push_back(std::move(e.part));
    }
    return out;
}

void renumber(Circuit& circuit, const std::vector<Renumbered>& parts) {
    QHash<QUuid, qsizetype> index;
    for (qsizetype i = 0; i < circuit.components.size(); ++i) {
        index.insert(circuit.components.at(i).id, i);
    }
    QSet<QUuid> seen;
    for (const Renumbered& part : parts) {
        const auto at = index.constFind(part.component);
        if (at == index.cend()) {
            continue;
        }
        const bool first = !seen.contains(part.component);
        seen.insert(part.component);
        if (!part.changes() && !circuit.components.at(*at).fresh) {
            continue; // or the list is copied for nothing
        }
        Component& c = circuit.components[*at];
        c.fresh = false;
        if (!part.changes()) {
            continue;
        }
        if (part.path.isEmpty()) {
            c.reference = part.after;
            continue;
        }
        const auto own = std::ranges::find(c.references, part.path, &Reference::path);
        if (own == c.references.end()) {
            c.references.append({part.path, part.after});
        } else {
            own->text = part.after;
        }
        if (first) {
            c.reference = part.after; // what the page of the block says
        }
    }
}

void rename(Circuit& circuit, const QUuid& id, const QString& reference) {
    const auto& all = std::as_const(circuit).components;
    const auto it = std::ranges::find(all, id, &Component::id);
    if (it == all.end() || it->reference == reference) {
        return;
    }
    Path first;
    if (!it->references.isEmpty()) {
        for (const PartUse& use : usesOf(circuit)) {
            if (use.component->id == id) {
                first = use.path;
                break;
            }
        }
    }
    Component& c = circuit.components[it - all.begin()];
    c.reference = reference;
    c.fresh = false;
    if (const auto own = std::ranges::find(c.references, first, &Reference::path); own != c.references.end()) {
        own->text = reference;
    }
}

namespace {
// Which parts have a reference, spelled as the first has it.
struct Called {
    QString text;
    int count = 0;
    QSet<QUuid> components;
};
std::vector<Called> called(const Circuit& circuit) {
    std::vector<Called> all;
    QHash<QString, std::size_t> index;
    for (const PartUse& use : usesOf(circuit)) {
        const QString text = referenceOf(circuit, *use.component, use.path);
        const auto [it, isNew] = index.tryEmplace(keyOf(text), all.size());
        if (isNew) {
            all.push_back({text});
        }
        Called& one = all[*it];
        ++one.count;
        one.components.insert(use.component->id);
    }
    return all;
}
} // namespace

QStringList doubledReferences(const Circuit& circuit) {
    QStringList out;
    for (const Called& one : called(circuit)) {
        if (one.count > 1 && !waits(one.text)) {
            out << one.text;
        }
    }
    std::ranges::sort(out, [](const QString& a, const QString& b) { return compareNames(a, b) < 0; });
    return out;
}

QHash<QUuid, QString> referenceProblems(const Circuit& circuit) {
    QHash<QUuid, QString> out;
    for (const Called& one : called(circuit)) {
        const QString why = waits(one.text)  ? QObject::tr("It has no number yet.")
                            : one.count > 1 ? QObject::tr("%n components are called %1.", nullptr, one.count).arg(one.text)
                                            : QString();
        if (!why.isEmpty()) {
            for (const QUuid& id : one.components) {
                out.insert(id, why);
            }
        }
    }
    return out;
}

// --- files ---------------------------------------------------------------------------------------------

using namespace electrical::files;

json toJson(const NumberingRule& rule) {
    json j = json::object();
    if (rule.down) {
        j["down"] = true;
    }
    if (rule.first != 1) {
        j["first"] = rule.first;
    }
    if (rule.byPage) {
        j["byPage"] = true;
    }
    for (const auto& [page, start] : rule.pages.asKeyValueRange()) {
        j["pages"][text(page)] = start; // sorted by the id, so that the same rule is the same text
    }
    return j;
}

NumberingRule numberingFrom(const json& j) {
    const auto start = [](int number) {
        if (number < 0 || number > kLastStart) {
            refuse("the references of a page cannot start there");
        }
        return number;
    };
    NumberingRule rule{.down = value(j, "down", false), .first = start(value(j, "first", 1)), .byPage = value(j, "byPage", false)};
    if (j.contains("pages")) {
        for (const auto& [page, number] : j.at("pages").items()) {
            if (!number.is_number_integer()) {
                refuse("where the references of a page start is no number");
            }
            rule.pages.insert(idFrom(page), start(number.get<int>()));
        }
    }
    return rule;
}

} // namespace bl::board
