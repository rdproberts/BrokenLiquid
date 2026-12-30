#include "electrical/PartValue.h"

#include "core/NameOrder.h"

#include <QHash>
#include <QRegularExpression>

namespace bl::electrical {
namespace {

// Two signs have two forms each in Unicode, which look the same.
QString oneForm(QString text) {
    return text.replace(QChar(0xb5), QChar(0x3bc)).replace(QChar(0x2126), QChar(0x3a9));
}

bool names(const QString& text, Quantity quantity) { // its unit, so that it can be nothing else
    static const QRegularExpression ohm(QStringLiteral("(\\x{3a9}|ohms?|^[\\d.,]*R)\\d*$"), QRegularExpression::CaseInsensitiveOption);
    switch (quantity) {
    case Quantity::Resistance: return ohm.match(text).hasMatch();
    case Quantity::Capacitance: return text.endsWith(u'F');
    case Quantity::Inductance: return text.endsWith(u'H');
    case Quantity::Frequency: return text.endsWith(QLatin1String("Hz"), Qt::CaseInsensitive);
    default: return true; // amountOf asks for it
    }
}

std::optional<double> read(const QString& text, Quantity quantity) {
    const auto amount = amountOf(text, quantity);
    return amount ? std::optional(QString::number(*amount, 'g', 9).toDouble()) : std::nullopt;
}

} // namespace

int PartValue::compare(const PartValue& other) const {
    if (amount.has_value() != other.amount.has_value()) {
        return amount ? -1 : 1;
    }
    if (amount && quantity != other.quantity) {
        return quantity < other.quantity ? -1 : 1;
    }
    if (amount && *amount != *other.amount) {
        return *amount < *other.amount ? -1 : 1;
    }
    return compareNames(rest, other.rest);
}

QString PartValue::key() const {
    return amount ? QStringLiteral("%1 %2 %3").arg(static_cast<int>(quantity)).arg(*amount, 0, 'g', 9).arg(rest) : QStringLiteral("- ") + rest;
}

PartValue valueOf(const QString& text, Quantity likely) {
    const QString all = oneForm(text.simplified());
    static const QRegularExpression apart(QStringLiteral("\\p{L}\\s+\\d")); // "10k 5" is not 10k5
    static const QRegularExpression spaces(QStringLiteral("\\s"));
    // The size is at the beginning, and as long as it can be: "4.7 kΩ 1%" is not 4.7.
    for (qsizetype end = all.size(); end > 0; --end) {
        if (end < all.size()) {
            const QChar c = all.at(end);
            const bool comma = c == u',' && (end + 1 == all.size() || !all.at(end + 1).isDigit());
            if (!comma && c != u' ' && c != u'/' && c != u';' && c != u'@') {
                continue;
            }
        }
        const QString head = all.first(end).trimmed();
        if (apart.match(head).hasMatch()) {
            continue;
        }
        const auto found = [&](Quantity quantity) -> std::optional<PartValue> {
            const auto amount = read(head, quantity);
            if (!amount || (quantity != likely && !names(head, quantity))) {
                return std::nullopt;
            }
            qsizetype from = end;
            while (from < all.size() && QStringLiteral(" ,;/").contains(all.at(from))) {
                ++from;
            }
            return PartValue{quantity, amount, all.sliced(from).remove(spaces)};
        };
        if (likely != Quantity::None) {
            if (const auto value = found(likely)) {
                return *value;
            }
        }
        for (int i = 1; i < kQuantities; ++i) {
            if (const auto value = found(static_cast<Quantity>(i))) {
                return *value;
            }
        }
    }
    return {.rest = all};
}

Quantity quantityOf(const QString& prefix) {
    static const QHash<QString, Quantity> known{
        {"R", Quantity::Resistance},  {"RN", Quantity::Resistance}, {"RP", Quantity::Resistance}, {"RT", Quantity::Resistance},
        {"RV", Quantity::Resistance}, {"VR", Quantity::Resistance}, {"C", Quantity::Capacitance}, {"CP", Quantity::Capacitance},
        {"CV", Quantity::Capacitance}, {"L", Quantity::Inductance}, {"X", Quantity::Frequency},   {"Y", Quantity::Frequency},
        {"F", Quantity::Current},     {"BT", Quantity::Voltage}};
    return known.value(prefix.toUpper(), Quantity::None);
}

} // namespace bl::electrical
