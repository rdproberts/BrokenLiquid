#include "electrical/Yaml.h"

#include "electrical/HarnessText.h"

#include <QHash>
#include <QJsonArray>
#include <QJsonDocument>
#include <QObject>
#include <QRegularExpression>

namespace bl::electrical::exchange {
namespace {
// YAML 1.2 as far as people write harnesses in it: block and flow collections, also over several lines, scalars with and
// without quotes, text blocks, and values that are named once and used again. No object constructors and no file inclusion.
struct Line {
    int number, indent;
    QString text;
    [[noreturn]] void fail() const {
        reject(QObject::tr("Check the indentation, brackets and values on YAML line %1.").arg(number));
    }
    // Where the separator is, outside quotes and brackets. -1: there is none.
    qsizetype divider(QStringView s, QChar separator) const {
        QChar quote;
        int depth = 0;
        for (qsizetype i = 0; i < s.size(); ++i) {
            const QChar c = s[i];
            if (!quote.isNull()) {
                if (quote == '"' && c == '\\')
                    ++i;
                else if (c == quote)
                    quote = {};
            } else if (opensQuote(s, i))
                quote = c;
            else if (c == '[' || c == '{')
                ++depth;
            else if (c == ']' || c == '}') {
                if (--depth < 0)
                    fail();
            } else if (c == separator && depth == 0 && (separator != ':' || i + 1 == s.size() || s[i + 1].isSpace()))
                return i;
        }
        if (depth || !quote.isNull())
            fail();
        return -1;
    }
    static bool opensQuote(QStringView s, qsizetype i) {
        return (s[i] == '"' || s[i] == '\'') && (!i || s[i - 1].isSpace() || QStringView(u"[{,:").contains(s[i - 1]));
    }
    QString scalar(QString value) const {
        value = value.trimmed();
        if (value.isEmpty() || QStringView(u"&*!|>").contains(value[0]) || value == "<<")
            fail();
        if (value.startsWith('"')) {
            const auto a = QJsonDocument::fromJson(("[" + value + "]").toUtf8()).array();
            if (a.size() != 1 || !a.first().isString())
                fail();
            return a.first().toString();
        }
        if (value.startsWith('\'')) {
            if (!value.endsWith('\'') || value.size() < 2)
                fail();
            return value.mid(1, value.size() - 2).replace("''", "'");
        }
        return value;
    }
    bool bullet() const { return text == "-" || text.startsWith("- "); }
};

// What of a piece is not a comment. Remembers which brackets and quotes are open, as the next line may close them.
struct Cleaner {
    QChar quote;
    int depth = 0;
    bool open() const { return depth > 0 || !quote.isNull(); }
    QStringView clean(QStringView s) {
        for (qsizetype i = 0; i < s.size(); ++i) {
            const QChar c = s[i];
            if (!quote.isNull()) {
                if (quote == '"' && c == '\\')
                    ++i;
                else if (c == quote)
                    quote = {};
            } else if (Line::opensQuote(s, i))
                quote = c;
            else if (c == '#' && (!i || s[i - 1].isSpace()))
                return s.left(i);
            else if (c == '[' || c == '{')
                ++depth;
            else if (c == ']' || c == '}')
                --depth;
        }
        return s;
    }
};

int indentOf(QStringView s) {
    int n = 0;
    while (n < s.size() && s[n] == ' ')
        ++n;
    return n;
}

// The text's lines without comments: one for each entry, and an item of a list that goes on behind its dash is one of its own.
QList<Line> linesOf(const QString& text) {
    static const QRegularExpression block("^(.*[:-]\\s+)([|>])[+-]?$");
    const QStringList raw = text.split('\n');
    QList<Line> out;
    for (qsizetype i = 0; i < raw.size(); ++i) {
        Line l{int(i) + 1, indentOf(raw[i]), {}};
        if (raw[i].trimmed().isEmpty())
            continue;
        if (raw[i][l.indent] == '\t')
            l.fail();
        Cleaner cleaner;
        QString whole = cleaner.clean(raw[i]).toString();
        while (cleaner.open() && i + 1 < raw.size())
            whole += ' ' + cleaner.clean(QStringView(raw[++i]).trimmed()).toString();
        if (cleaner.open() || cleaner.depth < 0)
            l.fail();
        l.text = whole.trimmed();
        if (l.text.isEmpty() || l.text == "---" || l.text == "..." || (l.indent == 0 && l.text.startsWith('%')))
            continue;
        while (l.text.startsWith("- ")) {
            const QString rest = l.text.mid(2).trimmed();
            if (!(rest == "-" || rest.startsWith("- ") || l.divider(rest, ':') > 0))
                break;
            out.append({l.number, l.indent, "-"});
            l.indent += int(l.text.size() - rest.size());
            l.text = rest;
        }
        if (const auto m = block.match(l.text); m.hasMatch()) {
            const bool folded = m.captured(2) == ">";
            QStringList kept;
            for (; i + 1 < raw.size() && (raw[i + 1].trimmed().isEmpty() || indentOf(raw[i + 1]) > l.indent); ++i)
                kept << raw[i + 1].trimmed();
            const auto quoted = QJsonDocument(QJsonArray{kept.join(folded ? ' ' : '\n').trimmed()}).toJson(QJsonDocument::Compact);
            l.text = m.captured(1) + QString::fromUtf8(quoted.sliced(1).chopped(1));
        }
        out.append(l);
    }
    return out;
}

struct Reader {
    QList<Line> lines;
    int pos = 0;
    QHash<QString, QJsonValue> named;
    int budget = 1'000'000; // values used again, counted with all they hold

    void charge(const Line& l, const QJsonValue& value) {
        if (--budget < 0)
            l.fail();
        if (value.isArray())
            for (const auto& v : value.toArray())
                charge(l, v);
        else if (value.isObject())
            for (const auto& v : value.toObject())
                charge(l, v);
    }
    QJsonValue again(const Line& l, const QString& name) {
        const auto it = named.constFind(name);
        if (it == named.cend())
            l.fail();
        charge(l, *it);
        return *it;
    }
    // Entries of its own win over those it takes from others.
    static void take(const Line& l, QJsonObject& into, const QJsonValue& from) {
        for (const auto& v : from.isArray() ? from.toArray() : QJsonArray{from}) {
            if (!v.isObject())
                l.fail();
            const auto o = v.toObject();
            for (auto it = o.begin(); it != o.end(); ++it)
                if (!into.contains(it.key()))
                    into.insert(it.key(), it.value());
        }
    }

    QJsonValue flow(const Line& l, QString s, int depth) {
        if (depth > 48)
            l.fail();
        s = s.trimmed();
        if (s.startsWith('*'))
            return again(l, s.mid(1));
        const bool map = s.startsWith('{');
        if (!map && !s.startsWith('[')) {
            const auto colon = l.divider(s, ':');
            if (colon >= 0)
                return QJsonObject{{l.scalar(s.left(colon)), flow(l, s.mid(colon + 1), depth + 1)}};
            return l.scalar(s);
        }
        if (!s.endsWith(map ? '}' : ']'))
            l.fail();
        QJsonArray list;
        QJsonObject object;
        QJsonValue others;
        QStringView rest = QStringView(s).sliced(1, s.size() - 2).trimmed();
        while (!rest.empty()) {
            const auto comma = l.divider(rest, ',');
            const auto piece = (comma < 0 ? rest : rest.left(comma)).toString();
            if (map) {
                const auto colon = l.divider(piece, ':');
                if (colon < 1)
                    l.fail();
                if (piece.left(colon).trimmed() == "<<") {
                    others = flow(l, piece.mid(colon + 1), depth + 1);
                } else {
                    const auto key = l.scalar(piece.left(colon));
                    if (object.contains(key))
                        l.fail();
                    object.insert(key, flow(l, piece.mid(colon + 1), depth + 1));
                }
            } else
                list.append(flow(l, piece, depth + 1));
            if (comma < 0)
                break;
            rest = rest.sliced(comma + 1).trimmed();
        }
        if (!others.isNull())
            take(l, object, others);
        return map ? QJsonValue(object) : QJsonValue(list);
    }

    QJsonValue block(int depth) {
        const Line first = lines.at(pos);
        if (depth > 48)
            first.fail();
        const bool list = first.bullet();
        QJsonArray array;
        QJsonObject object;
        QJsonValue others;
        while (pos < lines.size() && lines.at(pos).indent == first.indent && lines.at(pos).bullet() == list) {
            const Line l = lines.at(pos++);
            QString key;
            const auto sep = list ? 0 : l.divider(l.text, ':');
            if (!list) {
                if (sep <= 0)
                    l.fail();
                key = l.text.left(sep).trimmed();
                key = key == "<<" ? key : l.scalar(key);
                if (object.contains(key))
                    l.fail();
            }
            QString rest = l.text.mid(sep + 1).trimmed(), name;
            if (rest.startsWith('&')) {
                name = rest.section(' ', 0, 0).mid(1);
                rest = rest.section(' ', 1).trimmed();
                if (name.isEmpty())
                    l.fail();
            }
            QJsonValue value; // of an entry with nothing behind it: null
            if (!rest.isEmpty())
                value = flow(l, rest, depth);
            else if (pos < lines.size() && (lines.at(pos).indent > l.indent ||
                                            (!list && lines.at(pos).indent == l.indent && lines.at(pos).bullet())))
                value = block(depth + 1);
            if (!name.isEmpty())
                named.insert(name, value);
            if (list)
                array.append(value);
            else if (key == "<<")
                others = value;
            else
                object.insert(key, value);
        }
        if (!others.isNull())
            take(first, object, others);
        return list ? QJsonValue(array) : QJsonValue(object);
    }
};
} // namespace

QJsonObject yamlMap(const QString& text) {
    Reader r{linesOf(text)};
    if (r.lines.empty())
        reject(QObject::tr("Empty harness file."));
    const auto value = r.lines.size() == 1 && r.lines[0].text.startsWith('{') ? r.flow(r.lines[r.pos++], r.lines[0].text, 0) : r.block(0);
    if (r.pos != r.lines.size())
        r.lines[r.pos].fail();
    if (!value.isObject())
        r.lines.first().fail();
    return value.toObject();
}
} // namespace bl::electrical::exchange
