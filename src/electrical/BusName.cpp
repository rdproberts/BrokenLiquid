#include "electrical/BusName.h"

#include <QObject>
#include <QSet>

#include <algorithm>
#include <optional>

namespace bl::electrical {
namespace {

struct Range {
    QString before, after;
    int first = 0, last = 0;
};

std::optional<Range> rangeIn(const QString& name) {
    const auto open = name.indexOf(QLatin1Char('[')), dots = name.indexOf(QLatin1String(".."), open + 1),
               close = name.indexOf(QLatin1Char(']'), dots + 2);
    if (open < 0 || dots <= open || close <= dots) {
        return {};
    }
    bool isFirst = false, isLast = false;
    Range range{name.left(open), name.mid(close + 1), name.mid(open + 1, dots - open - 1).toInt(&isFirst),
                name.mid(dots + 2, close - dots - 2).toInt(&isLast)};
    if (!isFirst || !isLast || range.first < 0 || range.last < 0 || std::abs(range.last - range.first) >= kMostSignals) {
        return {};
    }
    return range;
}

struct List {
    QString stem;
    QStringList items;
};

// A list in braces that is all of `name`.
std::optional<List> listIn(const QString& name) {
    const auto open = name.indexOf(QLatin1Char('{'));
    if (open < 0 || !name.endsWith(QLatin1Char('}')) || name.indexOf(QLatin1Char('}')) != name.size() - 1 ||
        name.lastIndexOf(QLatin1Char('{')) != open) {
        return {};
    }
    List list{name.left(open).trimmed(), {}};
    QString inside = name.mid(open + 1, name.size() - open - 2);
    list.items = inside.replace(QLatin1Char(','), QLatin1Char(' ')).simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    return list.items.isEmpty() ? std::nullopt : std::optional(list);
}

// What stands between the commas outside braces.
QStringList partsOf(const QString& name) {
    QStringList parts;
    QString part;
    for (qsizetype i = 0; i < name.size(); ++i) {
        const QChar c = name[i];
        if (c == QLatin1Char('{')) { // a list as a whole, when it ends
            const auto close = name.indexOf(QLatin1Char('}'), i), again = name.indexOf(QLatin1Char('{'), i + 1);
            if (close > 0 && (again < 0 || again > close)) {
                part += name.mid(i, close - i + 1);
                i = close;
                continue;
            }
        }
        if (c == QLatin1Char(',')) {
            parts << part.trimmed();
            part.clear();
        } else {
            part += c;
        }
    }
    parts << part.trimmed();
    parts.removeAll(QString());
    return parts;
}

void add(QStringList& all, const QString& name) {
    const auto range = rangeIn(name);
    if (!range) {
        all << name;
        return;
    }
    for (int i = range->first; all.size() <= kMostSignals; i += range->first < range->last ? 1 : -1) {
        all << range->before + QString::number(i) + range->after;
        if (i == range->last) {
            break;
        }
    }
}

// One more than may be in it, when there are too many.
QStringList allSignals(const QString& name) {
    QStringList all;
    for (const QString& part : partsOf(name)) {
        if (const auto list = listIn(part)) {
            for (const QString& item : list->items) {
                const auto from = all.size();
                add(all, item);
                if (!list->stem.isEmpty()) {
                    for (auto i = from; i < all.size(); ++i) {
                        all[i] = list->stem + QLatin1Char('.') + all[i];
                    }
                }
            }
        } else {
            add(all, part);
        }
        if (all.size() > kMostSignals) {
            break;
        }
    }
    return all;
}

bool hasMarks(const QString& name) {
    return std::ranges::any_of(name, [](QChar c) { return QStringLiteral("[]{}").contains(c); });
}

// The last number in a name, so that D0_N and D1_N are a range too.
std::optional<Range> numbered(const QString& name) {
    auto end = name.size();
    while (end > 0 && !(name[end - 1] >= QLatin1Char('0') && name[end - 1] <= QLatin1Char('9'))) {
        --end;
    }
    auto begin = end;
    while (begin > 0 && name[begin - 1] >= QLatin1Char('0') && name[begin - 1] <= QLatin1Char('9')) {
        --begin;
    }
    const QString digits = name.mid(begin, end - begin);
    bool good = false;
    const int number = digits.toInt(&good);
    if (!good || QString::number(number) != digits || hasMarks(name)) { // "007" would come back as 7
        return {};
    }
    return Range{name.left(begin), name.mid(end), number, number};
}

QStringList shortened(const QStringList& names) {
    QStringList out;
    for (qsizetype i = 0; i < names.size();) {
        const auto start = numbered(names[i]);
        qsizetype count = 1;
        int step = 0;
        while (start && i + count < names.size()) {
            const auto next = numbered(names[i + count]);
            const int by = next ? next->first - (start->first + (count - 1) * step) : 0;
            if (!next || next->before != start->before || next->after != start->after || std::abs(by) != 1 || (step && by != step)) {
                break;
            }
            step = by;
            ++count;
        }
        if (count > 1) {
            out << QStringLiteral("%1[%2..%3]%4").arg(start->before).arg(start->first).arg(start->first + (count - 1) * step).arg(start->after);
        } else {
            out << names[i];
        }
        i += count;
    }
    return out;
}

} // namespace

// Most names are of one signal: nothing in them asks for more.
static bool isPlain(const QString& name) {
    return std::ranges::none_of(name, [](QChar c) { return c == QLatin1Char('[') || c == QLatin1Char('{') || c == QLatin1Char(','); });
}

QStringList signalsOf(const QString& name) {
    if (isPlain(name)) {
        const QString one = name.trimmed();
        return one.isEmpty() ? QStringList() : QStringList{one};
    }
    return allSignals(name).mid(0, kMostSignals);
}

bool isBus(const QString& name) { return !isPlain(name) && signalsOf(name) != QStringList{name.trimmed()}; }

QString faultOf(const QString& name) {
    const QStringList all = allSignals(name);
    for (const QString& one : all) {
        if (hasMarks(one)) {
            return QObject::tr("%1 is the name of one net. A bus is written D[0..7], D[7..0] or I2C{SDA SCL}.").arg(one);
        }
    }
    if (all.size() > kMostSignals) {
        return QObject::tr("A bus has at most %1 signals: the rest of %2 is left out.").arg(kMostSignals).arg(name.trimmed());
    }
    QSet<QString> seen;
    for (const QString& one : all) {
        if (seen.contains(one)) {
            return QObject::tr("%1 is in %2 twice.").arg(one, name.trimmed());
        }
        seen.insert(one);
    }
    return {};
}

QString busNameFor(const QStringList& names) {
    QStringList parts;
    for (qsizetype i = 0; i < names.size();) {
        // Several that carry one name in front go into its list.
        const auto stemOf = [&](qsizetype k) {
            const auto point = k < names.size() ? names[k].indexOf(QLatin1Char('.')) : -1;
            const QString rest = point > 0 ? names[k].mid(point + 1) : QString();
            const bool usable = !rest.isEmpty() && !hasMarks(names[k]) && !rest.contains(QLatin1Char(' ')) && !rest.contains(QLatin1Char(','));
            return usable ? names[k].left(point) : QString();
        };
        const QString stem = stemOf(i);
        qsizetype end = i + 1;
        while (!stem.isEmpty() && stemOf(end) == stem) {
            ++end;
        }
        if (end - i > 1) {
            QStringList inside;
            for (auto k = i; k < end; ++k) {
                inside << names[k].mid(stem.size() + 1);
            }
            parts << stem + QLatin1Char('{') + shortened(inside).join(QLatin1Char(' ')) + QLatin1Char('}');
            i = end;
            continue;
        }
        end = i;
        while (end < names.size() && (end == i || stemOf(end).isEmpty() || stemOf(end) != stemOf(end + 1))) {
            ++end;
        }
        parts << shortened(names.mid(i, end - i));
        i = end;
    }
    QString name = parts.join(QLatin1Char(','));
    if (names.size() == 1) { // or it would be a wire's name
        name = QLatin1Char('{') + names.front() + QLatin1Char('}');
    }
    return signalsOf(name) == names ? name : names.join(QLatin1Char(','));
}

QString withStem(const QString& bus, const QString& stem) {
    const QStringList parts = partsOf(bus);
    if (parts.size() != 1) {
        return {};
    }
    if (const auto list = listIn(parts.front())) {
        return stem + parts.front().mid(parts.front().indexOf(QLatin1Char('{')));
    }
    if (rangeIn(parts.front())) {
        return stem + parts.front().mid(parts.front().indexOf(QLatin1Char('[')));
    }
    return {};
}

QString withStems(const QString& bus, const std::function<QString(const QString& stem, bool list)>& stem) {
    const auto ranged = [&](const QString& name) {
        const auto range = rangeIn(name);
        return range ? stem(range->before, false) + name.mid(range->before.size()) : name;
    };
    QStringList parts = partsOf(bus);
    for (QString& part : parts) {
        const auto list = listIn(part);
        if (!list) {
            part = ranged(part);
        } else if (!list->stem.isEmpty()) {
            part = stem(list->stem, true) + part.mid(part.indexOf(QLatin1Char('{')));
        } else {
            QStringList items;
            for (const QString& item : list->items) {
                items << ranged(item);
            }
            part = QLatin1Char('{') + items.join(QLatin1Char(' ')) + QLatin1Char('}');
        }
    }
    return parts.join(QLatin1Char(','));
}

} // namespace bl::electrical
