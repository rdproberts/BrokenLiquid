#include "electrical/HarnessText.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QObject>
#include <QSet>
#include <algorithm>

namespace bl::electrical::exchange {
using namespace table;
[[noreturn]] void reject(const QString& reason) {
    throw std::runtime_error(reason.toStdString());
}

namespace {
QString normal(const QString& s) {
    return s.trimmed().toCaseFolded();
}
void requireName(const QString& s) {
    if (s.trimmed().isEmpty() || s.trimmed() != s || s.contains(QChar(0)))
        reject(QObject::tr("Check the name or number."));
}
QSet<QString> selected(const std::optional<QStringList>& requested, const QStringList& available) {
    QSet<QString> all(available.cbegin(), available.cend());
    if (!requested)
        return all;
    for (const auto& key : *requested)
        if (!all.contains(key))
            reject(QObject::tr("There is no %1 in the file.").arg(key));
    return {requested->cbegin(), requested->cend()};
}
QByteArray record(const QByteArray& name, const QStringList& fields) {
    return name + " " + QJsonDocument(QJsonArray::fromStringList(fields)).toJson(QJsonDocument::Compact) +
           "\n";
}
} // namespace

Changes preview(const Project& before, const Input& in, const Choice& choice) {
    Changes out;
    out.notes = in.notes;
    Project p = before;
    auto devices = selected(choice.devices, in.devices.keys()), nets = selected(choice.nets, in.nets.keys());
    if (!in.netlist() && (choice.devices || choice.nets))
        reject(QObject::tr("Only netlists have a selection of parts and nets."));
    QList<Row> rows = in.rows;
    auto splices = in.splices;
    QMap<Terminal, QString> single;
    for (auto it = in.nets.cbegin(); it != in.nets.cend(); ++it) {
        if (!nets.contains(it.key()))
            continue;
        QList<Terminal> ends;
        for (auto& end : *it)
            if (devices.contains(end.first))
                ends.append(end);
        if (ends.size() < 2) {
            if (!ends.empty()) single[ends.front()] = it.key();
            out.notes << QObject::tr("%1 has fewer than two selected pins. No wire added.").arg(it.key());
            continue;
        }
        std::sort(ends.begin(), ends.end());
        QString splice = "S-" + it.key();
        if (ends.size() > 2)
            splices << splice;
        for (int i = 0; i < (ends.size() == 2 ? 1 : ends.size()); ++i) {
            auto& c = rows.emplaceBack().cells;
            c[From] = ends[i].first;
            c[FromPin] = ends[i].second;
            c[To] = ends.size() == 2 ? ends[1].first : "@" + splice;
            c[ToPin] = ends.size() == 2 ? ends[1].second : QStringLiteral("");
            c[table::Signal] = it.key();
        }
    }
    QHash<QString, int> byTag;
    for (int i = 0; i < p.devices.size(); ++i)
        byTag[normal(p.devices[i].tag)] = i;
    QStringList added, pins;
    QSet<QString> tags;
    auto claim = [&](const QString& tag) {
        requireName(tag);
        if (tags.contains(normal(tag)))
            reject(QObject::tr("The tag %1 occurs twice.").arg(tag));
        tags.insert(normal(tag));
    };
    for (Device src : in.devices) {
        if (!devices.contains(src.tag))
            continue;
        claim(src.tag);
        if (src.tag.startsWith('@'))
            reject(QObject::tr("Reserve @ for splices."));
        QSet<QString> seen;
        for (auto& pin : src.pins) {
            if (auto name = single.value({src.tag, pin.number}); !name.isEmpty()) pin.signal = name;
            requireName(pin.number);
            if (seen.contains(normal(pin.number)))
                reject(QObject::tr("Repeated pin on %1.").arg(src.tag));
            seen.insert(normal(pin.number));
        }
        int index = byTag.value(normal(src.tag), -1);
        if (index < 0) {
            p.devices.append(src);
            added << src.tag;
            out.items << QObject::tr("Add device %1").arg(src.tag);
            continue;
        }
        auto& d = p.devices[index];
        if (!src.partNumber.isEmpty() && src.partNumber != d.partNumber) {
            d.partNumber = src.partNumber;
            out.items << QObject::tr("Change %1 part number to %2").arg(d.tag, d.partNumber);
        }
        for (const auto& pin : src.pins) {
            auto old =
                std::ranges::find_if(d.pins, [&](auto& v) { return normal(v.number) == normal(pin.number); });
            if (old == d.pins.end()) {
                d.pins.append(pin);
                pins << d.tag + "." + pin.number;
                out.items << QObject::tr("Add pin %1.%2").arg(d.tag, pin.number);
            } else if (in.netlist() && !pin.signal.isEmpty() && old->signal != pin.signal) {
                old->signal = pin.signal;
                out.items << QObject::tr("Name signal on %1.%2").arg(d.tag, pin.number);
            } else if (!in.netlist()) {
                // Sparse YAML need not mention pin functions already known in this project.
                auto name = in.format == "yaml" && pin.name.isNull() ? old->name : pin.name;
                auto signal = in.format == "yaml" && pin.signal.isNull() ? old->signal : pin.signal;
                auto kind = in.format == "yaml" && pin.kind == PinKind::Unspecified ? old->kind : pin.kind;
                if (old->name == name && old->signal == signal && old->kind == kind)
                    continue;
                old->name = name;
                old->signal = signal;
                old->kind = kind;
                out.items << QObject::tr("Change pin %1.%2").arg(d.tag, pin.number);
            }
        }
    }
    for (const auto& tag : splices) {
        claim(tag);
        if (std::ranges::none_of(p.splices, [&](auto& s) { return normal(s.tag) == normal(tag); })) {
            p.splices.emplaceBack().tag = tag;
            out.items << QObject::tr("Add splice %1").arg(tag);
        }
    }
    for (const auto& tag : in.cables) {
        claim(tag);
        if (std::ranges::none_of(p.cables, [&](auto& c) { return normal(c.tag) == normal(tag); })) {
            p.cables.emplaceBack().tag = tag;
            out.items << QObject::tr("Add cable %1").arg(tag);
        }
    }
    checkProject(p);
    out.table = table::preview(p, rows);
    out.table.requireValid();
    out.table.devices += added;
    out.table.pins += pins;
    checkProject(out.table.project);
    return out;
}

QStringList orderedTags(const Project& p) {
    QStringList tags;
    for (auto& c : p.cables)
        tags << c.tag;
    tags.sort();
    return tags;
}
QList<Cells> orderedRows(const Project& p) {
    auto rows = rowsOf(p);
    QHash<QUuid, int> order;
    for (auto& cable : p.cables)
        for (auto id : cable.cores)
            order[id] = order.size();
    QHash<QString, int> rank;
    for (auto& w : p.wires)
        rank[w.number] = order.value(w.id, -1);
    std::sort(rows.begin(), rows.end(), [&](const Cells& a, const Cells& b) {
        if (a[CableTag] != b[CableTag])
            return a[CableTag] < b[CableTag];
        if (a[CableTag].isEmpty())
            return a[Number] < b[Number];
        return rank.value(a[Number]) < rank.value(b[Number]);
    });
    return rows;
}

QByteArray harnessText(const Project& p) {
    QByteArray text = "harness 1\n";
    QMap<QString, const Device*> devices;
    for (auto& d : p.devices)
        devices[d.tag] = &d;
    for (auto* d : std::as_const(devices)) {
        text += record("connector", {d->tag, d->partNumber});
        for (auto& pin : d->pins)
            text += record("pin", {d->tag, pin.number, pin.name, pin.signal,
                                   QString::fromStdString(std::string(keyOf(pin.kind)))});
    }
    QStringList splices;
    for (auto& s : p.splices)
        splices << s.tag;
    splices.sort();
    for (auto& tag : splices)
        text += record("splice", {tag});
    for (auto& tag : orderedTags(p))
        text += record("cable", {tag});
    for (auto& row : orderedRows(p))
        text += record(row[CableTag].isEmpty() ? "wire" : "core", QStringList(row.begin(), row.end()));
    return text;
}

Input textInput(const QString& text) {
    Input in;
    in.format = "harness";
    int n = 0;
    for (auto line : text.split('\n')) {
        ++n;
        line = line.trimmed();
        if (line.isEmpty() || line.startsWith('#'))
            continue;
        if (n == 1 && line == "harness 1")
            continue;
        auto fail = [&] { reject(QObject::tr("Check the harness record on line %1.").arg(n)); };
        auto kind = line.section(' ', 0, 0);
        auto json = QJsonDocument::fromJson(line.mid(kind.size()).toUtf8());
        if (!json.isArray())
            fail();
        QStringList a;
        for (auto v : json.array()) {
            if (!v.isString())
                fail();
            a << v.toString();
        }
        if (a.empty())
            fail();
        requireName(a[0]);
        if (kind == "connector" && a.size() == 2 && !in.devices.contains(a[0])) {
            auto& d = in.devices[a[0]];
            d.tag = a[0];
            d.partNumber = a[1];
        } else if (kind == "pin" && a.size() == 5 && in.devices.contains(a[0])) {
            auto& pin = in.devices[a[0]].pins.emplaceBack();
            pin.number = a[1];
            pin.name = a[2];
            pin.signal = a[3];
            auto type = pinKind(a[4].toStdString());
            if (!type)
                fail();
            pin.kind = *type;
        } else if (kind == "cable" && a.size() == 1)
            in.cables << a[0];
        else if (kind == "splice" && a.size() == 1)
            in.splices << a[0];
        else if ((kind == "wire" || kind == "core") && a.size() == Count) {
            if (kind == "core" ? !in.cables.contains(a[CableTag]) : !a[CableTag].isEmpty())
                fail();
            for (auto col : {From, To}) {
                auto tag = a[col], pin = a[col + 1];
                if (tag.isEmpty() && pin.isEmpty())
                    continue;
                if (tag.startsWith('@') && pin.isEmpty() && in.splices.contains(tag.mid(1)))
                    continue;
                if (!in.devices.contains(tag) ||
                    std::ranges::none_of(in.devices[tag].pins, [&](auto& p) { return p.number == pin; }))
                    fail();
            }
            std::copy(a.begin(), a.end(), in.rows.emplaceBack().cells.begin());
        } else
            fail();
    }
    return in;
}
} // namespace bl::electrical::exchange
