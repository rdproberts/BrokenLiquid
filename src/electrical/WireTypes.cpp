#include "electrical/WireTypes.h"

#include "core/Units.h"
#include "doc/Csv.h"

#include <QCoreApplication>
#include <QFile>
#include <QHash>
#include <QObject>
#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <set>
#include <stdexcept>

namespace bl::electrical {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("WireTypes", text); }

[[noreturn]] void refuse(const QString& why) { throw std::runtime_error(why.toStdString()); }

// The first word in a list is the one that is written, others are read too.
template <class T, size_t N> std::optional<T> among(const std::array<const char*, N>& words, const QString& text) {
    for (size_t i = 0; i < N; ++i) {
        if (text.compare(QLatin1String(words[i]), Qt::CaseInsensitive) == 0) {
            return static_cast<T>(i);
        }
    }
    return std::nullopt;
}

constexpr std::array<const char*, kColours> kCodes{"BK", "BN", "RD", "OG", "YE", "GN", "BU", "VT", "GY", "WH", "PK", "GD", "TQ", "SR"};
constexpr std::array<const char*, kColours> kNames{"black", "brown", "red",  "orange", "yellow",    "green", "blue",
                                                   "violet", "grey", "white", "pink",  "gold",      "turquoise", "silver"};
constexpr std::array<unsigned, kColours> kShown{0x1E1E1E, 0x7B4A21, 0xD0211C, 0xF07D1A, 0xF6D21F, 0x1F9A48, 0x1F62C4,
                                                0x7E45B4, 0x8C9196, 0xF7F7F5, 0xF29BB6, 0xC9A227, 0x2FBFC0, 0xC4C8CC};
constexpr std::array<const char*, 4> kShields{"", "foil", "braid", "foil+braid"};
constexpr std::array<const char*, kCircuitKinds> kKinds{"supply", "ground", "signal", "phase-1", "phase-2", "phase-3",
                                                        "neutral", "protective-earth", "control-ac", "control-dc"};

QString shownName(Colour c) {
    switch (c) {
    case Colour::Black: return tr("Black");
    case Colour::Brown: return tr("Brown");
    case Colour::Red: return tr("Red");
    case Colour::Orange: return tr("Orange");
    case Colour::Yellow: return tr("Yellow");
    case Colour::Green: return tr("Green");
    case Colour::Blue: return tr("Blue");
    case Colour::Violet: return tr("Violet");
    case Colour::Grey: return tr("Grey");
    case Colour::White: return tr("White");
    case Colour::Pink: return tr("Pink");
    case Colour::Gold: return tr("Gold");
    case Colour::Turquoise: return tr("Turquoise");
    case Colour::Silver: break;
    }
    return tr("Silver");
}

std::optional<Colour> oneColour(const QString& word) {
    if (const auto named = among<Colour>(kNames, word)) {
        return named;
    }
    if (word.compare(QLatin1String("gray"), Qt::CaseInsensitive) == 0) {
        return Colour::Grey;
    }
    if (word.compare(QLatin1String("purple"), Qt::CaseInsensitive) == 0) {
        return Colour::Violet;
    }
    return among<Colour>(kCodes, word);
}

// A number as people type it, with a point or a comma.
std::optional<double> number(QString text) {
    bool ok = false;
    const double v = text.trimmed().replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&ok);
    return ok && std::isfinite(v) ? std::optional(v) : std::nullopt;
}
QString shown(double v) { return QString::number(v, 'g', 10); }

std::optional<double> length(QString text, UnitSystem unit) {
    const auto v = units::parseLength(text.replace(QLatin1Char(','), QLatin1Char('.')).toStdString(), Units{unit});
    return v && std::isfinite(*v) && *v > 0.0 ? v : std::nullopt;
}

std::optional<Bend> bend(const QString& text, UnitSystem unit) {
    static const QRegularExpression times(QStringLiteral("^\\s*([\\d.,]+)\\s*[x×]\\s*D?\\s*$"), QRegularExpression::CaseInsensitiveOption);
    if (const auto m = times.match(text); m.hasMatch()) {
        const auto v = number(m.captured(1));
        return v && *v > 0.0 ? std::optional(Bend{*v, true}) : std::nullopt;
    }
    const auto v = length(text, unit);
    return v ? std::optional(Bend{*v, false}) : std::nullopt;
}

// --- reading and writing tables ---

// One line of a table with its cells by column.
class Row {
public:
    Row(const QHash<QString, int>& columns, const QHash<QString, QString>& units, const QStringList& cells, int line)
        : m_columns(columns), m_units(units), m_cells(cells), m_line(line) {}

    QString text(const char* column) const { return m_cells.value(m_columns.value(QLatin1String(column), -1)).trimmed(); }

    // What `read` makes of a cell; nothing when it is empty. Refuses what cannot be read.
    template <class F> auto get(const char* column, F&& read) const -> decltype(read(QString())) {
        const QString cell = text(column);
        if (cell.isEmpty()) {
            return std::nullopt;
        }
        auto value = read(cell);
        if (!value) {
            wrong(column, cell);
        }
        return value;
    }
    std::optional<double> number(const char* column, bool aboveZero = true) const {
        return get(column, [&](const QString& cell) {
            const auto v = electrical::number(cell);
            return v && (!aboveZero || *v > 0.0) ? v : std::nullopt;
        });
    }
    UnitSystem unit(const char* column) const {
        return units::systemFromName(m_units.value(QLatin1String(column)).toStdString()).value_or(UnitSystem::Millimetre);
    }
    [[noreturn]] void wrong(const char* column, const QString& cell) const {
        refuse(tr("Line %1: \"%2\" cannot be read as \"%3\"").arg(QString::number(m_line), cell, QLatin1String(column)));
    }
    [[noreturn]] void wrong(const QString& why) const { refuse(tr("Line %1: %2").arg(QString::number(m_line), why)); }

private:
    const QHash<QString, int>& m_columns;
    const QHash<QString, QString>& m_units;
    const QStringList& m_cells;
    int m_line; // counted without empty lines
};

// Calls read(row) for every line below the one with the names of the columns.
template <class F> void eachRow(const QByteArray& csv, std::initializer_list<const char*> needed, F&& read) {
    const auto table = doc::csv::read(csv);
    if (!table) {
        refuse(tr("The quotes in the table do not match up"));
    }
    if (table->rows.isEmpty()) {
        refuse(tr("The table is empty"));
    }
    static const QRegularExpression named(QStringLiteral("^\\s*(.*?)\\s*(?:\\((.*)\\))?\\s*$"));
    // Units other than these would be read as if they were ours.
    static const QHash<QString, QStringList> known{{QStringLiteral("resistance"), {QStringLiteral("ohm/km"), QStringLiteral("Ω/km")}},
                                                   {QStringLiteral("mass"), {QStringLiteral("kg/km"), QStringLiteral("g/m")}},
                                                   {QStringLiteral("voltage"), {QStringLiteral("V")}},
                                                   {QStringLiteral("coldest"), {QStringLiteral("°C"), QStringLiteral("C")}},
                                                   {QStringLiteral("hottest"), {QStringLiteral("°C"), QStringLiteral("C")}}};
    QHash<QString, int> columns;
    QHash<QString, QString> columnUnits;
    const QStringList& header = table->rows.front();
    for (int i = 0; i < header.size(); ++i) {
        const auto m = named.match(header[i]);
        const QString name = m.captured(1).toLower(), unit = m.captured(2).trimmed();
        if (columns.contains(name) && !name.isEmpty()) {
            refuse(tr("The column \"%1\" is there twice").arg(m.captured(1)));
        }
        const bool isLength = name == QLatin1String("diameter") || name == QLatin1String("core diameter") || name.endsWith(QLatin1String("bend"));
        if (!unit.isEmpty() && (known.contains(name) ? !known[name].contains(unit) : isLength && !units::systemFromName(unit.toStdString()))) {
            refuse(tr("The column \"%1\" is in %2, which cannot be read").arg(m.captured(1), unit));
        }
        columns.insert(name, i);
        columnUnits.insert(name, unit);
    }
    for (const char* name : needed) {
        if (!columns.contains(QLatin1String(name))) {
            refuse(tr("The table has no column \"%1\"").arg(QLatin1String(name)));
        }
    }
    std::set<QString> names;
    for (int i = 1; i < table->rows.size(); ++i) {
        const Row row(columns, columnUnits, table->rows[i], i + 1);
        if (table->rows[i].size() > header.size()) {
            row.wrong(tr("more cells than columns; one with a comma in it needs quotes"));
        }
        read(row);
    }
}

// The columns wires and cables have in common.
void readSheet(const Row& row, SheetData& t, std::set<QString>& names) {
    t.name = row.text("name");
    if (t.name.isEmpty()) {
        row.wrong(tr("the name is missing"));
    }
    if (!names.insert(t.name).second) {
        row.wrong(tr("\"%1\" is there twice").arg(t.name));
    }
    t.diameter = row.get("diameter", [&](const QString& s) { return length(s, row.unit("diameter")); });
    t.fixedBend = row.get("fixed bend", [&](const QString& s) { return bend(s, row.unit("fixed bend")); });
    t.movingBend = row.get("moving bend", [&](const QString& s) { return bend(s, row.unit("moving bend")); });
    t.mass = row.number("mass");
    t.voltage = row.number("voltage");
    t.coldest = row.number("coldest", false);
    t.hottest = row.number("hottest", false);
    t.source = row.text("source");
}
const QStringList kSheetColumns{QStringLiteral("Fixed bend"),  QStringLiteral("Moving bend"),  QStringLiteral("Mass (kg/km)"),
                                QStringLiteral("Voltage (V)"), QStringLiteral("Coldest (°C)"), QStringLiteral("Hottest (°C)"),
                                QStringLiteral("Source")};

QString cell(const std::optional<double>& v) { return v ? shown(*v) : QString(); }
QString cell(const std::optional<Bend>& b) {
    return !b ? QString() : b->diameters ? shown(b->value) + QLatin1Char('x') : shown(b->value) + QStringLiteral(" mm");
}
QString cell(const std::optional<WireColour>& c) { return c ? codeOf(*c) : QString(); }
QString cell(Shield s) { return QLatin1String(kShields[static_cast<size_t>(s)]); }
QStringList sheetCells(const SheetData& t) {
    return {cell(t.fixedBend), cell(t.movingBend), cell(t.mass), cell(t.voltage), cell(t.coldest), cell(t.hottest), t.source};
}

QByteArray written(const QList<QStringList>& rows) {
    QString out;
    for (const QStringList& row : rows) {
        out += doc::csv::line(row) + QStringLiteral("\r\n");
    }
    return "\xEF\xBB\xBF" + out.toUtf8(); // the mark makes spreadsheets read it as UTF-8
}

// "3 x 2.5 mm² + 4 x 2 x 0.25 mm²"
std::optional<QList<Core>> coresFrom(const QString& text) {
    static const QRegularExpression term(QStringLiteral("^\\s*(\\d{1,4})\\s*[x×G]\\s*(?:(\\d{1,2})\\s*[x×]\\s*)?(\\S.*)$"), QRegularExpression::CaseInsensitiveOption);
    QList<Core> cores;
    int twist = 0;
    for (const QString& part : text.split(QLatin1Char('+'))) {
        const auto m = term.match(part);
        const auto size = m.hasMatch() ? wireSize(m.captured(3)) : std::nullopt;
        const int times = m.captured(1).toInt(), together = m.captured(2).isEmpty() ? 1 : m.captured(2).toInt();
        if (!size || times < 1 || together < 1 || cores.size() + times * together > 2000) {
            return std::nullopt;
        }
        for (int i = 0; i < times; ++i) {
            twist += together > 1;
            for (int k = 0; k < together; ++k) {
                Core core;
                core.wire.size = *size;
                core.twist = together > 1 ? twist : 0;
                cores << core;
            }
        }
    }
    return cores;
}

QString coresText(const QList<Core>& cores) {
    struct Term {
        int times, together;
        WireSize size;
    };
    QList<Term> terms;
    for (qsizetype i = 0; i < cores.size();) {
        qsizetype end = i + 1;
        while (cores[i].twist != 0 && end < cores.size() && cores[end].twist == cores[i].twist) {
            ++end;
        }
        const int together = static_cast<int>(end - i);
        if (!terms.isEmpty() && terms.back().together == together && terms.back().size == cores[i].wire.size) {
            ++terms.back().times;
        } else {
            terms << Term{1, together, cores[i].wire.size};
        }
        i = end;
    }
    QStringList out;
    for (const Term& t : terms) {
        out << (t.together > 1 ? QStringLiteral("%1 x %2 x %3").arg(t.times).arg(t.together).arg(textOf(t.size))
                               : QStringLiteral("%1 x %2").arg(t.times).arg(textOf(t.size)));
    }
    return out.join(QStringLiteral(" + "));
}

// One entry for each core, or one that all of them share.
template <class F> void spreadOver(const Row& row, const char* column, QList<Core>& cores, F&& set) {
    static const QRegularExpression blank(QStringLiteral("\\s+"));
    const QStringList entries = row.text(column).split(blank, Qt::SkipEmptyParts);
    if (entries.isEmpty()) {
        return;
    }
    if (entries.size() != 1 && entries.size() != cores.size()) {
        row.wrong(tr("%1 cores, but %2 in \"%3\"").arg(QString::number(cores.size()), QString::number(entries.size()), QLatin1String(column)));
    }
    for (qsizetype i = 0; i < cores.size(); ++i) {
        const QString& entry = entries[entries.size() == 1 ? 0 : i];
        if (entry != QLatin1String("-") && !set(cores[i], entry)) {
            row.wrong(column, entry);
        }
    }
}
QString gathered(QStringList entries) {
    for (QString& e : entries) {
        e = e.isEmpty() ? QStringLiteral("-") : e;
    }
    const bool same = std::ranges::all_of(entries, [&](const QString& e) { return e == entries.front(); });
    return !same ? entries.join(QLatin1Char(' ')) : entries.isEmpty() || entries.front() == QLatin1String("-") ? QString() : entries.front();
}

// --- checks ---

void sheetFaults(const SheetData& t, double copper, QStringList& faults) {
    const auto say = [&](const QString& what) { faults << QStringLiteral("%1: %2").arg(t.name, what); };
    if (t.name.trimmed().isEmpty()) {
        faults << tr("A type without a name");
    }
    for (const auto& [radius, what] : {std::pair(t.fixedBend, tr("the bend for a fixed cable")), std::pair(t.movingBend, tr("the bend for a moving cable"))}) {
        if (radius && (radius->diameters || t.diameter) && radius->mm(t.diameter.value_or(1.0)) < t.diameter.value_or(1.0)) {
            say(tr("%1 is tighter than the cable is thick").arg(what));
        }
    }
    if (t.fixedBend && t.movingBend && t.fixedBend->diameters == t.movingBend->diameters && t.movingBend->value < t.fixedBend->value) {
        say(tr("it may be bent tighter when it moves than when it is laid still"));
    }
    // Copper weighs 8.89 g/cm³; sizes are named after the resistance, so the real cross-section may be a little smaller.
    if (t.mass && *t.mass < 0.85 * 8.89 * copper) {
        say(tr("it weighs less than its copper"));
    }
    if (t.coldest && t.hottest && *t.coldest >= *t.hottest) {
        say(tr("the lowest temperature is not below the highest"));
    }
}

bool validSize(const WireSize& s) {
    return s.unit == WireSize::Unit::Awg ? s.value >= -3 && s.value <= 56 && s.value == std::floor(s.value) : s.value > 0 && s.value <= 5000;
}

} // namespace

// --- colours ---

QString codeOf(const WireColour& c) {
    const QString main = QLatin1String(kCodes[static_cast<size_t>(c.main)]);
    return c.second ? main + QLatin1String(kCodes[static_cast<size_t>(*c.second)]) : main;
}

QString nameOf(const WireColour& c) {
    return c.second ? QStringLiteral("%1/%2").arg(shownName(c.main), shownName(*c.second).toLower()) : shownName(c.main);
}

std::optional<WireColour> wireColour(const QString& text) {
    static const QRegularExpression between(QStringLiteral("\\s*[/\\-\\s]\\s*(?:and\\s+)?"));
    const QStringList words = text.trimmed().split(between, Qt::SkipEmptyParts);
    if (words.size() == 1) {
        if (const auto one = oneColour(words[0])) {
            return WireColour{*one, {}};
        }
        if (words[0].size() != 4) {
            return std::nullopt;
        }
    } else if (words.size() != 2) {
        return std::nullopt;
    }
    const auto main = oneColour(words.size() == 2 ? words[0] : words[0].left(2));
    const auto second = oneColour(words.size() == 2 ? words[1] : words[0].right(2));
    return main && second ? std::optional(WireColour{*main, second}) : std::nullopt;
}

unsigned rgbOf(Colour colour) { return kShown[static_cast<size_t>(colour)]; }

// --- sizes ---

double WireSize::copperDiameter() const {
    return unit == Unit::Awg ? 0.127 * std::pow(92.0, (36.0 - value) / 39.0) : std::sqrt(4.0 * value / std::numbers::pi);
}
double WireSize::mm2() const {
    return unit == Unit::Mm2 ? value : 0.25 * std::numbers::pi * copperDiameter() * copperDiameter();
}
double WireSize::awg() const { return unit == Unit::Awg ? value : 36.0 - 39.0 * std::log(copperDiameter() / 0.127) / std::log(92.0); }

QString textOf(const WireSize& size) {
    if (size.unit == WireSize::Unit::Mm2) {
        return shown(size.value) + QStringLiteral(" mm²");
    }
    return size.value > 0 ? shown(size.value) + QStringLiteral(" AWG") : shown(1 - size.value) + QStringLiteral("/0 AWG");
}

std::optional<WireSize> wireSize(const QString& text) {
    static const QRegularExpression gauge(QStringLiteral("^\\s*(?:AWG\\s*#?\\s*(\\d+)(/0)?|#?(\\d+)(/0)?\\s*(?:AWG|ga))\\s*$|^\\s*([1-4])/0\\s*$"),
                                          QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression area(QStringLiteral("^\\s*([\\d.,]+)\\s*(?:mm²|mm2|mm\\^2|mmq|qmm|sqmm)?\\s*$"), QRegularExpression::CaseInsensitiveOption);
    WireSize size;
    if (const auto m = gauge.match(text); m.hasMatch()) {
        size.unit = WireSize::Unit::Awg;
        const QString digits = m.captured(1) + m.captured(3) + m.captured(5);
        const bool aught = !m.captured(2).isEmpty() || !m.captured(4).isEmpty() || !m.captured(5).isEmpty();
        size.value = aught ? 1 - digits.toInt() : digits.toInt();
        if (aught && digits.toInt() < 1) {
            return std::nullopt;
        }
    } else if (const auto a = area.match(text); a.hasMatch()) {
        size.value = number(a.captured(1)).value_or(0.0);
    }
    return validSize(size) ? std::optional(size) : std::nullopt;
}

// --- wires and cables ---

QStringList faultsOf(const WireType& t) {
    QStringList faults;
    if (!validSize(t.size)) {
        faults << tr("%1: the size is missing").arg(t.name);
        return faults;
    }
    if (t.diameter && *t.diameter <= t.size.copperDiameter()) {
        faults << tr("%1: the copper alone is thicker than the wire").arg(t.name);
    }
    // Pure copper has 17.241 ohm for a km of 1 mm² at 20 °C (the annealed copper of IEC 60028).
    if (t.resistance && (*t.resistance < 0.9 * 17.241 / t.size.mm2() || *t.resistance > 2 * 17.241 / t.size.mm2())) {
        faults << tr("%1: the resistance does not go with copper of this size").arg(t.name);
    }
    sheetFaults(t, t.size.mm2(), faults);
    return faults;
}

QStringList faultsOf(const CableType& t) {
    QStringList faults;
    if (t.cores.isEmpty()) {
        faults << tr("%1: it has no cores").arg(t.name);
        return faults;
    }
    double copper = 0.0, taken = 0.0; // both in mm²
    std::set<QString> numbers;
    std::set<int> twists;
    for (qsizetype i = 0; i < t.cores.size(); ++i) {
        const Core& c = t.cores[i];
        if (!validSize(c.wire.size)) {
            faults << tr("%1: core %2 has no size").arg(t.name).arg(i + 1);
            continue;
        }
        const double thick = c.wire.diameter.value_or(c.wire.size.copperDiameter());
        copper += c.wire.size.mm2();
        taken += 0.25 * std::numbers::pi * thick * thick;
        if (thick < c.wire.size.copperDiameter()) {
            faults << tr("%1: the copper of core %2 is thicker than the core").arg(t.name).arg(i + 1);
        }
        if (!c.number.isEmpty() && !numbers.insert(c.number).second) {
            faults << tr("%1: two cores have the number %2").arg(t.name, c.number);
        }
        if (c.twist != 0 && (i == 0 || t.cores[i - 1].twist != c.twist) && !twists.insert(c.twist).second) {
            faults << tr("%1: the cores of a pair must follow each other").arg(t.name);
        }
    }
    if (t.diameter && 0.25 * std::numbers::pi * *t.diameter * *t.diameter <= taken) {
        faults << tr("%1: the cores do not fit into the cable").arg(t.name);
    }
    if (t.twistShield != Shield::None && twists.empty()) {
        faults << tr("%1: a shield around each pair, but no pairs").arg(t.name);
    }
    if (t.drain && t.shield == Shield::None && t.twistShield == Shield::None) {
        faults << tr("%1: a drain wire, but no shield").arg(t.name);
    }
    sheetFaults(t, copper, faults);
    return faults;
}

// --- tables ---

const WireType* WireLibrary::wire(const QString& name) const {
    const auto it = std::ranges::find(wires, name, &WireType::name);
    return it == wires.end() ? nullptr : &*it;
}
const CableType* WireLibrary::cable(const QString& name) const {
    const auto it = std::ranges::find(cables, name, &CableType::name);
    return it == cables.end() ? nullptr : &*it;
}
void WireLibrary::add(const WireLibrary& own) {
    const auto merge = [](auto& ours, const auto& theirs) {
        QHash<QString, qsizetype> at;
        for (qsizetype i = 0; i < ours.size(); ++i) {
            at.insert(ours[i].name, i);
        }
        for (const auto& t : theirs) {
            if (const auto it = at.constFind(t.name); it != at.constEnd()) {
                ours[*it] = t;
            } else {
                at.insert(t.name, ours.size());
                ours << t;
            }
        }
    };
    merge(wires, own.wires);
    merge(cables, own.cables);
}

QByteArray wiresCsv(const QList<WireType>& types) {
    QList<QStringList> rows{QStringList{QStringLiteral("Name"), QStringLiteral("Size"), QStringLiteral("Diameter (mm)"), QStringLiteral("Colour"),
                                        QStringLiteral("Resistance (ohm/km)")} + kSheetColumns};
    for (const WireType& t : types) {
        rows << QStringList{t.name, textOf(t.size), cell(t.diameter), cell(t.colour), cell(t.resistance)} + sheetCells(t);
    }
    return written(rows);
}

QList<WireType> wiresFrom(const QByteArray& csv) {
    QList<WireType> types;
    std::set<QString> names;
    eachRow(csv, {"name", "size"}, [&](const Row& row) {
        WireType t;
        readSheet(row, t, names);
        const auto size = row.get("size", wireSize);
        if (!size) {
            row.wrong(tr("the size is missing"));
        }
        t.size = *size;
        t.colour = row.get("colour", wireColour);
        t.resistance = row.number("resistance");
        types << t;
    });
    return types;
}

QByteArray cablesCsv(const QList<CableType>& types) {
    QList<QStringList> rows{QStringList{QStringLiteral("Name"), QStringLiteral("Cores"), QStringLiteral("Colours"), QStringLiteral("Numbers"),
                                        QStringLiteral("Core diameter (mm)"), QStringLiteral("Shield"), QStringLiteral("Pair shield"),
                                        QStringLiteral("Drain"), QStringLiteral("Jacket"), QStringLiteral("Diameter (mm)")} + kSheetColumns};
    for (const CableType& t : types) {
        QStringList colours, numbers, diameters;
        for (const Core& c : t.cores) {
            colours << cell(c.wire.colour);
            numbers << c.number;
            diameters << cell(c.wire.diameter);
        }
        rows << QStringList{t.name, coresText(t.cores), gathered(colours), gathered(numbers), gathered(diameters), cell(t.shield),
                            cell(t.twistShield), t.drain ? textOf(*t.drain) : QString(), cell(t.jacket), cell(t.diameter)} + sheetCells(t);
    }
    return written(rows);
}

QList<CableType> cablesFrom(const QByteArray& csv) {
    QList<CableType> types;
    std::set<QString> names;
    const auto shield = [](const QString& s) { return among<Shield>(kShields, s); };
    eachRow(csv, {"name", "cores"}, [&](const Row& row) {
        CableType t;
        readSheet(row, t, names);
        t.cores = row.get("cores", coresFrom).value_or(QList<Core>());
        if (t.cores.isEmpty()) {
            row.wrong(tr("the cores are missing"));
        }
        spreadOver(row, "colours", t.cores, [](Core& c, const QString& s) { return (c.wire.colour = wireColour(s)).has_value(); });
        spreadOver(row, "numbers", t.cores, [](Core& c, const QString& s) { return !(c.number = s).isEmpty(); });
        spreadOver(row, "core diameter", t.cores,
                   [&](Core& c, const QString& s) { return (c.wire.diameter = length(s, row.unit("core diameter"))).has_value(); });
        t.shield = row.get("shield", shield).value_or(Shield::None);
        t.twistShield = row.get("pair shield", shield).value_or(Shield::None);
        t.drain = row.get("drain", wireSize);
        t.jacket = row.get("jacket", wireColour);
        types << t;
    });
    return types;
}

const WireLibrary& standardWires() {
    static const WireLibrary library = [] {
        const auto load = [](const char* name) {
            QFile file{QLatin1String(name)};
            if (!file.open(QIODevice::ReadOnly)) {
                throw std::runtime_error(std::string(name) + " is missing");
            }
            return file.readAll();
        };
        return WireLibrary{wiresFrom(load(":/electrical/wires.csv")), cablesFrom(load(":/electrical/cables.csv"))};
    }();
    return library;
}

// --- colour rules ---

QString keyOf(CircuitKind kind) { return QLatin1String(kKinds[static_cast<size_t>(kind)]); }
QString nameOf(CircuitKind kind) {
    switch (kind) {
    case CircuitKind::Supply: return tr("Supply");
    case CircuitKind::Ground: return tr("Ground");
    case CircuitKind::Signal: return tr("Signal");
    case CircuitKind::Phase1: return tr("Phase 1");
    case CircuitKind::Phase2: return tr("Phase 2");
    case CircuitKind::Phase3: return tr("Phase 3");
    case CircuitKind::Neutral: return tr("Neutral");
    case CircuitKind::ProtectiveEarth: return tr("Protective earth");
    case CircuitKind::ControlAc: return tr("Control, alternating current");
    case CircuitKind::ControlDc: break;
    }
    return tr("Control, direct current");
}
std::optional<CircuitKind> circuitKind(const QString& key) { return among<CircuitKind>(kKinds, key.trimmed()); }

std::optional<WireColour> ColourRules::colourOf(CircuitKind kind) const {
    const auto it = colours.find(kind);
    return it == colours.end() ? std::nullopt : std::optional(it->second);
}

const QList<ColourRules>& colourPresets() {
    using enum CircuitKind;
    const auto one = [](Colour c) { return WireColour{c, {}}; };
    static const QList<ColourRules> presets{
        {tr("Mains, Europe and United Kingdom"),
         tr("The core colours of HD 308 S2, with the phases in the order of BS 7671."),
         {{Phase1, one(Colour::Brown)}, {Phase2, one(Colour::Black)}, {Phase3, one(Colour::Grey)}, {Neutral, one(Colour::Blue)}, {ProtectiveEarth, kGreenYellow}}},
        {tr("Mains, United States (120/208 V)"),
         tr("White for neutral and green for earth follow NFPA 70, 200.6 and 250.119. Black, red and blue for the phases are custom, not a rule."),
         {{Phase1, one(Colour::Black)}, {Phase2, one(Colour::Red)}, {Phase3, one(Colour::Blue)}, {Neutral, one(Colour::White)}, {ProtectiveEarth, one(Colour::Green)}}},
        {tr("Machines"),
         tr("The colours IEC 60204-1 recommends for wires inside a machine's cabinet (13.2.4)."),
         {{Phase1, one(Colour::Black)}, {Phase2, one(Colour::Black)}, {Phase3, one(Colour::Black)}, {Neutral, one(Colour::Blue)}, {ProtectiveEarth, kGreenYellow},
          {ControlAc, one(Colour::Red)}, {ControlDc, one(Colour::Blue)}}},
        {tr("Electronics, red and black"),
         tr("Custom in electronics, not a rule; white for signals is our choice."),
         {{Supply, one(Colour::Red)}, {Ground, one(Colour::Black)}, {Signal, one(Colour::White)}}}};
    return presets;
}

QByteArray colourRulesCsv(const ColourRules& rules) {
    QList<QStringList> rows{{QStringLiteral("Circuit"), QStringLiteral("Colour")}};
    for (const auto& [kind, colour] : rules.colours) {
        rows << QStringList{keyOf(kind), codeOf(colour)};
    }
    return written(rows);
}

ColourRules colourRulesFrom(const QByteArray& csv) {
    ColourRules rules;
    eachRow(csv, {"circuit", "colour"}, [&](const Row& row) {
        const auto kind = row.get("circuit", circuitKind);
        const auto colour = row.get("colour", wireColour);
        if (!kind || !colour) {
            row.wrong(tr("the kind of circuit or its colour is missing"));
        }
        if (!rules.colours.emplace(*kind, *colour).second) {
            row.wrong(tr("\"%1\" is there twice").arg(keyOf(*kind)));
        }
    });
    return rules;
}

} // namespace bl::electrical
