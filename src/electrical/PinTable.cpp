#include "electrical/SymbolEdit.h"

#include "doc/Csv.h"

#include <QObject>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <stdexcept>

namespace bl::electrical {
namespace {

const QRegularExpression range(QStringLiteral(R"(^(\d+)\s*[-–]\s*(\d+)$)"));
const QRegularExpression digits(QStringLiteral(R"(^[A-Za-z]*\d+$)"));

[[noreturn]] void fail(const QString& why) { throw std::invalid_argument(why.toStdString()); }

// What the table says a signal is counts: +IN of an amplifier is an input, not a supply. The name decides only where the kind
// says nothing of the kind, and tells a ground from the other supplies, as data sheets often call both "power".
Side sideFor(const Pin& pin) {
    static const QRegularExpression ground(QStringLiteral(R"(^([A-Z]?GND.*|VSS.*|VEE.*|V-)$)"));
    static const QRegularExpression supply(QStringLiteral(R"(^([A-Z]?VDD.*|[A-Z]?VCC.*|V\+|\+\d.*)$)"));
    const auto name = pin.name.trimmed().toUpper();
    switch (pin.kind) {
    case PinKind::Ground: return Side::Bottom;
    case PinKind::Output:
    case PinKind::OpenCollector:
    case PinKind::OpenEmitter:
    case PinKind::TriState: return Side::Right;
    case PinKind::Input:
    case PinKind::Bidirectional: return Side::Left;
    case PinKind::PowerInput:
    case PinKind::PowerOutput: return ground.match(name).hasMatch() ? Side::Bottom : Side::Top;
    default: return ground.match(name).hasMatch() ? Side::Bottom : supply.match(name).hasMatch() ? Side::Top : Side::Left;
    }
}

// Group in order of first appearance. Anchor at the top left and grow away from it,
// so that adding the next pin to a row does not centre all the others anew.
void arrange(SymbolUnit& unit) {
    std::array<QList<int>, 4> sides;
    std::array<QStringList, 4> buses;
    int across = 4, down = 4, lead = 3;
    for (int i = 0; i < unit.pins.size(); ++i) {
        auto& p = unit.pins[i];
        p.side = sideFor(p);
        const auto side = size_t(p.side);
        auto bus = busOf(p.name);
        if (!buses[side].contains(bus)) buses[side] << bus;
        sides[side].append(i);
        const auto cells = [](const QString& s) { return int(std::ceil(drawing::textWidth(s, kPinText) / 2.54)) + 1; };
        int& room = side < 2 ? across : down;
        room = std::max(room, cells(p.name));
        lead = std::max(lead, cells(p.number));
    }
    auto extent = [&](int a) { return int(std::max(sides[a].size(), sides[a + 1].size())); };
    int width = std::max(14, extent(2) + 2 * across + 2);
    int height = std::max(10, extent(0) + 2 * down + 2);
    if (width + 2 * lead > 152 || height + 2 * lead + 6 > 152)
        fail(QObject::tr("This unit is too large. Split the pins into more units or shorten the names."));
    // Large units need both halves of the coordinate range. Leave room for new pins
    // without moving the origin on every extra row.
    const int left = width + lead <= 83 ? -7 : std::max(-76 + lead, -70);
    const int top = height + lead <= 81 ? 5 : std::min(70, 76 - lead - 2);
    const int right = left + width, bottom = top - height;
    for (size_t side = 0; side < sides.size(); ++side) {
        auto& indices = sides[side];
        std::stable_sort(indices.begin(), indices.end(), [&](int a, int b) {
            return buses[side].indexOf(busOf(unit.pins[a].name)) < buses[side].indexOf(busOf(unit.pins[b].name));
        });
        int i = 0;
        for (int index : indices) {
            auto& p = unit.pins[index];
            p.length = lead * kGrid;
            if (side < 2) p.at = {(side == 0 ? left - lead : right + lead) * kGrid, (top - down - 1 - i) * kGrid};
            else p.at = {(left + across + 1 + i) * kGrid, (side == 2 ? top + lead : bottom - lead) * kGrid};
            ++i;
        }
    }
    const double l = left * 2.54, r = right * 2.54, t = top * 2.54, b = bottom * 2.54;
    unit.iec.push_back({drawing::Curve2::polyline({{l, t}, {r, t}, {r, b}, {l, b}, {l, t}})});
    unit.ansi = unit.iec;
    unit.fields = {{"reference", {(l + r) / 2, t + (lead + 1) * 2.54}},
                   {"value", {(l + r) / 2, b - (lead + 2) * 2.54}}};
}

} // namespace

QString busOf(const QString& name) {
    static const QRegularExpression suffix(QStringLiteral(R"(\[?\d+\]?$)"));
    auto stem = name.trimmed().toUpper();
    return stem.remove(suffix);
}

std::optional<PinKind> tableKind(const QString& text) {
    auto key = text.trimmed().toLower().replace('_', '-').replace(' ', '-');
    if (key.isEmpty()) return PinKind::Unspecified;
    if (key == "in" || key == "i") return PinKind::Input;
    if (key == "out" || key == "o") return PinKind::Output;
    if (key == "io" || key == "i/o" || key == "bidir") return PinKind::Bidirectional;
    if (key == "pwr" || key == "power" || key == "supply") return PinKind::PowerInput;
    if (key == "gnd") return PinKind::Ground;
    if (key == "nc") return PinKind::NotConnected;
    return pinKind(key.toStdString());
}

PinTable pinTable(const QString& text) {
    const auto csv = doc::csv::read(text.trimmed().toUtf8());
    if (!csv || csv->rows.empty()) fail(QObject::tr("Paste the pin numbers and names as a table."));
    PinTable table;
    table.rows = csv->rows;
    const auto& first = table.rows.front();
    for (int i = 0; i < first.size(); ++i) {
        const auto key = first[i].trimmed().toLower();
        if (key == "pin" || key == "number" || key == "pin number" || key == "no." || key == "#") table.number = i;
        else if (key == "name" || key == "pin name" || key == "signal") table.name = i;
        else if (key == "kind" || key == "type" || key == "direction") table.kind = i;
        else if (key == "unit" || key == "bank") table.unit = i;
        else continue;
        table.heading = true;
    }
    // A signal itself can be called SIGNAL or TYPE. Keep a numbered first row.
    if (table.heading && std::ranges::any_of(first, [](const QString& cell) {
            bool number = false;
            cell.toInt(&number);
            return number || range.match(cell.trimmed()).hasMatch();
        })) {
        table.heading = false;
        table.kind = table.unit = -1;
        table.number = 0;
    }
    if (!table.heading) {
        int best = 0;
        for (int i = 0; i < first.size(); ++i) {
            const auto cell = first[i].trimmed();
            const int score = cell.toInt() || range.match(cell).hasMatch() ? 2 : digits.match(cell).hasMatch();
            if (score > best) {
                table.number = i;
                best = score;
            }
            if (first.size() > 2 && !cell.isEmpty() && tableKind(cell)) table.kind = i;
        }
        table.name = -1;
        for (int i = 0; i < first.size(); ++i) {
            if (i == table.number || i == table.kind) continue;
            if (table.name < 0) table.name = i;
            else if (table.unit < 0) table.unit = i;
        }
    }
    return table;
}

Symbol fromPins(const QString& name, const PinTable& t, const QString& prefix) {
    Symbol s;
    s.name = s.title = name;
    s.prefix = prefix;
    if (t.number < 0 || t.name < 0 || t.number == t.name || t.number == t.kind || t.name == t.kind ||
        (t.unit >= 0 && (t.unit == t.number || t.unit == t.name || t.unit == t.kind)))
        fail(QObject::tr("Choose a different column for each field."));
    const QString apart = QObject::tr("Supply");
    int total = 0;
    for (int i = t.heading ? 1 : 0; i < t.rows.size(); ++i) {
        const auto& row = t.rows[i];
        auto cell = [&](int col) { return row.value(col).trimmed(); };
        const auto number = cell(t.number), label = cell(t.name);
        auto unit = cell(t.unit);
        if (number.isEmpty() && label.isEmpty() && cell(t.kind).isEmpty()) continue;
        const auto kind = tableKind(cell(t.kind));
        if (!kind) fail(QObject::tr("Row %1 has an unknown pin kind, %2.").arg(i + 1).arg(cell(t.kind)));
        if (t.supplyApart && unit.isEmpty() && (*kind == PinKind::PowerInput || *kind == PinKind::Ground)) unit = apart;
        auto it = std::ranges::find(s.units, unit, &SymbolUnit::name);
        if (it == s.units.end()) {
            s.units.append(SymbolUnit{unit});
            it = s.units.end() - 1;
        }
        auto match = range.match(number);
        bool startOk = false, endOk = false;
        int first = match.captured(1).toInt(&startOk), last = match.captured(2).toInt(&endOk);
        if (match.hasMatch() && (!startOk || !endOk)) fail(QObject::tr("The pin number range is too large."));
        const auto count = match.hasMatch() ? std::abs(last - first) + 1LL : 1LL;
        if (count + total > 4096) fail(QObject::tr("Split this table into symbols of at most 4096 pins."));
        total += int(count);
        for (int j = 0; j < count; ++j) {
            auto id = match.hasMatch() ? QString::number(first + (last >= first ? j : -j)) : number;
            auto text = label;
            if (count > 1 && !text.isEmpty()) {
                auto side = sideFor(Pin{id, text, *kind});
                if (side == Side::Left || side == Side::Right) text += QString::number(j);
            }
            it->pins.append(Pin{id, text, *kind});
        }
    }
    if (s.units.isEmpty()) fail(QObject::tr("Give at least one pin."));
    if (const auto it = std::ranges::find(s.units, apart, &SymbolUnit::name); t.supplyApart && it != s.units.end())
        std::rotate(it, it + 1, s.units.end()); // after what it feeds
    for (auto& u : s.units) arrange(u);
    return s;
}

} // namespace bl::electrical
