#include "electrical/Quantity.h"

#include <QRegularExpression>

#include <algorithm>
#include <array>
#include <cmath>

namespace bl::electrical {
namespace {

constexpr std::array<std::string_view, kQuantities> kKeys{"", "resistance", "capacitance", "inductance", "frequency", "voltage", "current", "power"};

struct Prefix {
    QChar letter;
    double factor;
};
constexpr std::array kPrefixes{Prefix{u'p', 1e-12}, Prefix{u'n', 1e-9}, Prefix{u'u', 1e-6}, Prefix{u'\u00b5', 1e-6}, Prefix{u'\u03bc', 1e-6},
                               Prefix{u'm', 1e-3},  Prefix{u'k', 1e3},  Prefix{u'K', 1e3},  Prefix{u'M', 1e6},       Prefix{u'G', 1e9}};

// The units a value may end with, in small letters; and the prefixes that make sense.
struct Kind {
    std::array<QStringView, 5> units;
    QStringView prefixes;
};
Kind kindOf(Quantity quantity) {
    switch (quantity) {
    case Quantity::Resistance: return {{u"ohms", u"ohm", u"\u03c9", u"r"}, u"mkKMG"}; // the capital omega's small letter
    case Quantity::Capacitance: return {{u"farad", u"f"}, u"pnu\u00b5\u03bcm"};
    case Quantity::Inductance: return {{u"henry", u"h"}, u"pnu\u00b5\u03bcm"};
    case Quantity::Frequency: return {{u"hz"}, u"kKMG"};
    case Quantity::Voltage: return {{u"volts", u"volt", u"v"}, u"u\u00b5\u03bcmkK"};
    case Quantity::Current: return {{u"amps", u"amp", u"a"}, u"nu\u00b5\u03bcmkK"};
    case Quantity::Power: return {{u"watts", u"watt", u"w"}, u"u\u00b5\u03bcmkK"};
    case Quantity::None: break;
    }
    return {};
}

} // namespace

std::string_view keyOf(Quantity quantity) { return kKeys[static_cast<std::size_t>(quantity)]; }

std::optional<Quantity> quantityFrom(std::string_view key) {
    const auto it = std::ranges::find(kKeys, key);
    return it == kKeys.end() ? std::nullopt : std::optional(static_cast<Quantity>(it - kKeys.begin()));
}

std::optional<double> amountOf(QStringView written, Quantity quantity) {
    if (quantity == Quantity::None) {
        return std::nullopt;
    }
    static const QRegularExpression form(QStringLiteral("^(\\d*)(?:[.,](\\d+))?(\\p{L}*)(\\d*)(\\p{L}*)$"));
    QString given = written.toString().remove(u' ').remove(QChar(0xa0));
    given.replace(QChar(0x2126), QChar(0x3a9)); // the ohm sign, which is not the letter
    const QRegularExpressionMatch match = form.match(given);
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    const QString whole = match.captured(1), after = match.captured(4); // 4k7: the letter is the decimal point
    if ((whole.isEmpty() && match.captured(2).isEmpty()) || (!after.isEmpty() && (whole.isEmpty() || !match.captured(2).isEmpty()))) {
        return std::nullopt;
    }
    const QString letters = match.captured(3) + match.captured(5);
    const Kind kind = kindOf(quantity);
    double factor = 1.0;
    bool prefixed = false;
    QStringView unit = letters;
    const auto isUnit = [&](QStringView s) {
        return std::ranges::any_of(kind.units, [&](QStringView u) { return !u.isEmpty() && s.compare(u, Qt::CaseInsensitive) == 0; });
    };
    if (!unit.isEmpty() && !isUnit(unit)) {
        const auto prefix = std::ranges::find(kPrefixes, unit.front(), &Prefix::letter);
        if (prefix == kPrefixes.end() || !kind.prefixes.contains(unit.front())) {
            return std::nullopt;
        }
        factor = prefix->factor;
        prefixed = true;
        unit = unit.sliced(1);
        if (!unit.isEmpty() && !isUnit(unit)) {
            return std::nullopt;
        }
    }
    const bool plain = !prefixed && unit.isEmpty();
    // Volts, amperes and watts have to be named: 10m may be anything.
    const bool named = quantity == Quantity::Voltage || quantity == Quantity::Current || quantity == Quantity::Power;
    if ((plain && quantity != Quantity::Resistance) || (named && unit.isEmpty())) {
        return std::nullopt;
    }
    return (whole + u'.' + match.captured(2) + after).toDouble() * factor;
}

bool sameAmount(double a, double b) { return std::abs(a - b) <= 1e-9 * std::max(std::abs(a), std::abs(b)); }

} // namespace bl::electrical
