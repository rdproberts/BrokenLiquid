#include "board/Component.h"

#include "core/NameOrder.h"
#include "electrical/Json.h"

#include "board/PackageForm.h"

#include <QObject>
#include <QSet>

#include <algorithm>

namespace bl::board {

using namespace electrical::files;

QString FootprintChoice::pinOf(const QString& pad) const {
    if (pad.isEmpty() || alone.contains(pad)) {
        return {};
    }
    bool elsewhere = false; // the pin of this number has other pads
    for (const PinPads& p : pins) {
        if (p.pads.contains(pad)) {
            return p.pin;
        }
        elsewhere = elsewhere || p.pin == pad;
    }
    return elsewhere ? QString() : pad;
}

QStringList FootprintChoice::padsOf(const QString& pin) const {
    const auto it = std::ranges::find(pins, pin, &PinPads::pin);
    if (it != pins.end()) {
        return it->pads;
    }
    return pinOf(pin) == pin ? QStringList{pin} : QStringList();
}

const FootprintChoice* LibraryPart::choice(const QString& footprint) const {
    const auto it = std::ranges::find(footprints, footprint, &FootprintChoice::footprint);
    return it == footprints.end() ? nullptr : &*it;
}

// --- files ---------------------------------------------------------------------------------------------

namespace {
json list(const QStringList& words) {
    json out = json::array();
    for (const QString& word : words) {
        out.push_back(text(word));
    }
    return out;
}
} // namespace

json toJson(const LibraryPart& part) {
    json j{{"schema", kPartSchema}, {"name", text(part.name)}};
    const auto put = [&](const char* key, const QString& s) {
        if (!s.isEmpty()) {
            j[key] = text(s);
        }
    };
    put("description", part.description);
    put("value", part.value);
    if (part.family != Quantity::None) {
        j["family"] = electrical::keyOf(part.family);
    }
    put("symbol", part.symbol);
    for (const FootprintChoice& c : part.footprints) {
        json& o = j["footprints"].emplace_back(json{{"name", text(c.footprint)}});
        if (c.package) {
            o["package"] = toJson(*c.package);
        }
        if (!c.model.isEmpty()) {
            o["model"] = text(c.model);
        }
        for (const PinPads& p : c.pins) {
            o["pins"].push_back({{"pin", text(p.pin)}, {"pads", list(p.pads)}});
        }
        if (!c.alone.isEmpty()) {
            o["alone"] = list(c.alone);
        }
    }
    for (const MakerNumber& n : part.numbers) {
        j["numbers"].push_back({{"maker", text(n.maker)}, {"number", text(n.number)}});
    }
    for (const Field& f : part.fields) {
        j["fields"].push_back({{"name", text(f.name)}, {"value", text(f.value)}});
    }
    if (!part.words.isEmpty()) {
        j["words"] = list(part.words);
    }
    put("dataSheet", part.dataSheet);
    put("built", part.built);
    put("partFile", part.partFile);
    if (!part.electrical.kind.isEmpty()) j["electrical"] = doc::electricalJson({part.electrical});
    if (!part.library.isNull()) {
        j["library"] = text(part.library);
    }
    put("original", part.original);
    return j;
}

LibraryPart partFrom(const json& j) {
    if (const int schema = value(j, "schema", 0); schema != kPartSchema) {
        refuse(schema > kPartSchema ? "it was made by a newer BrokenLiquid" : "it is no component: its \"schema\" cannot be read");
    }
    LibraryPart part;
    part.name = string(j, "name").trimmed();
    if (part.name.isEmpty()) {
        refuse("it has no \"name\"");
    }
    part.description = string(j, "description");
    part.value = string(j, "value");
    const auto family = electrical::quantityFrom(value<std::string>(j, "family", {}));
    if (!family) {
        refuse("\"" + value<std::string>(j, "family", {}) + "\" is no kind of value");
    }
    part.family = *family;
    part.symbol = string(j, "symbol");
    each(j, "footprints", [&](const json& o) {
        FootprintChoice c;
        c.footprint = string(o, "name");
        if (c.footprint.isEmpty() || part.choice(c.footprint)) {
            refuse(c.footprint.isEmpty() ? "a footprint has no \"name\"" : "the footprint " + text(c.footprint) + " is named twice");
        }
        if (o.contains("package")) {
            c.package = packageFrom(o.at("package"));
        }
        c.model = string(o, "model");
        QSet<QString> pins, pads;
        each(o, "pins", [&](const json& p) {
            const PinPads one{string(p, "pin"), strings(p, "pads")};
            if (one.pin.isEmpty() || pins.contains(one.pin)) {
                refuse(one.pin.isEmpty() ? "an entry of \"pins\" has no \"pin\"" : "the pin " + text(one.pin) + " is in the table twice");
            }
            pins.insert(one.pin);
            for (const QString& pad : one.pads) {
                if (pads.contains(pad)) {
                    refuse("the pad " + text(pad) + " belongs to two pins");
                }
                pads.insert(pad);
            }
            c.pins.append(one);
        });
        c.alone = strings(o, "alone");
        part.footprints.append(std::move(c));
    });
    each(j, "numbers", [&](const json& n) { part.numbers.append({string(n, "maker"), string(n, "number")}); });
    each(j, "fields", [&](const json& f) { part.fields.append({string(f, "name"), string(f, "value")}); });
    part.words = strings(j, "words");
    part.dataSheet = string(j, "dataSheet");
    part.built = string(j, "built");
    part.partFile = string(j, "partFile");
    if (j.contains("electrical")) part.electrical = doc::electricalFrom(j.at("electrical")).spec;
    if (j.contains("library")) {
        part.library = id(j, "library");
    }
    part.original = string(j, "original");
    return part;
}

QByteArray fileOf(const LibraryPart& part) {
    return QByteArray::fromStdString(inLines(toJson(part), {"schema", "name", "description", "family", "value", "symbol", "footprints"}));
}

// --- what is wrong -------------------------------------------------------------------------------------

namespace {
QString named(QStringList names) { // "3, 4, 7 and 12 more"
    names.removeDuplicates();
    std::ranges::sort(names, [](const QString& a, const QString& b) { return compareNames(a, b) < 0; });
    constexpr qsizetype most = 8;
    if (names.size() <= most + 1) {
        return names.join(QStringLiteral(", "));
    }
    return QObject::tr("%1 and %2 more").arg(names.first(most).join(QStringLiteral(", "))).arg(names.size() - most);
}
} // namespace

QStringList faultsOf(const WholePart& whole) {
    QStringList out;
    const LibraryPart& part = whole.part;
    QStringList pins;
    // A wire or terminal can be stocked without a circuit representation.
    if (!part.electrical.kind.isEmpty() && part.symbol.isEmpty() && part.footprints.empty()) return out;
    if (part.symbol.isEmpty()) {
        out << QObject::tr("It has no symbol.");
    } else if (!whole.symbol) {
        out << QObject::tr("Its symbol %1 is not there.").arg(part.symbol);
    } else {
        if (whole.symbol->supply) {
            out << QObject::tr("Its symbol %1 is that of a supply, not of a component.").arg(part.symbol);
        }
        for (const electrical::SymbolUnit& unit : whole.symbol->units) {
            for (const Pin& pin : unit.pins) {
                if (!pin.number.isEmpty()) {
                    pins << pin.number;
                }
            }
        }
    }
    if (part.footprints.isEmpty()) {
        out << QObject::tr("It has no footprint: it can be drawn, but not put on a board.");
    }
    for (const FootprintChoice& c : part.footprints) {
        const auto footprint = whole.footprints.value(c.footprint);
        if (!footprint) {
            out << QObject::tr("Its footprint %1 is not there.").arg(c.footprint);
            continue;
        }
        QStringList pads;
        for (const Pad& pad : footprint->pads) {
            if (!pad.number.isEmpty()) {
                pads << pad.number;
            }
        }
        const auto say = [&](const QStringList& found, const QString& sentence) {
            if (!found.isEmpty()) {
                out << sentence.arg(c.footprint, named(found));
            }
        };
        if (whole.symbol) {
            QStringList withoutPad, withoutPin, unknownPins, unknownPads;
            for (const QString& pin : std::as_const(pins)) {
                const QStringList own = c.padsOf(pin);
                const bool onPurpose = own.isEmpty() && std::ranges::find(c.pins, pin, &PinPads::pin) != c.pins.end();
                if (!onPurpose && std::ranges::none_of(own, [&](const QString& pad) { return pads.contains(pad); })) {
                    withoutPad << pin;
                }
            }
            for (const QString& pad : std::as_const(pads)) {
                if (!c.alone.contains(pad) && !pins.contains(c.pinOf(pad))) {
                    withoutPin << pad;
                }
            }
            for (const PinPads& p : c.pins) {
                if (!pins.contains(p.pin)) {
                    unknownPins << p.pin;
                }
                std::ranges::copy_if(p.pads, std::back_inserter(unknownPads), [&](const QString& pad) { return !pads.contains(pad); });
            }
            std::ranges::copy_if(c.alone, std::back_inserter(unknownPads), [&](const QString& pad) { return !pads.contains(pad); });
            say(withoutPad, QObject::tr("On %1 these pins have no pad: %2."));
            say(withoutPin, QObject::tr("On %1 these pads belong to no pin: %2."));
            say(unknownPins, QObject::tr("The table for %1 names pins the symbol does not have: %2."));
            say(unknownPads, QObject::tr("The table for %1 names pads the footprint does not have: %2."));
        }
        if (c.package) {
            try {
                formOf(*c.package);
            } catch (const std::exception& e) {
                out << QObject::tr("The 3D body of %1 cannot be made: %2").arg(c.footprint, QString::fromUtf8(e.what()));
            }
        } else if (c.model.isEmpty()) {
            out << QObject::tr("%1 has no 3D body.").arg(c.footprint);
        } else if (!whole.models.contains(c.model)) {
            out << QObject::tr("The 3D body of %1 is not there: %2.").arg(c.footprint, c.model);
        }
    }
    return out;
}

// --- copies in a design --------------------------------------------------------------------------------

namespace {
// The name itself where nothing has it, or what has it is the same; otherwise "Name (2)" and so on.
template <class Same> // 0: nothing has this name, 1: the same, -1: something else
QString nameFor(const QString& wanted, const Same& same, bool file = false) {
    for (int i = 1;; ++i) {
        QString name = wanted;
        if (i > 1) {
            // A body's file extension tells the reader which format to open.
            const auto dot = file ? wanted.lastIndexOf(u'.') : -1;
            name.insert(dot > 0 ? dot : name.size(), QStringLiteral(" (%1)").arg(i));
        }
        if (same(name) >= 0) {
            return name;
        }
    }
}
} // namespace

QString keepOwn(Design& design, electrical::Symbol symbol) {
    const QString name = nameFor(QString(symbol.name), [&](const QString& name) {
        const electrical::Symbol* there = design.symbols->find(name);
        symbol.name = name;
        return !there ? 0 : electrical::fileOf(*there) == electrical::fileOf(symbol) ? 1 : -1;
    });
    if (!design.symbols->find(name)) {
        design.keep(std::move(symbol));
    }
    return name;
}

QString keepOwn(Design& design, Footprint footprint) {
    const QString name = nameFor(QString(footprint.name), [&](const QString& name) {
        const auto there = design.footprints.value(name);
        footprint.name = name;
        return !there ? 0 : *there == footprint ? 1 : -1;
    });
    if (!design.footprints.contains(name)) {
        design.keep(std::move(footprint));
    }
    return name;
}

QString keep(Design& design, const WholePart& whole) {
    LibraryPart part = whole.part;
    if (whole.symbol) {
        part.symbol = keepOwn(design, *whole.symbol);
    }
    for (FootprintChoice& c : part.footprints) {
        if (const auto found = whole.footprints.value(c.footprint)) {
            c.footprint = keepOwn(design, *found);
        }
        if (const auto model = whole.models.constFind(c.model); model != whole.models.cend()) {
            c.model = nameFor(c.model, [&](const QString& name) {
                const auto there = design.models.constFind(name);
                return there == design.models.cend() ? 0 : *there == *model ? 1 : -1;
            }, true);
            design.models.insert(c.model, *model);
        }
    }
    const QString name = nameFor(part.name, [&](const QString& name) {
        const auto there = design.parts.value(name);
        if (!there) {
            return 0;
        }
        LibraryPart other = *there;
        other.name = part.name, other.library = part.library, other.original = part.original;
        return other == part ? 1 : -1;
    });
    if (!design.parts.contains(name)) {
        part.name = name;
        design.parts.insert(name, std::make_shared<const LibraryPart>(std::move(part)));
    }
    return name;
}

Component take(Design& design, const WholePart& whole, const QString& value, const QString& footprint) {
    const LibraryPart& own = whole.part;
    const QString name = keep(design, whole);
    const LibraryPart& part = *design.parts[name];
    Component c;
    c.id = QUuid::createUuid();
    c.part = name;
    c.reference = nextReference(design.circuit, whole.symbol && !whole.symbol->prefix.isEmpty() ? whole.symbol->prefix : QStringLiteral("U"));
    c.fresh = true;
    c.value = value.isEmpty() ? own.value : value;
    c.symbol = part.symbol;
    c.fields = own.fields;
    // Which of a family it is, and so its number, follows from the value.
    if (!own.numbers.isEmpty() && own.family == Quantity::None) {
        c.partNumber = own.numbers.front().number;
        if (!own.numbers.front().maker.isEmpty()) {
            c.fields.append({QObject::tr("Maker"), own.numbers.front().maker});
        }
    }
    if (!part.footprints.isEmpty()) {
        const auto wanted = std::ranges::find(own.footprints, footprint, &FootprintChoice::footprint);
        c.footprint = part.footprints[wanted == own.footprints.end() ? 0 : wanted - own.footprints.begin()].footprint;
    }
    design.circuit.components.append(c);
    return c;
}

WholePart wholePart(const Design& design, const LibraryPart& part) {
    WholePart whole{.part = part};
    if (const electrical::Symbol* symbol = design.symbols->find(part.symbol)) {
        whole.symbol = std::make_shared<const electrical::Symbol>(*symbol);
    }
    for (const FootprintChoice& c : part.footprints) {
        if (const auto footprint = design.footprints.value(c.footprint)) {
            whole.footprints.insert(c.footprint, footprint);
        }
        if (const auto model = design.models.constFind(c.model); model != design.models.cend()) {
            whole.models.insert(c.model, *model);
        }
    }
    return whole;
}

} // namespace bl::board
