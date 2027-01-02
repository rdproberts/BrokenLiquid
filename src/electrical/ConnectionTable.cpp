#include "electrical/ConnectionTable.h"

#include "doc/Csv.h"

#include <QCoreApplication>
#include <QRegularExpression>
#include <QSet>

#include <algorithm>
#include <stdexcept>

namespace bl::electrical::table {
namespace {

QString tr(const char* s) { return QCoreApplication::translate("Connections", s); }
QString key(const QString& s) { return s.trimmed().toCaseFolded(); }

QStringList names() {
    return {"Number", "From device", "From pin", "To device", "To pin", "Type", "Colour",
            "Size", "Signal", "Cable", "Core", "Harness", "Note"};
}

int field(QString word) {
    static const QStringList aliases[] = {
        {"number", "no", "id", "wire", "wireid", "wireno", "wirenumber", "wiretag", "wirelabel"},
        {"from", "source", "fromdevice", "devicefrom", "sourcedevice", "start", "startdevice", "device1", "fromtag", "fromconnector"},
        {"frompin", "sourcepin", "pinfrom", "startpin", "pin1", "fromterminal", "terminal1", "sourcecontact"},
        {"to", "destination", "target", "todevice", "deviceto", "dest", "destinationdevice", "end", "enddevice", "device2", "totag", "toconnector"},
        {"topin", "destinationpin", "targetpin", "pinto", "endpin", "pin2", "toterminal", "terminal2", "destpin"},
        {"type", "wiretype", "spec", "partnumber", "part", "style"},
        {"colour", "color", "wirecolour", "wirecolor", "col"},
        {"size", "wiresize", "section", "crosssection", "area", "mm2", "gauge", "wiregauge", "awg"},
        {"signal", "net", "netname", "circuit", "signalname"},
        {"cable", "cabletag", "cableid", "cableno"},
        {"core", "coreno", "corenumber", "corename", "conductor", "cablecore"},
        {"harness", "loom", "bundle", "harnessname"},
        {"note", "notes", "description", "comment", "comments", "remarks"}
    };
    static const QRegularExpression punctuation("[^a-z0-9]");
    word = key(word).replace(QChar(0xb2), '2').remove(punctuation);
    for (int i = 0; i < Count; ++i) if (aliases[i].contains(word)) return i;
    for (const QString unit : {QStringLiteral("mm2"), QStringLiteral("mm"), QStringLiteral("awg")}) { // Section (mm²)
        if (word.endsWith(unit) && aliases[Size].contains(word.chopped(unit.size()))) return Size;
    }
    return -1;
}

// How many columns these headings would give.
int known(const QStringList& headings) {
    QSet<int> fields;
    for (const auto& name : headings) {
        if (const int f = field(name); f >= 0) fields.insert(f);
    }
    return int(fields.size());
}

// A bare number under a gauge heading is no area: 22 is AWG 22, not 22 mm².
QString sized(const QString& heading, const QString& text) {
    static const QRegularExpression gauge(QStringLiteral("^\\s*\\d+(/0)?\\s*$"));
    const auto name = key(heading);
    const bool only = name == "awg";
    if (!only && !name.contains("awg") && !name.contains("gauge")) return text;
    if (text.trimmed().isEmpty() || text.contains("AWG", Qt::CaseInsensitive)) return text;
    return only || gauge.match(text).hasMatch() ? text.trimmed() + " AWG" : text;
}

QString value(QString cell) { return cell.isNull() ? QStringLiteral("") : cell; }

} // namespace

QStringList headings() {
    return {tr("Number"), tr("From device"), tr("From pin"), tr("To device"), tr("To pin"), tr("Type"),
            tr("Colour"), tr("Size"), tr("Signal"), tr("Cable"), tr("Core"), tr("Harness"), tr("Note")};
}

void splitEnd(Cells& cells, Field device, const QString& address) {
    auto s = address.trimmed();
    auto i = std::max({s.lastIndexOf('.'), s.lastIndexOf(':'), s.lastIndexOf('/')});
    cells[device] = value(i > 0 ? s.left(i) : s);
    cells[device + 1] = i > 0 ? value(s.mid(i + 1)) : QStringLiteral("");
}

Sheet read(const QByteArray& csv) {
    auto parsed = doc::csv::read(csv);
    if (!parsed || parsed->rows.isEmpty()) throw std::runtime_error("Check the quotes and give at least one row.");
    Sheet sheet;
    sheet.separator = parsed->separator;
    sheet.rows = std::move(parsed->rows);
    if (known(sheet.rows.front()) < 2) { // a title or a date may stand over the headings
        for (int i = 1; i < std::min<qsizetype>(10, sheet.rows.size()); ++i) {
            if (known(sheet.rows[i]) < 2) continue;
            sheet.above = i;
            sheet.rows.remove(0, i);
            break;
        }
    }
    sheet.titles = sheet.rows.front();
    QSet<int> used;
    for (const auto& name : std::as_const(sheet.titles)) {
        int f = field(name);
        if (used.contains(f)) f = -1;
        if (f >= 0) used.insert(f);
        sheet.mapping.append(f);
    }
    sheet.header = !used.empty();
    if (sheet.header && !used.contains(Type)) {
        for (int i = 0; i < sheet.titles.size(); ++i) {
            if (key(sheet.titles[i]) != "wire") continue;
            for (int j = 0; j < sheet.titles.size(); ++j) {
                if (i != j && field(sheet.titles[j]) == Number) {
                    sheet.mapping[i] = Type;
                    sheet.mapping[j] = Number;
                    break;
                }
            }
        }
    }
    if (!sheet.header) {
        auto n = sheet.titles.size();
        QList<int> typical = n == 2 ? QList<int>{From, To} : QList<int>{Number, From, To, Colour, Size, Signal};
        if (n >= 5 && !sheet.titles[1].contains('.')) typical = {Number, From, FromPin, To, ToPin, Type, Colour, Size, Signal};
        for (int i = 0; i < n; ++i) sheet.mapping[i] = typical.value(i, -1);
    }
    return sheet;
}

QList<Row> Sheet::mapped() const {
    QSet<int> included;
    for (auto f : mapping) {
        if (f < 0) continue;
        if (f >= Count || included.contains(f)) throw std::runtime_error("Choose each field only once.");
        included.insert(f);
    }
    if (!included.contains(Number) && !(included.contains(From) && included.contains(To)))
        throw std::runtime_error("Match the wire number or both ends of each wire.");
    QList<Row> output;
    output.reserve(rows.size());
    for (int r = header ? 1 : 0; r < rows.size(); ++r) {
        const auto& input = rows[r];
        if (input.size() > mapping.size())
            throw std::runtime_error(tr("Row %1 has extra cells. Check the separator and quotes.").arg(r + 1 + above).toStdString());
        auto& cells = output.emplaceBack().cells;
        for (int i = 0; i < mapping.size(); ++i) {
            int f = mapping[i];
            if (f < 0) continue;
            auto text = value(input.value(i));
            if ((f == From || f == To) && !included.contains(f + 1)) {
                splitEnd(cells, Field(f), text);
            } else {
                cells[f] = f == Size && header ? value(sized(titles[i], text)) : text;
            }
        }
    }
    if (output.isEmpty()) throw std::runtime_error("Give at least one wire below the headings.");
    return output;
}

QList<Cells> rowsOf(const Project& p) {
    QHash<QUuid, QPair<QString, QString>> ends;
    for (const auto& d : p.devices)
        for (const auto& pin : d.pins) ends.insert(pin.id, {d.tag, pin.number});
    for (const auto& s : p.splices) ends.insert(s.id, {"@" + s.tag, {}});
    QHash<QUuid, QString> cables, harnesses, labels;
    for (const auto& c : p.cables) for (auto id : c.cores) cables.insert(id, c.tag);
    for (const auto& h : p.harnesses) for (auto id : h.wires) harnesses.insert(id, h.name);
    for (const auto& l : p.labels) labels.insert(l.anchor, l.name);
    QList<Cells> rows;
    rows.reserve(p.wires.size());
    for (const auto& w : p.wires) {
        auto a = ends.value(w.from), b = ends.value(w.to);
        auto size = w.size;
        if (!w.type.isEmpty()) {
            if (const auto* type = p.types.wire(w.type)) size = type->size;
        }
        rows.append(Cells{w.number, a.first, a.second, b.first, b.second, w.type,
                          w.colour ? codeOf(*w.colour) : QString(), size ? textOf(*size) : QString(),
                          labels.value(w.id), cables.value(w.id), w.core, harnesses.value(w.id), w.note});
    }
    return rows;
}

QByteArray csvOf(const Project& p) {
    QByteArray result = doc::csv::line(names()).toUtf8() + "\r\n";
    for (const auto& row : rowsOf(p))
        result += doc::csv::line(QStringList(row.begin(), row.end())).toUtf8() + "\r\n";
    return result;
}

void Preview::requireValid() const {
    if (issues.empty()) return;
    const auto& e = issues.front();
    throw std::runtime_error(tr("Wire row %1, %2. %3").arg(e.row + 1).arg(headings()[e.field], e.reason).toStdString());
}

// Resolve a whole paste against one index. In particular, adding another pin does not
// check the entire project again for every cell in a long spreadsheet.
Preview preview(const Project& before, const QList<Row>& input) {
    Preview out;
    auto& p = out.project;
    p = before;
    auto original = rowsOf(before);
    QHash<QString, int> devices, cables, harnesses, numbers;
    QHash<QUuid, int> wires;
    QHash<QString, QUuid> terminals, splices, aliases;
    QHash<QPair<QUuid, QUuid>, QList<int>> byEnds;
    QSet<QString> reserved;
    const auto pinKey = [](const QString& device, const QString& pin) { return key(device) + QChar(0) + key(pin); };
    for (int i = 0; i < before.devices.size(); ++i) {
        const auto& d = before.devices[i];
        devices.insert(key(d.tag), i);
        for (const auto& pin : d.pins) {
            terminals.insert(pinKey(d.tag, pin.number), pin.id);
            if (!pin.name.isEmpty()) {
                auto k = pinKey(d.tag, pin.name);
                aliases.insert(k, aliases.contains(k) ? QUuid{} : pin.id);
            }
        }
    }
    const auto onBoard = [&](const QString& tag) { // its pins come from there, so none is made up
        const int i = devices.value(key(tag), -1);
        return i >= 0 && !p.devices[i].board.id.isNull();
    };
    for (const auto& s : before.splices) splices.insert(key(s.tag), s.id);
    for (int i = 0; i < before.cables.size(); ++i) cables.insert(key(before.cables[i].tag), i);
    for (int i = 0; i < before.harnesses.size(); ++i) harnesses.insert(key(before.harnesses[i].name), i);
    for (int i = 0; i < before.wires.size(); ++i) {
        const auto& w = before.wires[i];
        numbers.insert(key(w.number), i);
        wires.insert(w.id, i);
        byEnds[{w.from, w.to}].append(i);
    }
    for (const auto& row : input) reserved.insert(key(row.cells[Number]));
    auto next = nextNumber(before, "W").mid(1).toLongLong();
    QSet<int> touched;
    QSet<QString> given;
    QHash<QUuid, QString> changes;
    QHash<QUuid, int> edited;
    for (int r = 0; r < input.size(); ++r) {
        const auto& row = input[r];
        const auto issue = [&](int f, const QString& reason) { out.issues.append({r, f, reason}); };
        auto number = row.cells[Number].trimmed();
        int at = row.create ? -1 : row.id.isNull() ? numbers.value(key(number), -1) : wires.value(row.id, -1);
        if (!row.id.isNull() && at < 0) {
            issue(Number, tr("This wire has been removed. Refresh the table."));
            continue;
        }
        Cells cells = at >= 0 ? original.at(at) : Cells{};
        for (int i = 0; i < Count; ++i) {
            if (!row.cells[i].isNull()) cells[i] = i == Note ? row.cells[i] : row.cells[i].trimmed();
        }
        auto end = [&](int col) -> QUuid {
            auto tag = cells[col], pin = cells[col + 1];
            if (tag.isEmpty() && pin.isEmpty()) return {};
            if (tag.startsWith('@') || (pin.isEmpty() && splices.contains(key(tag)))) {
                if (tag.startsWith('@')) tag.remove(0, 1);
                if (tag.isEmpty() || !pin.isEmpty() || devices.contains(key(tag)) || cables.contains(key(tag))) {
                    issue(col, tr("Give a splice its own tag and leave the pin empty."));
                    return {};
                }
                if (!splices.contains(key(tag))) {
                    auto& splice = p.splices.emplaceBack();
                    splice.tag = tag;
                    splices.insert(key(tag), splice.id);
                }
                return splices.value(key(tag));
            }
            if (tag.isEmpty() || pin.isEmpty()) {
                issue(tag.isEmpty() ? col : col + 1, tr("Enter both the device and its pin, or leave both empty."));
                return {};
            }
            if (cables.contains(key(tag)) || splices.contains(key(tag))) {
                issue(col, tr("That tag already belongs to a cable or splice."));
                return {};
            }
            auto k = pinKey(tag, pin);
            if (terminals.contains(k)) return terminals.value(k);
            // A1.J1.3 is pin 3 of the connector J1 of the board A1.
            if (const auto dot = tag.indexOf('.'); dot > 0 && !devices.contains(key(tag)) && onBoard(tag.left(dot))) {
                pin = tag.mid(dot + 1) + '.' + pin;
                tag.truncate(dot);
                k = pinKey(tag, pin);
                if (terminals.contains(k)) return terminals.value(k);
            }
            if (aliases.contains(k)) {
                if (aliases.value(k).isNull()) issue(col + 1, tr("Several pins have this name. Use the pin number."));
                return aliases.value(k);
            }
            if (onBoard(tag)) {
                issue(col + 1, tr("The board %1 has no connector pin %2.").arg(tag, pin));
                return {};
            }
            if (!devices.contains(key(tag))) {
                devices.insert(key(tag), int(p.devices.size()));
                p.devices.emplaceBack().tag = tag;
                out.devices << tag;
            }
            const int owner = devices.value(key(tag));
            auto& added = p.devices[owner].pins.emplaceBack();
            added.number = pin;
            if (owner < before.devices.size()) out.pins << p.devices[owner].tag + "." + pin;
            terminals.insert(k, added.id);
            return added.id;
        };
        auto from = end(From), to = end(To);
        if (from == to && !from.isNull()) issue(ToPin, tr("Both ends go to the same pin. Check the destination."));
        if (at < 0 && !row.create && number.isEmpty() && from.isNull() && to.isNull())
            issue(Number, tr("Give a loose wire a number so that it can be found again."));
        if (at < 0 && number.isEmpty() && !row.create && (!from.isNull() || !to.isNull())) {
            const auto existing = byEnds.value({from, to});
            for (int index : existing) {
                if (touched.contains(index) || reserved.contains(key(before.wires[index].number))) continue;
                at = index;
                for (int i = 0; i < Count; ++i) if (row.cells[i].isNull()) cells[i] = original[at][i];
                break;
            }
        }
        if (at >= 0 && touched.contains(at)) {
            issue(Number, tr("This wire occurs twice in the input."));
            continue;
        }
        const bool fresh = at < 0;
        if (fresh) {
            at = int(p.wires.size());
            p.wires.emplaceBack();
        }
        touched.insert(at);
        auto& w = p.wires[at];
        auto previous = fresh ? Cells{} : original[at];
        if (number.isEmpty()) number = w.number;
        if (number.isEmpty()) {
            do { number = "W" + QString::number(next++); }
            while (reserved.contains(key(number)) || numbers.contains(key(number)));
        }
        if (given.contains(key(number)) || (numbers.contains(key(number)) && numbers.value(key(number)) != at))
            issue(Number, tr("That wire number is already used."));
        given.insert(key(number));
        if (w.locked && (w.from != from || w.to != to)) issue(From, tr("Unlock the wire before moving its ends."));
        bool changed = w.from != from || w.to != to || w.number != number || w.note != cells[Note];
        w.number = number;
        w.from = from;
        w.to = to;
        w.note = cells[Note];
        auto colour = wireColour(cells[Colour]);
        if (!colour && !cells[Colour].isEmpty()) issue(Colour, tr("Use a colour name or code, such as blue or BU."));
        changed |= w.colour != colour;
        w.colour = colour;
        auto size = wireSize(cells[Size]);
        if (!size && !cells[Size].isEmpty()) issue(Size, tr("Use a size such as 0.75 mm² or 22 AWG."));
        auto type = cells[Type];
        if (!type.isEmpty()) {
            if (!p.types.wire(type)) {
                if (auto standard = standardWires().wire(type)) p.types.wires.append(*standard);
                else if (size) {
                    WireType own;
                    own.name = type;
                    own.size = *size;
                    p.types.wires.append(own);
                } else issue(Type, tr("Choose a known wire type or give its size."));
            }
            if (auto t = p.types.wire(type); t && size && t->size != *size && !row.cells[Size].isNull())
                issue(Size, tr("This type has size %1. Change the type first.").arg(textOf(t->size)));
            size.reset();
        }
        changed |= w.type != type || w.size != size;
        w.type = type;
        w.size = size;
        if (cells[Signal] != previous[Signal]) {
            changes.insert(w.id, cells[Signal]);
            changed = true;
        }
        if (cells[CableTag] != previous[CableTag]) {
            auto tag = key(cells[CableTag]);
            if (devices.contains(tag) || splices.contains(tag)) issue(CableTag, tr("Choose a separate cable tag."));
            if (!previous[CableTag].isEmpty()) p.cables[cables.value(key(previous[CableTag]))].cores.removeOne(w.id);
            if (!tag.isEmpty()) {
                if (!cables.contains(tag)) {
                    cables.insert(tag, int(p.cables.size()));
                    p.cables.emplaceBack().tag = cells[CableTag];
                }
                p.cables[cables.value(tag)].cores.append(w.id);
            }
            changed = true;
        }
        if (cells[CableTag].isEmpty() && !cells[CoreMark].isEmpty()) issue(CoreMark, tr("Give the core a cable."));
        changed |= w.core != cells[CoreMark];
        w.core = cells[CoreMark];
        if (cells[Loom] != previous[Loom]) {
            if (!previous[Loom].isEmpty()) p.harnesses[harnesses.value(key(previous[Loom]))].wires.removeOne(w.id);
            auto name = key(cells[Loom]);
            if (!name.isEmpty()) {
                if (!harnesses.contains(name)) {
                    harnesses.insert(name, int(p.harnesses.size()));
                    p.harnesses.emplaceBack().name = cells[Loom];
                }
                p.harnesses[harnesses.value(name)].wires.append(w.id);
            }
            changed = true;
        }
        out.ids.append(w.id);
        wires.insert(w.id, at);
        edited.insert(w.id, r);
        (fresh ? out.added : changed ? out.changed : out.same).append(number);
    }
    if (!changes.isEmpty()) {
        p.labels.removeIf([&](const SignalName& label) { return changes.contains(label.anchor); });
        for (const auto& id : out.ids) {
            if (auto name = changes.value(id); !name.isEmpty()) p.labels.append({id, name});
        }
    }
    for (const auto& c : std::as_const(p.cables)) {
        QHash<QString, QUuid> used;
        for (const auto& id : c.cores) {
            auto mark = key(p.wires.at(wires.value(id)).core);
            if (mark.isEmpty()) continue;
            if (used.contains(mark)) {
                int at = edited.value(id, edited.value(used.value(mark), 0));
                out.issues.append({at, CoreMark, tr("Two wires have the same mark in %1.").arg(c.tag)});
            }
            used.insert(mark, id);
        }
    }
    if (out.issues.empty()) {
        try {
            checkProject(p);
        } catch (const std::exception& e) {
            out.issues.append({0, Number, QString::fromUtf8(e.what())});
        }
    }
    return out;
}

} // namespace bl::electrical::table
