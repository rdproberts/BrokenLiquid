#include "board/LibraryReview.h"
#include "core/NameOrder.h"

#include <QRegularExpression>
#include <QSet>
#include <algorithm>
#include <map>
#include <nlohmann/json.hpp>

namespace bl::board {
namespace {

using nlohmann::json;

struct ByName {
    bool operator()(const QString& a, const QString& b) const { return compareNames(a, b) < 0; }
};
using Texts = std::map<QString, QString, ByName>; // what is to say of each pad, pin or field

QString number(double value) {
    return QString::number(value, 'g', 6);
}

// A value of a file in words: "yes", "3.81, 3.98", "smd, chip".
QString text(const json& value) {
    if (value.is_null())
        return {};
    if (value.is_string())
        return QString::fromStdString(value.get<std::string>());
    if (value.is_boolean())
        return value.get<bool>() ? QObject::tr("yes") : QObject::tr("no");
    if (value.is_number())
        return number(value.get<double>());
    QStringList out;
    for (const auto& one : value)
        out << text(one);
    return out.join(value.is_object() ? QStringLiteral(" ") : QStringLiteral(", "));
}

// "pinOne" is "Pin one".
QString label(const std::string& key) {
    QString out;
    for (const char c : key) {
        if (c >= 'A' && c <= 'Z')
            out += u' ';
        out += out.isEmpty() ? QChar(c).toUpper() : QChar(c).toLower();
    }
    return out;
}

QString place(const json& at) {
    return QStringLiteral("(%1)").arg(text(at));
}

QString words(const electrical::Pin& pin, const json& j) {
    QStringList out;
    if (!pin.name.isEmpty())
        out << pin.name;
    out << text(j.at("kind")) << QObject::tr("%1 at %2").arg(text(j.at("side")), place(j.at("at")))
        << QObject::tr("length %1").arg(text(j.at("length")));
    if (j.contains("shape"))
        out << text(j.at("shape"));
    return out.join(QStringLiteral(", "));
}

QString words(const json& pad) {
    QString size;
    if (pad.contains("size"))
        size = pad.at("size").is_array()
                   ? QStringLiteral("%1 × %2").arg(text(pad.at("size").at(0)), text(pad.at("size").at(1)))
                   : text(pad.at("size"));
    QStringList out{QObject::tr("%1 %2 mm at %3").arg(text(pad.at("shape")), size, place(pad.at("at")))};
    for (const auto& [key, value] : pad.items()) {
        if (key != "shape" && key != "size" && key != "at" && key != "number" && key != "outline")
            out << label(key).toLower() + u' ' + text(value);
    }
    return out.join(QStringLiteral(", ")).simplified();
}

class Comparison {
public:
    explicit Comparison(QList<PartDifference>& out) : m_out(out) {}

    int was = -1, is = -1; // the footprint this is about
    QString about;         // in front of each item

    // Of two things that are not the same. Where the words do not show it, they say so.
    void add(const QString& area, const QString& item, const QString& before, const QString& after) {
        const auto now = before == after ? QObject::tr("%1, drawn differently").arg(after) : after;
        m_out.append(PartDifference{area, about + item, before, now, was, is});
    }
    void each(const QString& area, const QString& form, const Texts& before, const Texts& after) {
        Texts all = before;
        all.insert(after.begin(), after.end());
        for (const auto& [name, ignored] : all) {
            const auto a = before.find(name), b = after.find(name);
            const auto x = a == before.end() ? QObject::tr("None") : a->second;
            const auto y = b == after.end() ? QObject::tr("None") : b->second;
            if (x != y)
                add(area, form.arg(name), x, y);
        }
    }
    // Key by key, except for those that are compared another way.
    void keys(const QString& area, const json& before, const json& after, const QSet<QString>& other) {
        json all = before.is_object() ? before : json::object();
        if (after.is_object())
            all.update(after);
        static const QSet<QString> drawings{"iec", "ansi", "prints", "fields"};
        for (const auto& [key, ignored] : all.items()) {
            if (other.contains(QString::fromStdString(key)))
                continue;
            const auto a = before.value(key, json()), b = after.value(key, json());
            if (a == b)
                continue;
            if (drawings.contains(QString::fromStdString(key))) {
                const auto count = [](const json& list) { return QObject::tr("%1 elements").arg(list.size()); };
                add(area, label(key), count(a), count(b));
            } else {
                const auto x = text(a), y = text(b);
                add(area, label(key), x.isEmpty() ? QObject::tr("None") : x, y.isEmpty() ? QObject::tr("None") : y);
            }
        }
    }
    qsizetype size() const { return m_out.size(); }

private:
    QList<PartDifference>& m_out;
};

void compareFields(Comparison& c, const LibraryPart& before, const LibraryPart& after) {
    c.keys("fields", toJson(before), toJson(after),
          {"schema", "name", "library", "original", "symbol", "footprints", "fields", "numbers"});
    const auto fields = [](const LibraryPart& part) {
        Texts out;
        for (const auto& field : part.fields)
            out[field.name] = field.value;
        return out;
    };
    c.each("fields", QStringLiteral("%1"), fields(before), fields(after));
    const auto numbers = [](const LibraryPart& part) {
        QStringList out;
        for (const auto& n : part.numbers)
            out << (n.maker + u' ' + n.number).trimmed();
        return out.isEmpty() ? QObject::tr("None") : out.join(QStringLiteral(", "));
    };
    if (before.numbers != after.numbers)
        c.add("fields", QObject::tr("Part numbers"), numbers(before), numbers(after));
}

void compareSymbols(Comparison& c, const WholePart& before, const WholePart& after) {
    const auto a = plainName(before.part.symbol), b = plainName(after.part.symbol);
    if (a != b)
        c.add("symbol", QObject::tr("Symbol"), a.isEmpty() ? QObject::tr("None") : a,
              b.isEmpty() ? QObject::tr("None") : b);
    if (!before.symbol || !after.symbol)
        return;
    const auto x = electrical::toJson(*before.symbol), y = electrical::toJson(*after.symbol);
    c.keys("symbol", x, y, {"schema", "name", "units"});
    const auto& old = before.symbol->units;
    const auto& now = after.symbol->units;
    if (old.size() != now.size())
        c.add("symbol", QObject::tr("Units"), number(old.size()), number(now.size()));
    for (int i = 0; i < std::max(old.size(), now.size()); ++i) {
        const auto pins = [i](const QList<electrical::SymbolUnit>& units, const json& j) {
            Texts out;
            if (i < units.size())
                for (int p = 0; p < units[i].pins.size(); ++p) {
                    const auto& pin = units[i].pins[p];
                    auto& said = out[pin.number.isEmpty() ? pin.name : pin.number];
                    said += (said.isEmpty() ? QString() : QStringLiteral("; ")) + words(pin, j.at("units")[i].at("pins")[p]);
                }
            return out;
        };
        c.about = std::max(old.size(), now.size()) > 1
                      ? QObject::tr("Unit %1: ").arg(electrical::unitLetters(i))
                      : QString();
        c.each("symbol", QObject::tr("Pin %1"), pins(old, x), pins(now, y));
        if (i < old.size() && i < now.size())
            c.keys("symbol", x.at("units")[i], y.at("units")[i], {"pins"});
    }
    c.about.clear();
}

void compareFootprints(Comparison& c, const Footprint& before, const Footprint& after) {
    const auto x = toJson(before), y = toJson(after);
    const auto pads = [](const json& j) {
        Texts out;
        for (const auto& pad : j.at("pads")) {
            auto& said = out[pad.contains("number") ? text(pad.at("number")) : QObject::tr("without a number")];
            said += (said.isEmpty() ? QString() : QStringLiteral("; ")) + words(pad);
        }
        return out;
    };
    const auto start = c.size();
    c.each("footprint", QObject::tr("Pad %1"), pads(x), pads(y));
    if (c.size() == start && x.at("pads") != y.at("pads"))
        c.add("footprint", QObject::tr("Pads"), number(before.pads.size()), number(after.pads.size()));
    c.keys("footprint", x, y, {"schema", "name", "pads", "body", "courtyard", "pinOne"});
    const auto none = QObject::tr("None");
    if (before.courtyard != after.courtyard) {
        const auto size = [&](const QList<Point>& corners) {
            planar::Bounds box;
            for (const auto at : corners)
                box.add(at);
            return box.empty() ? none
                               : QStringLiteral("%1 × %2 mm").arg(number(planar::toMm(box.high.x - box.low.x)),
                                                                 number(planar::toMm(box.high.y - box.low.y)));
        };
        c.add("footprint", QObject::tr("Courtyard"), size(before.courtyard), size(after.courtyard));
    }
    if (before.pinOne != after.pinOne) {
        const auto mark = [&](const json& j) { return j.contains("pinOne") ? place(j.at("pinOne")) : none; };
        c.add("footprint", QObject::tr("Mark of pin 1"), mark(x), mark(y));
    }
    const auto pose = [](const json& j) { // its height is told with its dimensions
        auto body = j.value("body", json::object());
        body.erase("name");
        body.erase("height");
        return body;
    };
    c.keys("body", pose(x), pose(y), {});
}

void compareBodies(Comparison& c, const WholePart& before, const FootprintChoice& old, const WholePart& after,
                   const FootprintChoice& now) {
    const auto x = before.models.value(old.model), y = after.models.value(now.model);
    if (plainName(old.model, true) != plainName(now.model, true) || x != y) {
        const auto file = [](const QString& name, const QByteArray& content) {
            return name.isEmpty() ? QObject::tr("None")
                                  : QObject::tr("%1, %2 bytes").arg(plainName(name, true)).arg(content.size());
        };
        c.add("body", QObject::tr("File"), file(old.model, x), file(now.model, y));
    }
    if (old.package == now.package)
        return;
    const auto kind = [](const std::optional<Package>& p) {
        return !p ? QObject::tr("None") : p->name.isEmpty() ? text(toJson(*p).at("kind")) : p->name;
    };
    if (!old.package || !now.package || old.package->kind != now.package->kind) {
        c.add("body", QObject::tr("Dimensions"), kind(old.package), kind(now.package));
        return;
    }
    const auto range = [](const Range& r) {
        return !r.given() ? QObject::tr("None")
               : r.least == r.most
                   ? QObject::tr("%1 mm").arg(number(r.least))
                   : QObject::tr("%1 to %2 mm").arg(number(r.least), number(r.most));
    };
    const auto start = c.size();
    for (const auto& field : fieldsOf(now.package->kind)) {
        const Range &a = (*old.package).*field.range, &b = (*now.package).*field.range;
        if (!(a == b))
            c.add("body", field.name, range(a), range(b));
    }
    const auto ranges = [](const Package& p) { // those a file has under names of their own
        Package only = p;
        for (const auto& field : fieldsOf(p.kind))
            only.*field.range = Range{};
        return toJson(only);
    };
    c.keys("body", ranges(*old.package), ranges(*now.package), {});
    if (c.size() == start)
        c.add("body", QObject::tr("Dimensions"), kind(old.package), kind(now.package));
}

void comparePins(Comparison& c, const FootprintChoice& before, const FootprintChoice& after) {
    const auto pads = [](const QStringList& list) {
        return list.isEmpty() ? QObject::tr("No pad") : QObject::tr("Pad %1").arg(list.join(QStringLiteral(", ")));
    };
    Texts old, now;
    for (const auto* choice : {&before, &after}) {
        for (const auto& row : choice->pins) {
            old[row.pin] = pads(before.padsOf(row.pin));
            now[row.pin] = pads(after.padsOf(row.pin));
        }
    }
    c.each("pins", QObject::tr("Pin %1"), old, now);
    if (before.alone != after.alone)
        c.add("pins", QObject::tr("Without a pin"), pads(before.alone), pads(after.alone));
}

} // namespace

QString plainName(const QString& name, bool file) {
    static const QRegularExpression counted(QStringLiteral("^(.+) \\(\\d+\\)$"));
    const auto dot = file ? name.lastIndexOf(u'.') : -1;
    const auto stem = dot > 0 ? name.first(dot) : name;
    const auto match = counted.match(stem);
    return match.hasMatch() ? match.captured(1) + (dot > 0 ? name.sliced(dot) : QString()) : name;
}

int followingFootprint(const LibraryPart& before, int index, const LibraryPart& after) {
    const auto& old = before.footprints;
    const auto& now = after.footprints;
    if (index < 0 || index >= old.size())
        return -1;
    // Two that are told apart by their count alone are in the same order.
    const auto name = plainName(old[index].footprint);
    int nth = 0;
    for (int i = 0; i < index; ++i)
        nth += plainName(old[i].footprint) == name;
    for (int i = 0; i < now.size(); ++i)
        if (plainName(now[i].footprint) == name && nth-- == 0)
            return i;
    // Another name in the same place, when neither list has the other's.
    const auto has = [](const QList<FootprintChoice>& list, const QString& wanted) {
        return std::ranges::any_of(list, [&](const auto& c) { return plainName(c.footprint) == wanted; });
    };
    return old.size() == now.size() && !has(now, name) && !has(old, plainName(now[index].footprint)) ? index : -1;
}

QList<PartDifference> differencesBetween(const WholePart& before, const WholePart& after) {
    QList<PartDifference> out;
    Comparison c(out);
    compareFields(c, before.part, after.part);
    compareSymbols(c, before, after);
    const auto& old = before.part.footprints;
    const auto& now = after.part.footprints;
    const auto none = QObject::tr("None");
    QSet<int> met;
    for (int i = 0; i < old.size(); ++i) {
        const int j = followingFootprint(before.part, i, after.part);
        const auto name = plainName(old[i].footprint);
        c.was = i, c.is = j;
        if (j < 0) {
            c.add("footprint", QObject::tr("Footprint"), name, none);
            continue;
        }
        met.insert(j);
        if (const auto other = plainName(now[j].footprint); other != name)
            c.add("footprint", QObject::tr("Footprint"), name, other);
        c.about = std::max(old.size(), now.size()) > 1 ? name + QStringLiteral(": ") : QString();
        const auto a = before.footprints.value(old[i].footprint), b = after.footprints.value(now[j].footprint);
        if (a && b)
            compareFootprints(c, *a, *b);
        else if (a || b)
            c.add("footprint", QObject::tr("Drawing"), a ? name : none, b ? name : none);
        compareBodies(c, before, old[i], after, now[j]);
        comparePins(c, old[i], now[j]);
        c.about.clear();
    }
    for (int j = 0; j < now.size(); ++j) {
        if (!met.contains(j)) {
            c.was = -1, c.is = j;
            c.add("footprint", QObject::tr("Footprint"), none, plainName(now[j].footprint));
        }
    }
    if (!old.empty() && !now.empty() && followingFootprint(before.part, 0, after.part) > 0) {
        c.was = c.is = 0;
        c.add("footprint", QObject::tr("Usual footprint"), plainName(old[0].footprint), plainName(now[0].footprint));
    }
    return out;
}

WholePart withPlainNames(const WholePart& whole) {
    WholePart out{.part = whole.part};
    out.part.symbol = plainName(whole.part.symbol);
    if (whole.symbol) {
        auto symbol = *whole.symbol;
        symbol.name = out.part.symbol;
        out.symbol = std::make_shared<const electrical::Symbol>(std::move(symbol));
    }
    // Two of its own that differ in nothing else keep their names.
    const auto named = [](const QStringList& names, bool file) {
        QMap<QString, QString> plain;
        for (const auto& name : names)
            plain[name] = plainName(name, file);
        const auto all = plain.values();
        for (auto it = plain.begin(); it != plain.end(); ++it)
            if (all.count(it.value()) > 1)
                it.value() = it.key();
        return plain;
    };
    QStringList footprints, models;
    for (const auto& choice : whole.part.footprints) {
        footprints << choice.footprint;
        models << choice.model;
    }
    const auto drawn = named(footprints, false), files = named(models, true);
    for (auto& choice : out.part.footprints) {
        if (const auto found = whole.footprints.value(choice.footprint)) {
            auto footprint = *found;
            footprint.name = drawn[choice.footprint];
            out.footprints[drawn[choice.footprint]] = std::make_shared<const Footprint>(std::move(footprint));
        }
        if (const auto model = whole.models.constFind(choice.model); model != whole.models.cend())
            out.models[files[choice.model]] = *model;
        choice.footprint = drawn[choice.footprint];
        choice.model = files[choice.model];
    }
    return out;
}

} // namespace bl::board
