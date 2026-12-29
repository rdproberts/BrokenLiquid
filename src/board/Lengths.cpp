#include "board/Lengths.h"

#include <QRegularExpression>

#include <cmath>

namespace bl::board {

constexpr double kPerMil = 25'400.0; // nm

QString shown(planar::Length length, BoardUnit unit, bool withUnit) {
    const bool mil = unit == BoardUnit::Mil;
    QString text = QString::number(static_cast<double>(length) / (mil ? kPerMil : 1e6), 'f', mil ? 3 : 4);
    while (text.endsWith(u'0')) {
        text.chop(1);
    }
    if (text.endsWith(u'.')) {
        text.chop(1);
    }
    if (text == QLatin1String("-0")) {
        text = QStringLiteral("0");
    }
    return withUnit ? text + (mil ? QStringLiteral(" mil") : QStringLiteral(" mm")) : text;
}

std::optional<planar::Length> readLength(const QString& text, BoardUnit unit) {
    static const QRegularExpression form(QStringLiteral(R"(^\s*([+-]?(?:\d+(?:[.,]\d*)?|[.,]\d+))\s*(mm|mil|mils|um|µm|in|")?\s*$)"),
                                         QRegularExpression::CaseInsensitiveOption);
    const QRegularExpressionMatch match = form.match(text);
    if (!match.hasMatch()) {
        return std::nullopt;
    }
    const QString name = match.captured(2).toLower();
    const double scale = name.isEmpty()                                   ? (unit == BoardUnit::Mil ? kPerMil : 1e6)
                         : name == QLatin1String("mm")                    ? 1e6
                         : name.startsWith(QLatin1String("mil"))          ? kPerMil
                         : name == QLatin1String("in") || name == u"\"" ? 1000.0 * kPerMil
                                                                          : 1000.0;
    const double value = match.captured(1).replace(u',', u'.').toDouble() * scale;
    if (!(std::abs(value) <= static_cast<double>(planar::kLimit))) {
        return std::nullopt;
    }
    return std::llround(value);
}

} // namespace bl::board
