#include "doc/Csv.h"

#include "core/ProcessInfo.h"

#include <QRegularExpression>
#include <QStringDecoder>

#include <algorithm>

namespace bl::doc::csv {
namespace {

QString decoded(const QByteArray& bytes) {
    QString text;
    if (bytes.startsWith("\xFF\xFE") || bytes.startsWith("\xFE\xFF")) {
        QStringDecoder utf16(QStringDecoder::Utf16);
        text = utf16.decode(bytes);
    } else {
        QStringDecoder utf8(QStringDecoder::Utf8);
        text = utf8.decode(bytes);
        if (utf8.hasError()) {
            text = QString::fromStdWString(process::fromUserCodePage(bytes.toStdString()));
        }
    }
    if (text.startsWith(QChar::ByteOrderMark)) {
        text.remove(0, 1);
    }
    return text;
}

} // namespace

std::optional<Table> read(const QByteArray& bytes) {
    QString csv = decoded(bytes);
    Table table;
    static const QRegularExpression says(QStringLiteral("^\\s*\"?sep=(.)\"?[;,\\t]*\\r?\\n"), QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression first(QStringLiteral("^\\s*(?:\"(?:[^\"]|\"\")*\"\\s*|[^;,\\t\"\\r\\n]*)([;\\t,])"));
    if (const auto told = says.match(csv); told.hasMatch()) { // a first line that spreadsheets read too
        table.separator = told.captured(1).front();
        csv.remove(0, told.capturedLength());
    } else if (const auto after = first.match(csv); after.hasMatch()) {
        table.separator = after.captured(1).front();
    }
    csv += QLatin1Char('\n');
    QStringList row;
    QString text;
    bool inside = false, closed = false;
    for (qsizetype i = 0; i < csv.size(); ++i) {
        const QChar c = csv.at(i);
        if (inside) {
            if (c != '"') {
                text += c;
            } else if (i + 1 < csv.size() && csv.at(i + 1) == '"') {
                text += c;
                ++i;
            } else {
                inside = false;
                closed = true;
            }
        } else if (c == table.separator || c == '\n' || c == '\r') {
            row << text;
            text.clear();
            closed = false;
            if (c == table.separator) {
                continue;
            }
            if (!std::ranges::all_of(row, [](const QString& cell) { return cell.trimmed().isEmpty(); })) {
                table.rows << row;
            }
            row.clear();
        } else if (closed || (c == '"' && !text.isEmpty())) {
            return std::nullopt;
        } else if (c == '"') {
            inside = true;
        } else {
            text += c;
        }
    }
    if (inside) {
        return std::nullopt;
    }
    return table;
}

QString line(const QStringList& cells) {
    static const QRegularExpression special(QStringLiteral("[,;\\t\"\\r\\n]|^\\s|\\s$"));
    QStringList out;
    for (QString cell : cells) {
        if (cell.contains(special)) {
            cell.replace(QLatin1Char('"'), QStringLiteral("\"\""));
            cell = QLatin1Char('"') + cell + QLatin1Char('"');
        }
        out << cell;
    }
    return out.join(QLatin1Char(','));
}

QString inert(const QString& cell) {
    // Some spreadsheets take the wide forms of the signs for the signs, and look past spaces at the beginning.
    static const QRegularExpression formula(QStringLiteral("^\\s*[=+\\-@\\x{ff1d}\\x{ff0b}\\x{ff0d}\\x{ff20}]|^[\\t\\r\\n]"));
    static const QRegularExpression number(QStringLiteral("^[+-]?\\d+([.,]\\d+)?$"));
    return formula.match(cell).hasMatch() && !number.match(cell).hasMatch() ? QLatin1Char('\'') + cell : cell;
}

} // namespace bl::doc::csv
