#include "board/PartsList.h"

#include "board/Component.h"
#include "board/Numbering.h"
#include "core/NameOrder.h"
#include "doc/Csv.h"
#include "electrical/Json.h"

#include <QObject>
#include <QSet>

#include <algorithm>

namespace bl::board {
namespace {

using electrical::PartValue;

const QString kMakerField = QStringLiteral("Maker");
constexpr QChar kApart(0x1f); // between the pieces of a key

qsizetype fieldAt(const Component& c, const QString& name) {
    const auto it = std::ranges::find_if(c.fields, [&](const Field& f) { return f.name.compare(name, Qt::CaseInsensitive) == 0; });
    return it == c.fields.end() ? -1 : it - c.fields.begin();
}
QString fieldOf(const Component& c, const QString& name) {
    const qsizetype at = fieldAt(c, name);
    return at < 0 ? QString() : c.fields.at(at).value.trimmed();
}

QString lettersOf(const Design& design, const Component& c) {
    const QString prefix = prefixOf(design, c);
    return prefix.isEmpty() ? c.reference : prefix;
}

Quantity quantityOf(const Design& design, const Component& c) {
    const auto part = design.parts.value(c.part);
    if (part && part->family != Quantity::None) {
        return part->family;
    }
    const electrical::Symbol* symbol = design.symbols->find(c.symbol); // rather than a reference somebody typed
    return electrical::quantityOf(symbol && !symbol->prefix.isEmpty() ? symbol->prefix : lettersOf(design, c));
}

QString componentOf(const Component& c) { return c.part.isEmpty() ? c.symbol : c.part; }

QString descriptionOf(const Design& design, const Component& c) {
    if (const auto part = design.parts.value(c.part); part && !part->description.isEmpty()) {
        return part->description;
    }
    const electrical::Symbol* symbol = design.symbols->find(c.symbol);
    return symbol ? symbol->title : QString();
}

// What one part says in a column.
QString cellOf(const Design& design, const Component& c, const QString& key) {
    if (key == column::kValue) return c.value.trimmed();
    if (key == column::kPartNumber) return c.partNumber.trimmed();
    if (key == column::kMaker) return fieldOf(c, kMakerField);
    if (key == column::kAlternatives) return textOf(alternativesOf(design, c));
    if (key == column::kFootprint) return c.footprint;
    if (key == column::kDescription) return descriptionOf(design, c);
    if (key == column::kComponent) return componentOf(c);
    if (key == column::kDoNotFit) return c.doNotFit ? QObject::tr("Do not fit") : QString();
    if (key == column::kLocked) return c.locked ? QObject::tr("Locked") : QString();
    if (key == column::kPage) {
        QStringList pages;
        for (const Page& page : design.circuit.pages) {
            if (std::ranges::find(page.symbols, c.id, &electrical::PlacedSymbol::part) != page.symbols.end()) {
                pages << page.name;
            }
        }
        return pages.join(QStringLiteral(", "));
    }
    return fieldOf(c, key);
}

// All that makes it another thing to buy.
QString kindOf(const Design& design, const Component& c, const PartValue& value) {
    QStringList all{c.doNotFit ? QStringLiteral("-") : QString(), value.key(), c.partNumber.trimmed(), c.footprint,
                    textOf(alternativesOf(design, c))};
    if (c.partNumber.trimmed().isEmpty()) {
        all << c.part << c.symbol << lettersOf(design, c);
    }
    QStringList fields;
    for (const Field& f : c.fields) {
        if (!f.value.trimmed().isEmpty()) {
            fields << f.name.toCaseFolded() + QChar(0x1e) + f.value.trimmed();
        }
    }
    fields.sort();
    return (all + fields).join(kApart);
}

int compareReferences(const PartsRow& a, const PartsRow& b) {
    return compareNames(a.references.isEmpty() ? QString() : a.references.front(), b.references.isEmpty() ? QString() : b.references.front());
}

} // namespace

QString titleOf(const QString& key) {
    static const QHash<QString, const char*> known{{column::kReferences, QT_TRANSLATE_NOOP("QObject", "References")},
                                                   {column::kQuantity, QT_TRANSLATE_NOOP("QObject", "Quantity")},
                                                   {column::kValue, QT_TRANSLATE_NOOP("QObject", "Value")},
                                                   {column::kPartNumber, QT_TRANSLATE_NOOP("QObject", "Part number")},
                                                   {column::kMaker, QT_TRANSLATE_NOOP("QObject", "Maker")},
                                                   {column::kAlternatives, QT_TRANSLATE_NOOP("QObject", "Alternatives")},
                                                   {column::kFootprint, QT_TRANSLATE_NOOP("QObject", "Footprint")},
                                                   {column::kDescription, QT_TRANSLATE_NOOP("QObject", "Description")},
                                                   {column::kComponent, QT_TRANSLATE_NOOP("QObject", "Component")},
                                                   {column::kDoNotFit, QT_TRANSLATE_NOOP("QObject", "Do not fit")},
                                                   {column::kLocked, QT_TRANSLATE_NOOP("QObject", "Locked")},
                                                   {column::kPage, QT_TRANSLATE_NOOP("QObject", "Page")}};
    const char* title = known.value(key);
    return title ? QObject::tr(title) : key;
}

QList<PartsColumn> partsColumns(const Design& design) {
    QList<PartsColumn> all;
    for (const QString& key : {column::kReferences, column::kQuantity, column::kValue, column::kFootprint, column::kMaker, column::kPartNumber,
                               column::kAlternatives, column::kDoNotFit, column::kDescription, column::kComponent, column::kPage}) {
        const bool follows = key == column::kReferences || key == column::kQuantity || key == column::kDescription || key == column::kComponent ||
                             key == column::kPage;
        all.append({key, titleOf(key), !follows});
    }
    QSet<QString> seen{kMakerField.toCaseFolded()};
    QStringList fields;
    for (const Component& c : design.circuit.components) {
        for (const Field& f : c.fields) {
            if (!seen.contains(f.name.toCaseFolded())) {
                seen.insert(f.name.toCaseFolded());
                fields << f.name;
            }
        }
    }
    for (const QString& key : design.list.columns) { // one that no part has any more, or not yet
        if (std::ranges::find(all, key, &PartsColumn::key) == all.end() && !seen.contains(key.toCaseFolded())) {
            seen.insert(key.toCaseFolded());
            fields << key;
        }
    }
    std::ranges::sort(fields, [](const QString& a, const QString& b) { return compareNames(a, b) < 0; });
    for (const QString& name : std::as_const(fields)) {
        all.append({name, name, true});
    }
    return all;
}

QList<QUuid> PartsRow::components() const {
    QList<QUuid> all;
    QSet<QUuid> seen;
    for (const PartUse& use : uses) {
        if (!seen.contains(use.component->id)) {
            seen.insert(use.component->id);
            all << use.component->id;
        }
    }
    return all;
}

std::vector<PartsRow> partsOf(const Design& design, bool notFitted, PartsBy by) {
    struct Known {
        QString key, letters;
        PartValue value;
    };
    QHash<const Component*, Known> known;
    std::vector<PartsRow> rows;
    std::vector<QString> letters;
    QHash<QString, std::size_t> index;
    for (const PartUse& use : usesOf(design.circuit)) {
        const Component& c = *use.component;
        if (c.doNotFit && !notFitted) {
            continue;
        }
        auto it = known.find(&c);
        if (it == known.end()) {
            const PartValue value = electrical::valueOf(c.value, quantityOf(design, c));
            it = known.insert(&c, {by == PartsBy::Kind ? kindOf(design, c, value) : c.id.toString(), lettersOf(design, c), value});
        }
        const auto [at, isNew] = index.tryEmplace(it->key, rows.size());
        if (isNew) {
            rows.push_back({.fitted = !c.doNotFit, .value = it->value});
            letters.push_back(it->letters);
        }
        rows[*at].uses.push_back(use);
        rows[*at].references << referenceOf(design.circuit, c, use.path);
    }
    for (PartsRow& row : rows) { // both lists in one order
        std::vector<std::size_t> order(row.uses.size());
        for (std::size_t i = 0; i < order.size(); ++i) {
            order[i] = i;
        }
        std::ranges::stable_sort(order, [&](std::size_t a, std::size_t b) {
            return compareNames(row.references.at(static_cast<qsizetype>(a)), row.references.at(static_cast<qsizetype>(b))) < 0;
        });
        PartsRow sorted{.fitted = row.fitted, .value = row.value};
        for (std::size_t i : order) {
            sorted.uses.push_back(row.uses[i]);
            sorted.references << row.references.at(static_cast<qsizetype>(i));
        }
        row = std::move(sorted);
    }
    std::vector<std::size_t> order(rows.size());
    for (std::size_t i = 0; i < order.size(); ++i) {
        order[i] = i;
    }
    std::ranges::stable_sort(order, [&](std::size_t i, std::size_t k) {
        const PartsRow &a = rows[i], &b = rows[k];
        if (by == PartsBy::Kind) {
            if (a.fitted != b.fitted) {
                return a.fitted;
            }
            for (const int order : {compareNames(letters[i], letters[k]), a.value.compare(b.value), compareNames(a.first().footprint, b.first().footprint)}) {
                if (order != 0) {
                    return order < 0;
                }
            }
        }
        return compareReferences(a, b) < 0;
    });
    std::vector<PartsRow> out;
    out.reserve(rows.size());
    for (std::size_t i : order) {
        out.push_back(std::move(rows[i]));
    }
    return out;
}

QString cellOf(const Design& design, const PartsRow& row, const QString& key) {
    if (key == column::kQuantity) {
        return QString::number(row.uses.size());
    }
    if (key == column::kReferences) {
        return row.references.join(QStringLiteral(", "));
    }
    QStringList all;
    QHash<QString, int> count;
    QSet<const Component*> seen;
    for (const PartUse& use : row.uses) {
        if (seen.contains(use.component)) {
            continue;
        }
        seen.insert(use.component);
        const QString text = cellOf(design, *use.component, key);
        if (!text.isEmpty() && ++count[text] == 1) {
            all << text;
        }
    }
    if (key == column::kValue && !all.isEmpty()) {
        return *std::ranges::max_element(all, {}, [&](const QString& text) { return count.value(text); });
    }
    return all.join(QStringLiteral(", ")); // the same everywhere, but for what the library calls it
}

int compareCells(const Design& design, const PartsRow& one, const PartsRow& other, const QString& key) {
    if (key == column::kQuantity) {
        return one.uses.size() < other.uses.size() ? -1 : one.uses.size() > other.uses.size();
    }
    if (key == column::kReferences) {
        return compareReferences(one, other);
    }
    if (key == column::kValue) {
        return one.value.compare(other.value);
    }
    const QString a = cellOf(design, one, key), b = cellOf(design, other, key);
    const PartValue x = electrical::valueOf(a), y = electrical::valueOf(b); // "16 V", "100 mW"
    return x.amount && y.amount ? x.compare(y) : compareNames(a, b);
}

QStringList remarksOn(const Design& design, const std::vector<PartsRow>& rows, const QStringList& columns) {
    QStringList out;
    QStringList kinds; // in what rows can differ
    for (const PartsColumn& c : partsColumns(design)) {
        if (c.key != column::kReferences && c.key != column::kQuantity && c.key != column::kPage) {
            kinds << c.key;
        }
    }
    const auto differing = [&](const PartsRow& a, const PartsRow& b) {
        QStringList names;
        for (const QString& key : std::as_const(kinds)) {
            if (key == column::kValue ? a.value.key() != b.value.key() : cellOf(design, a, key) != cellOf(design, b, key)) {
                names << key;
            }
        }
        return names;
    };
    const auto told = [](const QStringList& keys) {
        QStringList names;
        for (const QString& key : keys) {
            names << titleOf(key).toLower();
        }
        return names.join(QStringLiteral(", "));
    };
    constexpr qsizetype most = 6; // more help nobody
    QHash<QString, std::size_t> byNumber, byLook;
    for (std::size_t i = 0; i < rows.size() && out.size() < most; ++i) {
        const PartsRow& row = rows[i];
        if (const QString number = row.first().partNumber.trimmed(); !number.isEmpty()) {
            const auto [it, isNew] = byNumber.tryEmplace(number, i);
            QStringList names = isNew ? QStringList() : differing(rows[*it], row);
            names.removeAll(column::kDoNotFit);
            if (!names.isEmpty()) {
                out << QObject::tr("%1 and %2 have the part number %3, but differ in: %4.")
                           .arg(rows[*it].references.front(), row.references.front(), number, told(names));
                continue;
            }
        }
        QStringList look{row.fitted ? QString() : QStringLiteral("-")};
        for (const QString& key : columns) {
            if (kinds.contains(key)) {
                look << (key == column::kValue ? row.value.key() : cellOf(design, row, key));
            }
        }
        if (const auto [it, isNew] = byLook.tryEmplace(look.join(kApart), i); !isNew) {
            if (const QStringList names = differing(rows[*it], row); !names.isEmpty()) {
                out << QObject::tr("%1 and %2 differ in what no column shows: %3.").arg(rows[*it].references.front(), row.references.front(), told(names));
            }
        }
    }
    return out;
}

// --- alternatives --------------------------------------------------------------------------------------

QList<MakerNumber> alternativesOf(const Design& design, const Component& component) {
    if (component.alternatives) {
        return *component.alternatives;
    }
    const auto part = design.parts.value(component.part);
    QList<MakerNumber> all;
    // The library lists what can stand for the part. In a family the numbers belong to values it cannot tell.
    if (part && part->family == Quantity::None && std::ranges::find(part->numbers, component.partNumber, &MakerNumber::number) != part->numbers.end()) {
        std::ranges::copy_if(part->numbers, std::back_inserter(all), [&](const MakerNumber& n) { return n.number != component.partNumber; });
    }
    return all;
}

QString textOf(const QList<MakerNumber>& numbers) {
    QStringList out;
    for (const MakerNumber& n : numbers) {
        out << (n.maker.isEmpty() ? n.number : n.number.isEmpty() ? QStringLiteral("(%1)").arg(n.maker) : QStringLiteral("%1 (%2)").arg(n.number, n.maker));
    }
    return out.join(QStringLiteral("; "));
}

QList<MakerNumber> makerNumbersFrom(const QString& text) {
    QList<MakerNumber> all;
    for (const QString& piece : QString(text).replace(u'\n', u';').split(u';')) {
        const QString one = piece.trimmed();
        const qsizetype open = one.endsWith(u')') ? one.lastIndexOf(u'(') : -1;
        MakerNumber number{open < 0 ? QString() : one.sliced(open + 1).chopped(1).trimmed(), open < 0 ? one : one.first(open).trimmed()};
        if (!number.number.isEmpty() || !number.maker.isEmpty()) {
            all << number;
        }
    }
    return all;
}

// --- editing -------------------------------------------------------------------------------------------

namespace {

std::optional<bool> yesOrNo(const QString& typed) {
    const QString word = typed.trimmed().toCaseFolded();
    for (const QString& no : {QString(), QStringLiteral("0"), QStringLiteral("no"), QStringLiteral("n"), QStringLiteral("false"), QStringLiteral("fit"),
                              QStringLiteral("fitted"), QObject::tr("No").toCaseFolded()}) {
        if (word == no) {
            return false;
        }
    }
    for (const QString& yes : {QStringLiteral("1"), QStringLiteral("yes"), QStringLiteral("y"), QStringLiteral("x"), QStringLiteral("true"),
                               QStringLiteral("dnf"), QStringLiteral("dnp"), QStringLiteral("do not fit"), QStringLiteral("not fitted"), QStringLiteral("locked"),
                               QObject::tr("Yes").toCaseFolded(), QObject::tr("Do not fit").toCaseFolded(), QObject::tr("Locked").toCaseFolded()}) {
        if (word == yes) {
            return true;
        }
    }
    return std::nullopt;
}

// Which footprints a part can have: those its component names, or else any the design has.
QString footprintProblem(const Design& design, const Component& c, const QString& name) {
    if (name.isEmpty() || name == c.footprint) {
        return {};
    }
    QStringList names;
    if (const auto part = design.parts.value(c.part)) {
        for (const FootprintChoice& choice : part->footprints) {
            names << choice.footprint;
        }
    } else {
        names = design.footprints.keys();
    }
    return names.contains(name)  ? QString()
           : names.isEmpty()     ? QObject::tr("The design has no footprint for %1 yet.").arg(c.reference)
                                 : QObject::tr("%1 can have these footprints: %2.").arg(c.reference, names.join(QStringLiteral(", ")));
}

// A part of a block has a reference for each use of the block: "R5, R12".
QString setReference(Design& design, Component& c, const QString& typed) {
    std::vector<Path> paths;
    for (const PartUse& use : usesOf(design.circuit)) {
        if (use.component->id == c.id) {
            paths.push_back(use.path);
        }
    }
    QStringList names;
    for (const QString& name : typed.split(u',')) {
        if (!name.trimmed().isEmpty()) {
            names << name.trimmed();
        }
    }
    if (names.isEmpty()) {
        return QObject::tr("A part needs a reference.");
    }
    if (names.size() != static_cast<qsizetype>(std::max<std::size_t>(1, paths.size()))) {
        return paths.size() < 2 ? QObject::tr("One part has one reference.")
                                : QObject::tr("Its block is used %1 times: type as many references, such as R5, R12.").arg(paths.size());
    }
    c.references.clear();
    for (std::size_t i = 0; i < paths.size(); ++i) {
        if (!paths[i].isEmpty()) {
            c.references.append({paths[i], names.at(static_cast<qsizetype>(i))});
        }
    }
    c.reference = names.front();
    c.fresh = false;
    return {};
}

} // namespace

QString setCell(Design& design, const QList<QUuid>& components, const QString& key, const QString& typed) {
    const QString text = typed.trimmed();
    std::vector<Component> changed;
    for (const QUuid& id : components) {
        const Component* found = component(design.circuit, id);
        if (!found) {
            return QObject::tr("The component has been deleted.");
        }
        Component c = *found;
        if (key == column::kValue) {
            c.value = text;
        } else if (key == column::kPartNumber) {
            c.partNumber = text;
        } else if (key == column::kAlternatives) {
            c.alternatives.reset();
            if (const QList<MakerNumber> numbers = makerNumbersFrom(text); numbers != alternativesOf(design, c)) { // else as the library has them
                c.alternatives = numbers;
            }
        } else if (key == column::kFootprint) {
            if (const QString problem = footprintProblem(design, c, text); !problem.isEmpty()) {
                return problem;
            }
            c.footprint = text;
        } else if (key == column::kDoNotFit || key == column::kLocked) {
            const auto on = yesOrNo(text);
            if (!on) {
                return QObject::tr("Type yes or no.");
            }
            (key == column::kLocked ? c.locked : c.doNotFit) = *on;
        } else if (key == column::kReferences) {
            if (components.size() > 1) {
                return QObject::tr("Each part has a reference of its own. Turn off \"Group the same parts\" to change it.");
            }
            if (const QString problem = setReference(design, c, text); !problem.isEmpty()) {
                return problem;
            }
        } else if (key == column::kQuantity || key == column::kDescription || key == column::kComponent || key == column::kPage || key.isEmpty()) {
            return QObject::tr("The %1 follows from the circuit.").arg(titleOf(key).toLower());
        } else {
            const QString name = key == column::kMaker ? kMakerField : key;
            const qsizetype at = fieldAt(c, name);
            if (at >= 0) {
                c.fields[at].value = text;
            } else if (!text.isEmpty()) {
                c.fields.append({name, text});
            }
        }
        if (c != *found) {
            changed.push_back(std::move(c));
        }
    }
    for (Component& c : changed) {
        const auto& all = std::as_const(design.circuit).components;
        design.circuit.components[std::ranges::find(all, c.id, &Component::id) - all.begin()] = std::move(c);
    }
    return {};
}

// --- files ---------------------------------------------------------------------------------------------

QByteArray partsCsv(const Design& design, const PartsSetup& setup) {
    const std::vector<PartsRow> rows = partsOf(design, setup.notFitted);
    QStringList columns = setup.columns;
    if (!columns.contains(column::kDoNotFit) && std::ranges::any_of(rows, [](const PartsRow& r) { return !r.fitted; })) {
        columns << column::kDoNotFit; // or somebody buys them
    }
    QStringList head;
    for (const QString& key : std::as_const(columns)) {
        head << doc::csv::inert(titleOf(key));
    }
    // With a byte order mark, spreadsheets read the text as UTF-8.
    QByteArray out = QByteArray("\xEF\xBB\xBF") + doc::csv::line(head).toUtf8() + "\r\n";
    for (const PartsRow& row : rows) {
        QStringList cells;
        for (const QString& key : std::as_const(columns)) {
            cells << doc::csv::inert(cellOf(design, row, key));
        }
        out += doc::csv::line(cells).toUtf8() + "\r\n";
    }
    return out;
}

using namespace electrical::files;

json toJson(const PartsSetup& setup) {
    json columns = json::array();
    for (const QString& key : setup.columns) {
        columns.push_back(text(key));
    }
    return {{"columns", std::move(columns)}, {"notFitted", setup.notFitted}};
}

PartsSetup partsSetupFrom(const json& j) {
    PartsSetup setup;
    if (j.contains("columns")) {
        setup.columns = strings(j, "columns");
        setup.columns.removeAll(QString());
        setup.columns.removeDuplicates();
    }
    setup.notFitted = value(j, "notFitted", true);
    return setup;
}

} // namespace bl::board
