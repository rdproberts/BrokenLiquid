#include "electrical/HarnessText.h"
#include "electrical/Yaml.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QObject>
#include <QRegularExpression>
#include <QSet>
#include <algorithm>

namespace bl::electrical::exchange {
namespace {
// Public harness YAML syntax, sections Connectors, Cables and Connection sets.
using namespace table;
using Object = QJsonObject;
using Array = QJsonArray;
using Value = QJsonValue;
[[noreturn]] void bad(const QString& name) {
    reject(QObject::tr("Check the harness entry for %1.").arg(name));
}
QStringList strings(Value value, bool ranges = false) {
    QStringList list;
    if (value.isUndefined() || value.isNull())
        return list;
    for (auto v : value.isArray() ? value.toArray() : Array{value}) {
        if (!v.isString())
            bad("list");
        auto s = v.toString();
        static const QRegularExpression span("^(\\d{1,5})-(\\d{1,5})$");
        auto m = span.match(s);
        if (ranges && m.hasMatch()) {
            int a = m.captured(1).toInt(), b = m.captured(2).toInt();
            for (;; a += b > a ? 1 : -1) {
                if (list.size() >= 50000)
                    bad(s);
                list << QString::number(a);
                if (a == b)
                    break;
            }
        } else
            list << s;
    }
    return list;
}
int count(const Object& entry, const QString& key, int fallback) {
    int n = entry.contains(key) ? entry[key].toString().toInt() : fallback;
    if (n < 1 || n > 50000)
        bad(key);
    return n;
}
struct Item {
    QString tag;
    bool cable = false;
    QStringList numbers, labels, colours;
    QList<int> rows;
    int index(const QString& name) const {
        auto i = numbers.indexOf(name);
        if (i < 0) {
            const auto& names = labels.contains(name) ? labels : colours;
            if (name.isEmpty() || names.count(name) != 1)
                bad(tag + "." + name);
            i = names.indexOf(name);
        }
        if (i >= numbers.size())
            bad(tag);
        return int(i);
    }
};
struct Column {
    QString tag;
    QStringList values;
    bool arrow = false;
};
struct Reader {
    Input input;
    QMap<QString, Item> items;
    Object connectors, cables, meta, pinData;
    QSet<QString> templates;
    int total = 0, serial = 0;

    void add(QString tag, QString source) {
        if (items.contains(tag) || tag.isEmpty() || tag.startsWith('@'))
            bad(tag);
        bool cable = cables.contains(source);
        if (cable == connectors.contains(source))
            bad(source);
        auto entry = (cable ? cables : connectors).value(source);
        if (!entry.isObject())
            bad(source);
        const auto obj = entry.toObject();
        auto& item = items[tag];
        item.tag = tag;
        item.cable = cable;
        item.labels = strings(obj[cable ? "wirelabels" : "pinlabels"]);
        item.colours = strings(obj[cable ? "colors" : "pincolors"]);
        if (!cable)
            item.numbers = strings(obj["pins"]);
        bool simple = obj["style"].toString() == "simple";
        int n = count(
            obj, cable ? "wirecount" : "pincount",
            int(std::max({item.numbers.size(), item.labels.size(), item.colours.size(), qsizetype(simple)})));
        if ((total += n) > 100000 || item.labels.size() > n ||
            (!item.numbers.empty() && item.numbers.size() != n))
            bad(tag);
        if (item.numbers.empty())
            for (int i = 1; i <= n; ++i)
                item.numbers << QString::number(i);
        if (!cable) {
            if (obj["type"].toString().toLower() == "splice" && n == 1) {
                input.splices << tag;
                return;
            }
            auto& d = input.devices[tag];
            d.tag = tag;
            d.partNumber = obj["mpn"].toString(obj["type"].toString());
            for (int i = 0; i < n; ++i) {
                auto& p = d.pins.emplaceBack();
                p.number = item.numbers[i];
                p.name = item.labels.value(i);
                auto details = pinData.value(tag).toObject().value(p.number);
                if (!details.isUndefined()) {
                    auto values = strings(details);
                    if (values.size() != 2)
                        bad(tag);
                    auto kind = pinKind(values[1].toStdString());
                    if (!kind)
                        bad(tag);
                    p.signal = values[0];
                    p.kind = *kind;
                }
            }
            if (obj.contains("loops") && !obj["loops"].isArray())
                bad(tag);
            for (auto v : obj["loops"].toArray()) {
                auto pins = strings(v);
                if (pins.size() != 2)
                    bad(tag);
                auto& c = input.rows.emplaceBack().cells;
                c[From] = c[To] = tag;
                c[FromPin] = item.numbers[item.index(pins[0])];
                c[ToPin] = item.numbers[item.index(pins[1])];
            }
            return;
        }
        bool loose = meta.value(tag).toObject().value("loose").toString() == "yes";
        if (!loose)
            input.cables << tag;
        auto gauge = obj["gauge"].toString();
        auto shield = obj["shield"].toString().toLower();
        if (!shield.isEmpty() && shield != "false" && shield != "no" && shield != "0") {
            item.numbers << "s";
            input.notes << QObject::tr("%1 shield represented by an extra conductor.").arg(tag);
        }
        if (obj.contains("color_code"))
            input.notes << QObject::tr("Check %1 colours. Colour tables are not expanded.").arg(tag);
        if (obj.contains("length"))
            input.notes << QObject::tr("%1 length kept as a note on each core.").arg(tag);
        auto data = meta.value(tag).toObject();
        for (int i = 0; i < item.numbers.size(); ++i) {
            item.rows << int(input.rows.size());
            auto& c = input.rows.emplaceBack().cells;
            c[Number] = tag + "." + item.numbers[i];
            c[From] = c[FromPin] = c[To] = c[ToPin] = QStringLiteral("");
            if (obj.contains("length"))
                c[Note] = QObject::tr("Length %1").arg(obj["length"].toString());
            if (!obj["notes"].toString().isEmpty()) {
                if (!c[Note].isEmpty())
                    c[Note] += " · ";
                c[Note] += obj["notes"].toString();
            }
            if (!loose) {
                c[CableTag] = tag;
                c[CoreMark] = item.labels.value(i);
                if (i == n)
                    c[CoreMark] = "s";
            }
            if (i < n) {
                c[Size] = gauge;
                if (!item.colours.empty())
                    c[table::Colour] = item.colours[i % item.colours.size()];
            } else if (wireColour(shield))
                c[table::Colour] = shield;
            if (!c[table::Colour].isEmpty() && !wireColour(c[table::Colour])) {
                input.notes << QObject::tr("Unrecognised wire colour %1 on %2.").arg(c[table::Colour], tag);
                c[table::Colour].clear();
            }
            if (!gauge.isEmpty() && !wireSize(gauge)) {
                input.notes << QObject::tr("Check the gauge of %1.").arg(tag);
                c[Size].clear();
            }
            if (data.contains(item.numbers[i])) {
                auto fields = strings(data[item.numbers[i]]);
                if (fields.size() != 6)
                    bad(tag);
                c[Number] = fields[0];
                c[Type] = fields[1];
                c[table::Signal] = fields[2];
                c[Loom] = fields[3];
                c[Note] = fields[4];
                if (!fields[5].isEmpty())
                    c[Size] = fields[5];
            }
        }
        if (!item.colours.empty())
            while (item.colours.size() < n)
                item.colours << item.colours.mid(0, n - item.colours.size());
    }
    QString resolve(const QString& tag, bool generate = false) {
        if (items.contains(tag) && !generate)
            return tag;
        if (connectors.contains(tag) || cables.contains(tag)) {
            QString use = tag;
            if (generate) {
                do {
                    use = tag + QString::number(++serial);
                } while (items.contains(use) || connectors.contains(use) || cables.contains(use));
                templates.insert(tag);
            }
            add(use, tag);
            return use;
        }
        int dot = tag.indexOf('.');
        if (dot <= 0)
            bad(tag);
        auto source = tag.left(dot), instance = tag.mid(dot + 1);
        templates.insert(source);
        if (!items.contains(instance))
            add(instance, source);
        return instance;
    }
    void connectSet(Array set) {
        // Whole-connector arrows join matching numbered pins, with no cable specified.
        if (set.size() == 3 && set.at(0).isString() && set.at(2).isString() &&
            QStringList{"==", "<==", "==>", "<==>"}.contains(set.at(1).toString())) {
            auto a = resolve(set.at(0).toString()), b = resolve(set.at(2).toString());
            const auto& left = items.value(a);
            const auto& right = items.value(b);
            if (left.cable || right.cable || left.numbers.size() != right.numbers.size())
                bad("connector pair");
            for (auto& pin : left.numbers) {
                if (!right.numbers.contains(pin))
                    bad(b);
                auto& c = input.rows.emplaceBack().cells;
                c[From] = input.splices.contains(a) ? "@" + a : a;
                c[To] = input.splices.contains(b) ? "@" + b : b;
                if (!c[From].startsWith('@'))
                    c[FromPin] = pin;
                if (!c[To].startsWith('@'))
                    c[ToPin] = pin;
            }
            input.notes << QObject::tr(
                "Mating connectors represented by wires between matching pin numbers.");
            return;
        }
        if (set.empty())
            bad("connections");
        QList<Column> cols;
        qsizetype width = 1;
        for (auto v : set) {
            Column col;
            if (v.isObject()) {
                auto m = v.toObject();
                if (m.size() != 1)
                    bad("connections");
                col.tag = resolve(m.keys().first());
                col.values = strings(m.begin().value(), true);
            } else {
                col.values = strings(v);
                if (col.values.empty())
                    bad("connections");
                auto first = col.values.first();
                col.arrow =
                    QStringList{"--", "-->", "<--", "<-->", "==", "==>", "<==", "<==>"}.contains(first);
            }
            width = std::max(width, col.values.size());
            cols << col;
        }
        if (width * cols.size() > 200000)
            bad("connections");
        for (int i = 0; i < width; ++i) {
            std::optional<Terminal> left;
            int wire = -1;
            for (const auto& col : cols) {
                if (col.values.size() != width && (col.values.size() != 1 || !col.tag.isEmpty()))
                    bad("parallel connections");
                auto name = col.values.at(i % col.values.size());
                if (col.arrow) {
                    if (!left || wire >= 0)
                        bad("arrow");
                    wire = int(input.rows.size());
                    input.rows.emplaceBack();
                    input.notes << QObject::tr("Arrows represented as wires. Check mating connections.");
                } else {
                    bool implicit = col.tag.isEmpty();
                    auto tag = implicit ? resolve(name, width > 1 && col.values.size() == 1) : col.tag;
                    const auto& item = items.constFind(tag).value();
                    if (implicit && item.numbers.size() != 1)
                        bad(tag);
                    auto index = implicit ? 0 : item.index(name);
                    if (!item.cable) {
                        Terminal end = input.splices.contains(tag) ? Terminal{"@" + tag, {}}
                                                                   : Terminal{tag, item.numbers[index]};
                        if (wire >= 0) {
                            auto& c = input.rows[wire].cells;
                            if (!c[To].isEmpty())
                                bad(c[Number]);
                            c[To] = end.first;
                            c[ToPin] = end.second;
                            wire = -1;
                        } else if (left)
                            bad(tag);
                        left = end;
                        continue;
                    }
                    if (wire >= 0)
                        bad(tag);
                    wire = item.rows[index];
                }
                if (left) {
                    auto& c = input.rows[wire].cells;
                    if (!c[From].isEmpty())
                        bad(c[Number]);
                    c[From] = left->first;
                    c[FromPin] = left->second;
                    left.reset();
                }
            }
        }
    }
    Input run(const Object& root) {
        input.format = "yaml";
        if ((!root.contains("connectors") && !root.contains("cables")) ||
            (root.contains("connectors") && !root["connectors"].isObject()) ||
            (root.contains("cables") && !root["cables"].isObject()))
            bad("connectors / cables");
        connectors = root["connectors"].toObject();
        cables = root["cables"].toObject();
        meta = root["metadata"].toObject().value("wiring").toObject();
        pinData = root["metadata"].toObject().value("terminals").toObject();
        if (root.contains("connections") && !root["connections"].isArray())
            bad("connections");
        for (auto set : root["connections"].toArray())
            connectSet(set.toArray());
        for (auto& tag : connectors.keys() + cables.keys())
            if (!templates.contains(tag) && !items.contains(tag))
                add(tag, tag);
        input.notes.removeDuplicates();
        return input;
    }
};

QString list(const QStringList& values) {
    return QString::fromUtf8(QJsonDocument(Array::fromStringList(values)).toJson(QJsonDocument::Compact));
}
QString q(const QString& name) {
    return list({name}).sliced(1).chopped(1);
}
} // namespace

Input yamlInput(const QString& text) {
    return Reader{}.run(yamlMap(text));
}

QByteArray harnessYaml(const Project& p) {
    QString connectors, cables, connections, metadata, terminals;
    QSet<QString> tags;
    QMap<QString, QString> entries;
    for (auto& d : p.devices) {
        tags << d.tag;
        QStringList numbers, names;
        QString details;
        for (auto& pin : d.pins) {
            numbers << pin.number;
            names << pin.name;
            if (pin.kind != PinKind::Unspecified || !pin.signal.isEmpty())
                details += "      " + q(pin.number) + ": " +
                           list({pin.signal, QString::fromStdString(std::string(keyOf(pin.kind)))}) + "\n";
        }
        if (!details.isEmpty())
            terminals += "    " + q(d.tag) + ":\n" + details;
        if (numbers.empty())
            reject(QObject::tr("%1 has no pins. In harness YAML every connector has one or more.").arg(d.tag));
        auto& e = entries[d.tag];
        if (!d.partNumber.isEmpty())
            e += "    mpn: " + q(d.partNumber) + "\n";
        e += "    pins: " + list(numbers) + "\n    pinlabels: " + list(names) + "\n";
    }
    for (auto& s : p.splices) {
        tags << s.tag;
        entries[s.tag] = "    style: simple\n    type: splice\n";
    }
    for (auto i = entries.cbegin(); i != entries.cend(); ++i)
        connectors += "  " + q(i.key()) + ":\n" + i.value();
    QMap<QString, QList<Cells>> bundles;
    for (auto& tag : orderedTags(p)) {
        tags << tag;
        bundles[tag] = {};
    }
    QString loose = "Wires";
    while (tags.contains(loose))
        loose += "_";
    for (auto& c : orderedRows(p))
        bundles[c[CableTag].isEmpty() ? loose : c[CableTag]].append(c);
    for (auto it = bundles.cbegin(); it != bundles.cend(); ++it) {
        auto tag = it.key();
        if (it->empty())
            reject(QObject::tr("%1 has no cores. In harness YAML every cable has one or more.").arg(tag));
        cables += "  " + q(tag) + ":\n    wirecount: " + QString::number(it->size()) + "\n";
        metadata += "    " + q(tag) + ":\n";
        if (tag == loose) {
            cables += "    category: bundle\n";
            metadata += "      loose: yes\n";
        }
        QStringList colours, labels;
        QString size = it->front()[Size];
        int i = 0;
        for (const auto& c : *it) {
            colours << c[table::Colour];
            labels << c[CoreMark];
            if (c[Size] != size)
                size.clear();
            auto index = QString::number(++i);
            auto end = [&](int k) {
                auto name = c[k];
                if (name.isEmpty())
                    return QString();
                if (name.startsWith('@'))
                    return "    - " + q(name.mid(1)) + "\n";
                return "    - " + q(name) + ": " + q(c[k + 1]) + "\n";
            };
            if (!c[From].isEmpty() || !c[To].isEmpty())
                connections += "  -\n" + end(From) + "    - " + q(tag) + ": " + index + "\n" + end(To);
        }
        if (!size.isEmpty())
            cables += "    gauge: " + q(QString(size).replace("mm²", "mm2")) + "\n";
        if (std::ranges::any_of(colours, [](auto& s) { return !s.isEmpty(); }))
            cables += "    colors: " + list(colours) + "\n";
        if (std::ranges::any_of(labels, [](auto& s) { return !s.isEmpty(); }))
            cables += "    wirelabels: " + list(labels) + "\n";
        i = 0;
        for (auto& c : *it)
            metadata += "      " + q(QString::number(++i)) + ": " +
                        list({c[Number], c[Type], c[table::Signal], c[Loom], c[Note],
                              size.isEmpty() ? c[Size] : QString{}}) +
                        "\n";
    }
    auto section = [](QString key, QString body, QString empty) {
        return key + ":" + (body.isEmpty() ? " " + empty + "\n" : "\n" + body);
    };
    auto result = section("connectors", connectors, "{}") + section("cables", cables, "{}") +
                  section("connections", connections, "[]");
    if (!metadata.isEmpty() || !terminals.isEmpty())
        result += "metadata:\n";
    if (!metadata.isEmpty())
        result += "  wiring:\n" + metadata;
    if (!terminals.isEmpty())
        result += "  terminals:\n" + terminals;
    return result.toUtf8();
}
} // namespace bl::electrical::exchange
