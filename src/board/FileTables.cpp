#include "board/FileTables.h"

#include "board/Lengths.h"
#include "board/PartsList.h"
#include "board/Taken.h"
#include "doc/Csv.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <set>

namespace bl::board {
namespace {

enum Heading { kReference, kX, kY, kAngle, kSide, kQuantity, kValueText, kNotFitted, kHeadings };

// "Mid X (mm)" is "midxmm".
QString lettersOf(const QString& text) {
    QString out;
    for (const QChar c : text.toLower()) {
        if (c.isLetter()) {
            out += c;
        }
    }
    return out;
}

std::optional<Heading> headingOf(QString text) {
    text = lettersOf(text);
    for (const char* unit : {"mm", "mil", "mils", "inch"}) {
        if (text.size() > 3 && text.endsWith(QLatin1String(unit)) && (text.contains(QLatin1Char('x')) || text.contains(QLatin1Char('y')))) {
            text.chop(static_cast<qsizetype>(qstrlen(unit)));
            break;
        }
    }
    static const QHash<QString, Heading> known{
        {"reference", kReference}, {"references", kReference}, {"ref", kReference}, {"refs", kReference}, {"refdes", kReference},
        {"designator", kReference}, {"designators", kReference}, {"partreference", kReference},
        {"x", kX}, {"xmm", kX}, {"midx", kX}, {"posx", kX}, {"centerx", kX}, {"centrex", kX}, {"xpos", kX},
        {"y", kY}, {"ymm", kY}, {"midy", kY}, {"posy", kY}, {"centery", kY}, {"centrey", kY}, {"ypos", kY},
        {"angle", kAngle}, {"rotation", kAngle}, {"rot", kAngle}, {"orientation", kAngle},
        {"side", kSide}, {"layer", kSide}, {"boardside", kSide},
        {"quantity", kQuantity}, {"qty", kQuantity}, {"count", kQuantity},
        {"value", kValueText}, {"val", kValueText},
        {"donotfit", kNotFitted}, {"dnf", kNotFitted}, {"dnp", kNotFitted}, {"donotplace", kNotFitted}, {"donotpopulate", kNotFitted}};
    if (const auto it = known.constFind(text); it != known.cend()) {
        return *it;
    }
    // The list this program writes has its titles in the language of the program.
    for (const auto& [key, heading] : {std::pair(column::kReferences, kReference), {column::kQuantity, kQuantity}, {column::kValue, kValueText}, {column::kDoNotFit, kNotFitted}}) {
        if (text == lettersOf(titleOf(key))) {
            return heading;
        }
    }
    return std::nullopt;
}

struct Sheet {
    QList<QStringList> rows; // without the headings
    std::array<int, kHeadings> columns;
    BoardUnit unit = BoardUnit::Millimetre;
    bool has(Heading h) const { return columns[h] >= 0; }
    QString cell(const QStringList& row, Heading h) const {
        QString text = has(h) ? row.value(columns[h]).trimmed() : QString();
        static const QRegularExpression guarded(QStringLiteral("^'[=+\\-@]")); // see doc::csv::inert
        return guarded.match(text).hasMatch() ? text.mid(1) : text;
    }
};

std::optional<Sheet> sheetOf(const QByteArray& bytes) {
    const auto table = doc::csv::read(bytes);
    // Some programs write a few lines about the board first.
    for (qsizetype i = 0; table && i < std::min<qsizetype>(table->rows.size(), 20); ++i) {
        Sheet sheet;
        sheet.columns.fill(-1);
        const QStringList& head = table->rows[i];
        for (int k = 0; k < head.size(); ++k) {
            if (const auto heading = headingOf(head[k]); heading && !sheet.has(*heading)) {
                sheet.columns[*heading] = k;
                if (*heading == kX && lettersOf(head[k]).contains(QLatin1String("mil"))) {
                    sheet.unit = BoardUnit::Mil;
                }
            }
        }
        if (sheet.has(kReference) && ((sheet.has(kX) && sheet.has(kY)) || sheet.has(kQuantity) || sheet.has(kValueText))) {
            sheet.rows = table->rows.mid(i + 1);
            return sheet;
        }
    }
    return std::nullopt;
}

double turnOf(double angle) { // 0 to 180: how far from none
    const double rest = std::fmod(std::abs(angle), 360.0);
    return std::min(rest, 360.0 - rest);
}

std::vector<TableFinding> placementFindings(const Design& design, const Sheet& sheet, std::optional<Point> origin) {
    constexpr Length kNear = 5'000; // tables of others have two or three decimals of a millimetre
    constexpr double kAngleNear = 0.06;
    std::vector<TableFinding> out;
    const auto say = [&](const Placement* p, const QString& text) {
        out.push_back({true, text, p ? std::optional(p->place.at) : std::nullopt, p ? p->id : QUuid()});
    };
    QHash<QString, const Placement*> parts;
    QHash<QUuid, const Component*> components;
    for (const Component& c : design.circuit.components) {
        components.insert(c.id, &c);
    }
    const auto sorted = design.layout.placements.sorted();
    for (const Placement* p : sorted) {
        parts.insert(referenceOf(design, *p), p);
    }
    struct Row {
        const Placement* part;
        QString reference;
        Point at;
        std::optional<double> angle;
        std::optional<bool> bottom;
    };
    std::vector<Row> rows;
    std::set<QString> seen;
    for (const QStringList& cells : sheet.rows) {
        const QString reference = sheet.cell(cells, kReference);
        if (reference.isEmpty()) {
            continue;
        }
        if (!seen.insert(reference).second) {
            say(parts.value(reference), QObject::tr("%1 is in the placement file twice.").arg(reference));
            continue;
        }
        const Placement* p = parts.value(reference);
        if (!p) {
            say(nullptr, QObject::tr("The placement file has a part %1 that is not on the board.").arg(reference));
            continue;
        }
        const auto x = readLength(sheet.cell(cells, kX), sheet.unit), y = readLength(sheet.cell(cells, kY), sheet.unit);
        if (!x || !y) {
            say(p, QObject::tr("The placement file has no readable place for %1.").arg(reference));
            continue;
        }
        Row row{p, reference, {*x, *y}, {}, {}};
        bool number = false;
        if (const double angle = sheet.cell(cells, kAngle).replace(QLatin1Char(','), QLatin1Char('.')).toDouble(&number); number) {
            row.angle = angle;
        } else if (sheet.has(kAngle)) {
            say(p, QObject::tr("The placement file has no readable angle for %1.").arg(reference));
        }
        if (const QString side = sheet.cell(cells, kSide).toLower(); side.startsWith(QLatin1Char('b'))) {
            row.bottom = true;
        } else if (side.startsWith(QLatin1Char('t')) || side.startsWith(QLatin1Char('f'))) {
            row.bottom = false;
        } else if (sheet.has(kSide)) {
            say(p, QObject::tr("The placement file does not say on which side %1 is.").arg(reference));
        }
        rows.push_back(std::move(row));
    }
    if (!origin) { // where most of them agree
        std::map<std::pair<Length, Length>, int> votes;
        int most = 0;
        for (const Row& row : rows) {
            const Point by = row.part->place.at - row.at;
            if (const int n = ++votes[{std::llround(static_cast<double>(by.x) / 10'000), std::llround(static_cast<double>(by.y) / 10'000)}]; n > most) {
                most = n, origin = by;
            }
        }
        const Point own = design.layout.origin;
        if (!origin || most < 2 || (std::abs(origin->x - own.x) <= 2 * kNear && std::abs(origin->y - own.y) <= 2 * kNear)) {
            origin = own;
        }
    }
    // Parts below are turned as seen from above, or as seen by somebody who looks at them. A file has to keep to one of the two.
    const auto isTurned = [&](const Row& row, bool faceOn) {
        return row.angle && turnOf(*row.angle - (faceOn && row.part->place.bottom ? -row.part->place.angle : row.part->place.angle)) > kAngleNear;
    };
    const auto wrong = [&](bool faceOn) { return std::ranges::count_if(rows, [&](const Row& row) { return isTurned(row, faceOn); }); };
    const bool faceOn = wrong(true) < wrong(false);
    for (const Row& row : rows) {
        const Point by = row.at + *origin - row.part->place.at;
        if (std::abs(by.x) > kNear || std::abs(by.y) > kNear) {
            say(row.part, QObject::tr("%1 is %2 away from its place in the placement file.")
                              .arg(row.reference, shown(std::llround(std::hypot(static_cast<double>(by.x), static_cast<double>(by.y))), BoardUnit::Millimetre)));
        }
        if (isTurned(row, faceOn)) {
            say(row.part, QObject::tr("%1 is turned by %2° in the placement file, and by %3° on the board.").arg(row.reference).arg(*row.angle).arg(row.part->place.angle));
        }
        if (row.bottom && *row.bottom != row.part->place.bottom) {
            say(row.part, row.part->place.bottom ? QObject::tr("%1 is on the top in the placement file, and on the bottom of the board.").arg(row.reference)
                                                 : QObject::tr("%1 is on the bottom in the placement file, and on the top of the board.").arg(row.reference));
        }
    }
    for (const Placement* p : sorted) {
        const Component* c = components.value(p->component);
        const QString reference = referenceOf(design, *p);
        const bool fitted = !c || !c->doNotFit;
        if (fitted && p->taken && !seen.contains(reference)) {
            say(p, QObject::tr("%1 is not in the placement file.").arg(reference));
        } else if (!fitted && seen.contains(reference)) {
            say(p, QObject::tr("%1 is in the placement file, and is not to be fitted.").arg(reference));
        }
    }
    return out;
}

// "R1, R2 R4-R6" one by one. What is the name of a part as it stands is left as it is.
QStringList referencesIn(const QString& text, const QHash<QString, int>& known) {
    static const QRegularExpression between(QStringLiteral("[,;\\s]+")), range(QStringLiteral("^([^\\d\\s]*)(\\d+)\\s*(?:-|\\.\\.)\\s*([^\\d\\s]*)(\\d+)$"));
    QStringList out;
    for (const QString& word : text.split(between, Qt::SkipEmptyParts)) {
        const auto match = known.contains(word) ? QRegularExpressionMatch() : range.match(word);
        const int from = match.captured(2).toInt(), to = match.captured(4).toInt();
        if (match.hasMatch() && (match.captured(3).isEmpty() || match.captured(1) == match.captured(3)) && from <= to && to - from < 10'000) {
            for (int i = from; i <= to; ++i) {
                out << match.captured(1) + QString::number(i);
            }
        } else {
            out << word;
        }
    }
    return out;
}

std::vector<TableFinding> partsFindings(const Design& design, const Sheet& sheet) {
    std::vector<TableFinding> out;
    const std::vector<PartsRow> parts = partsOf(design, true, PartsBy::Part);
    QHash<QString, int> known;
    for (std::size_t i = 0; i < parts.size(); ++i) {
        known.insert(parts[i].references.value(0), static_cast<int>(i));
    }
    QHash<QString, const Placement*> places;
    for (const Placement* p : design.layout.placements.sorted()) {
        places.insert(referenceOf(design, *p), p);
    }
    const auto say = [&](const QString& reference, const QString& text) {
        const Placement* p = places.value(reference);
        out.push_back({false, text, p ? std::optional(p->place.at) : std::nullopt, p ? p->id : QUuid()});
    };
    std::set<QString> seen;
    for (const QStringList& cells : sheet.rows) {
        const QStringList references = referencesIn(sheet.cell(cells, kReference), known);
        if (references.isEmpty()) {
            continue;
        }
        bool number = false;
        if (const int count = sheet.cell(cells, kQuantity).toInt(&number); number && count != references.size()) {
            say(references.front(), QObject::tr("The parts list asks for %1 of %2, and names %3 of them.").arg(count).arg(references.front()).arg(references.size()));
        }
        const QString value = sheet.cell(cells, kValueText), mark = sheet.cell(cells, kNotFitted).toLower();
        const bool isLeftOut = !mark.isEmpty() && mark != QLatin1String("no") && mark != QLatin1String("0") && mark != QLatin1String("false");
        for (const QString& reference : references) {
            const auto it = known.constFind(reference);
            if (it == known.cend()) {
                say(reference, QObject::tr("The parts list has a part %1 that the circuit does not have.").arg(reference));
                continue;
            }
            if (!seen.insert(reference).second) {
                say(reference, QObject::tr("%1 is in the parts list twice.").arg(reference));
                continue;
            }
            const PartsRow& part = parts[static_cast<std::size_t>(*it)];
            if (sheet.has(kValueText)) {
                const QString should = cellOf(design, part, column::kValue);
                const auto likely = part.value.quantity;
                if (value != should && electrical::valueOf(value, likely).key() != electrical::valueOf(should, likely).key()) {
                    say(reference, QObject::tr("The parts list has \"%2\" for %1, and the circuit \"%3\".").arg(reference, value, should));
                }
            }
            if (part.fitted && isLeftOut) {
                say(reference, QObject::tr("The parts list says not to fit %1, and the circuit has it fitted.").arg(reference));
            } else if (!part.fitted && !isLeftOut) {
                say(reference, QObject::tr("%1 is in the parts list, and is not to be fitted.").arg(reference));
            }
        }
    }
    for (const PartsRow& part : parts) {
        if (const QString reference = part.references.value(0); part.fitted && !seen.contains(reference)) {
            say(reference, QObject::tr("%1 is not in the parts list.").arg(reference));
        }
    }
    return out;
}

} // namespace

std::optional<std::vector<TableFinding>> tableFindings(const Design& design, const QByteArray& table, std::optional<Point> origin) {
    const auto sheet = sheetOf(table);
    if (!sheet) {
        return std::nullopt;
    }
    return sheet->has(kX) && sheet->has(kY) ? placementFindings(design, *sheet, origin) : partsFindings(design, *sheet);
}

} // namespace bl::board
