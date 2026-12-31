#pragma once

// Reads a PDF as another program would, for tests: its objects by the tables at its end, its pages, links, bookmarks and texts. It
// knows what PDF says (ISO 32000), not how the program writes its files. What it cannot read throws std::runtime_error.

#include <QByteArray>
#include <QPointF>
#include <QRectF>
#include <QString>
#include <QTransform>

#include <cmath>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

namespace bl::test {

class PdfReader {
public:
    struct Value {
        enum class Kind { Null, Bool, Number, Name, Text, List, Dictionary, Reference, Word } kind = Kind::Null;
        double number = 0.0;
        QByteArray text; // of names, texts and words
        std::vector<Value> list;
        std::map<QByteArray, Value> entries;

        const Value& operator[](const char* key) const {
            static const Value none;
            const auto it = entries.find(key);
            return it == entries.end() ? none : it->second;
        }
        explicit operator bool() const { return kind != Kind::Null; }
        int integer() const { return static_cast<int>(number); }
    };
    struct Place { // where a link or a bookmark leads
        int page = -1;
        bool whole = false;
        QPointF corner; // the upper left one of what is shown, in points
    };
    struct Link {
        QRectF area; // in points, its top() is the lower edge: Y goes up
        Place to;
    };
    struct Bookmark {
        QString title;
        int level = 0;
        Place to;
    };
    struct Text {
        QString text;
        QPointF at; // the start of its base line, in points
    };

    explicit PdfReader(QByteArray data) : m_data(std::move(data)) {
        const qsizetype start = m_data.lastIndexOf("startxref");
        need(start > 0 && m_data.startsWith("%PDF-"), "no PDF");
        std::set<qsizetype> read;
        for (qsizetype at = m_data.mid(start + 9, 30).simplified().split(' ').front().toLongLong(); at > 0;) {
            need(read.insert(at).second, "the tables go round in a circle");
            at = table(at);
        }
        const Value pages = resolved(resolved(m_trailer["Root"])["Pages"]);
        walk(pages);
        need(static_cast<int>(m_pages.size()) == pages["Count"].integer(), "another number of pages");
        for (const auto& [number, place] : m_places) { // each object is where the table says
            object(number);
            need(number < m_trailer["Size"].integer(), "an object beyond the size");
        }
    }

    int pageCount() const { return static_cast<int>(m_pages.size()); }
    QSizeF pageSize(int page) const {
        const auto& box = resolved(m_pages.at(static_cast<std::size_t>(page)).second["MediaBox"]).list;
        return {box.at(2).number - box.at(0).number, box.at(3).number - box.at(1).number};
    }

    std::vector<Link> links(int page) const {
        std::vector<Link> out;
        for (const Value& one : resolved(m_pages.at(static_cast<std::size_t>(page)).second["Annots"]).list) {
            const Value link = resolved(one);
            need(link["Subtype"].text == "Link", "something that is no link");
            const auto& r = link["Rect"].list;
            need(r.size() == 4 && r[0].number < r[2].number && r[1].number < r[3].number, "a link without an area");
            out.push_back({QRectF(QPointF(r[0].number, r[1].number), QPointF(r[2].number, r[3].number)), place(link["Dest"])});
        }
        return out;
    }

    std::vector<Bookmark> bookmarks() const {
        std::vector<Bookmark> out;
        const Value catalog = resolved(m_trailer["Root"]);
        if (const Value& top = catalog["Outlines"]) {
            need(under(top, 0, out) == resolved(top)["Count"].integer(), "another number of bookmarks");
        }
        return out;
    }
    std::vector<int> pageNumbers() const { // as a reader shows them; empty: 1, 2, 3
        std::vector<int> out;
        const Value labels = resolved(resolved(m_trailer["Root"])["PageLabels"]);
        const auto& all = labels["Nums"].list;
        for (std::size_t i = 0; i + 1 < all.size(); i += 2) {
            need(all[i].integer() == static_cast<int>(out.size()), "a page without a number");
            out.push_back(resolved(all[i + 1])["St"].integer());
        }
        return out;
    }

    // Each piece between BT and ET, with its letters as a reader that searches or copies finds them: a piece that begins where the one
    // before it ends goes on with it, as letters of another alphabet are written apart ("4,7 k", "Ω").
    std::vector<Text> texts(int page) const {
        const Value& one = m_pages.at(static_cast<std::size_t>(page)).second;
        const Value fonts = resolved(resolved(one["Resources"])["Font"]);
        std::map<QByteArray, std::map<QByteArray, QString>> letters;
        std::map<QByteArray, std::map<int, double>> widths;
        for (const auto& [name, font] : fonts.entries) {
            letters[name] = lettersOf(resolved(font));
            widths[name] = widthsOf(resolved(font));
        }
        std::vector<Text> out;
        std::vector<QTransform> kept;
        QTransform now, line;
        QByteArray font;
        std::vector<Value> given;
        std::optional<Text> piece;
        double size = 0.0;
        QPointF end, last; // of the letters so far, and of the piece before
        const QByteArray content = stream(one["Contents"]);
        qsizetype at = 0;
        const auto matrix = [&] {
            need(given.size() >= 6, "a matrix without its six numbers");
            const auto n = [&](std::size_t i) { return given[given.size() - 6 + i].number; };
            return QTransform(n(0), n(1), n(2), n(3), n(4), n(5));
        };
        while (true) {
            Value v = parse(content, at);
            if (!v && at >= content.size()) {
                break;
            }
            if (v.kind != Value::Kind::Word) {
                given.push_back(std::move(v));
                continue;
            }
            if (v.text == "q") {
                kept.push_back(now);
            } else if (v.text == "Q") {
                need(!kept.empty(), "Q without q");
                now = kept.back();
                kept.pop_back();
            } else if (v.text == "cm") {
                now = matrix() * now;
            } else if (v.text == "BT") {
                line = {};
                piece = Text{};
            } else if (v.text == "ET") {
                need(piece.has_value(), "ET without BT");
                const QPointF gap = piece->at - last;
                if (!out.empty() && std::hypot(gap.x(), gap.y()) < 0.1) {
                    out.back().text += piece->text;
                } else {
                    out.push_back(*piece);
                }
                last = end;
                piece.reset();
            } else if (v.text == "Tm") {
                line = matrix();
            } else if (v.text == "Td") {
                line = QTransform::fromTranslate(given.at(given.size() - 2).number, given.back().number) * line;
            } else if (v.text == "Tf") {
                font = given.at(given.size() - 2).text;
                size = given.back().number;
            } else if (v.text == "Tj") {
                need(piece.has_value(), "letters outside of a text");
                if (piece->text.isEmpty()) {
                    piece->at = (line * now).map(QPointF());
                }
                const QByteArray& codes = given.back().text;
                double on = 0.0;
                for (qsizetype i = 0; i + 1 < codes.size(); i += 2) {
                    const auto& known = letters[font];
                    const auto letter = known.find(codes.mid(i, 2));
                    need(letter != known.end(), "a letter nobody can read");
                    piece->text += letter->second;
                    on += widths[font][numberOf(codes.mid(i, 2))] * size / 1000.0;
                }
                end = (line * now).map(QPointF(on, 0.0));
            }
            given.clear();
        }
        return out;
    }
    std::optional<Text> text(int page, const QString& wanted) const {
        for (const Text& t : texts(page)) {
            if (t.text == wanted) {
                return t;
            }
        }
        return {};
    }

private:
    static void need(bool good, const char* why) {
        if (!good) {
            throw std::runtime_error(std::string("The PDF cannot be read: ") + why);
        }
    }

    static bool isSpace(char c) { return c == ' ' || c == '\n' || c == '\r' || c == '\t' || c == '\f' || c == '\0'; }
    static bool ends(char c) { return isSpace(c) || std::string("()<>[]{}/%").find(c) != std::string::npos; }

    static void skip(const QByteArray& in, qsizetype& at) {
        while (at < in.size() && (isSpace(in[at]) || in[at] == '%')) {
            if (in[at] == '%') {
                while (at < in.size() && in[at] != '\n' && in[at] != '\r') {
                    ++at;
                }
            } else {
                ++at;
            }
        }
    }
    static QByteArray word(const QByteArray& in, qsizetype& at) {
        const qsizetype from = at;
        while (at < in.size() && !ends(in[at])) {
            ++at;
        }
        return in.mid(from, at - from);
    }

    static Value parse(const QByteArray& in, qsizetype& at) {
        skip(in, at);
        Value v;
        if (at >= in.size()) {
            return v;
        }
        const char c = in[at];
        if (c == '/') {
            v.kind = Value::Kind::Name;
            v.text = word(in, ++at);
        } else if (c == '(') {
            v.kind = Value::Kind::Text;
            int depth = 1;
            for (++at; depth > 0; ++at) {
                need(at < in.size(), "a text without an end");
                if (in[at] == '\\') {
                    v.text += in[++at];
                } else {
                    depth += in[at] == '(' ? 1 : in[at] == ')' ? -1 : 0;
                    if (depth > 0) {
                        v.text += in[at];
                    }
                }
            }
        } else if (in.mid(at, 2) == "<<") {
            v.kind = Value::Kind::Dictionary;
            for (at += 2;;) {
                skip(in, at);
                need(at < in.size(), "a dictionary without an end");
                if (in.mid(at, 2) == ">>") {
                    at += 2;
                    break;
                }
                const Value key = parse(in, at);
                need(key.kind == Value::Kind::Name, "a key that is no name");
                need(v.entries.emplace(key.text, parse(in, at)).second, "a key that is there twice");
            }
        } else if (c == '<') {
            v.kind = Value::Kind::Text;
            const qsizetype end = in.indexOf('>', at);
            need(end > 0, "a text without an end");
            v.text = QByteArray::fromHex(in.mid(at + 1, end - at - 1));
            at = end + 1;
        } else if (c == '[') {
            v.kind = Value::Kind::List;
            for (++at;;) {
                skip(in, at);
                need(at < in.size(), "a list without an end");
                if (in[at] == ']') {
                    ++at;
                    break;
                }
                v.list.push_back(parse(in, at));
            }
        } else {
            const QByteArray w = word(in, at);
            need(!w.isEmpty(), "a bracket too many");
            bool isNumber = false;
            v.number = w.toDouble(&isNumber);
            v.kind = isNumber ? Value::Kind::Number : w == "null" ? Value::Kind::Null : w == "true" || w == "false" ? Value::Kind::Bool : Value::Kind::Word;
            v.text = w;
            if (isNumber && !w.contains('.')) { // "12 0 R"
                qsizetype ahead = at;
                skip(in, ahead);
                if (word(in, ahead) == "0") {
                    skip(in, ahead);
                    if (word(in, ahead) == "R") {
                        v.kind = Value::Kind::Reference;
                        at = ahead;
                    }
                }
            }
        }
        return v;
    }

    qsizetype table(qsizetype at) { // the place of the one before it; 0: this is the first
        need(m_data.mid(at, 4) == "xref", "no table where there should be one");
        at += 4;
        while (true) {
            skip(m_data, at);
            const QByteArray first = word(m_data, at);
            if (first == "trailer") {
                break;
            }
            skip(m_data, at);
            const int from = first.toInt(), count = word(m_data, at).toInt();
            need(count > 0, "an empty table");
            for (int i = 0; i < count; ++i) {
                skip(m_data, at);
                const qsizetype place = word(m_data, at).toLongLong();
                skip(m_data, at);
                word(m_data, at);
                skip(m_data, at);
                if (word(m_data, at) == "n") {
                    m_places.emplace(from + i, place); // the newest table is read first
                }
            }
        }
        const Value trailer = parse(m_data, at);
        if (!m_trailer) {
            m_trailer = trailer;
        }
        return static_cast<qsizetype>(trailer["Prev"].number);
    }

    Value object(int number, qsizetype* after = nullptr) const {
        const auto it = m_places.find(number);
        need(it != m_places.end(), "an object that is not there");
        qsizetype at = it->second;
        need(word(m_data, at) == QByteArray::number(number), "another object than the table says");
        skip(m_data, at);
        word(m_data, at);
        skip(m_data, at);
        need(word(m_data, at) == "obj", "no object where there should be one");
        Value v = parse(m_data, at);
        if (after) {
            *after = at;
        }
        return v;
    }
    Value resolved(const Value& v) const { return v.kind == Value::Kind::Reference ? object(v.integer()) : v; }

    QByteArray stream(const Value& v) const {
        need(v.kind == Value::Kind::Reference, "a stream that is not an object");
        qsizetype at = 0;
        const Value about = object(v.integer(), &at);
        skip(m_data, at);
        need(word(m_data, at) == "stream", "an object without a stream");
        at += m_data[at] == '\r' ? 2 : 1;
        QByteArray data = m_data.mid(at, resolved(about["Length"]).integer());
        if (about["Filter"].text == "FlateDecode") {
            data = qUncompress(QByteArray("\x00\x10\x00\x00", 4) + data); // how much room Qt begins with
            need(!data.isEmpty(), "a stream that cannot be unpacked");
        }
        return data;
    }

    void walk(const Value& pages) {
        for (const Value& kid : resolved(pages["Kids"]).list) {
            const Value one = resolved(kid);
            if (one["Type"].text == "Pages") {
                walk(one);
            } else {
                m_pages.emplace_back(kid.integer(), one);
            }
        }
    }
    Place place(const Value& given) const {
        const Value to = resolved(given);
        need(to.list.size() >= 2, "a place without a page");
        Place out;
        for (std::size_t i = 0; i < m_pages.size(); ++i) {
            if (m_pages[i].first == to.list[0].integer()) {
                out.page = static_cast<int>(i);
            }
        }
        need(out.page >= 0, "a place on a page that is not there");
        out.whole = to.list[1].text == "Fit";
        if (!out.whole) {
            need(to.list[1].text == "XYZ" && to.list.size() == 5, "a place of another kind");
            out.corner = {to.list[2].number, to.list[3].number};
        }
        return out;
    }
    int under(const Value& parent, int level, std::vector<Bookmark>& out) const {
        const Value holder = resolved(parent);
        int count = 0, before = 0;
        for (Value at = holder["First"]; at;) {
            const Value one = resolved(at);
            need(one["Parent"].integer() == parent.integer(), "a bookmark under another parent");
            need(one["Prev"].integer() == before, "a bookmark after another one");
            const QByteArray& title = one["Title"].text;
            need(title.startsWith("\xFE\xFF"), "a title that is not UTF-16");
            QString text;
            for (qsizetype i = 2; i + 1 < title.size(); i += 2) {
                text += QChar(static_cast<ushort>(static_cast<uchar>(title[i]) << 8 | static_cast<uchar>(title[i + 1])));
            }
            out.push_back({text, level, place(one["Dest"])});
            count += 1 + under(at, level + 1, out);
            before = at.integer();
            const Value next = one["Next"];
            need(next || holder["Last"].integer() == before, "a last bookmark that is another one");
            at = next;
        }
        return count;
    }

    static int numberOf(const QByteArray& big) { return static_cast<uchar>(big[0]) << 8 | static_cast<uchar>(big[1]); }
    std::map<int, double> widthsOf(const Value& font) const { // by code, in thousandths of the size
        std::map<int, double> out;
        const Value below = resolved(resolved(font["DescendantFonts"]).list.at(0)), all = resolved(below["W"]);
        for (std::size_t i = 0; i + 1 < all.list.size();) {
            const int first = all.list[i].integer();
            if (all.list[i + 1].kind == Value::Kind::List) { // "first [width width ...]", or "first last width"
                for (std::size_t k = 0; k < all.list[i + 1].list.size(); ++k) {
                    out[first + static_cast<int>(k)] = all.list[i + 1].list[k].number;
                }
                i += 2;
            } else {
                for (int n = first; n <= all.list.at(i + 1).integer(); ++n) {
                    out[n] = all.list.at(i + 2).number;
                }
                i += 3;
            }
        }
        return out;
    }
    std::map<QByteArray, QString> lettersOf(const Value& font) const { // by code
        std::map<QByteArray, QString> out;
        const QByteArray map = stream(font["ToUnicode"]);
        const auto letters = [](const QByteArray& big) {
            QString s;
            for (qsizetype i = 0; i + 1 < big.size(); i += 2) {
                s += QChar(static_cast<ushort>(static_cast<uchar>(big[i]) << 8 | static_cast<uchar>(big[i + 1])));
            }
            return s;
        };
        const auto code = [](int n) { return QByteArray().append(static_cast<char>(n >> 8)).append(static_cast<char>(n & 255)); };
        std::vector<Value> given;
        for (qsizetype at = 0; at < map.size();) {
            Value v = parse(map, at);
            if (v.kind != Value::Kind::Word) {
                given.push_back(std::move(v));
                continue;
            }
            if (v.text == "endbfchar") {
                for (std::size_t i = 0; i + 1 < given.size(); i += 2) {
                    out[given[i].text] = letters(given[i + 1].text);
                }
            } else if (v.text == "endbfrange") {
                for (std::size_t i = 0; i + 2 < given.size(); i += 3) {
                    const int from = numberOf(given[i].text), to = numberOf(given[i + 1].text);
                    for (int n = from; n <= to; ++n) {
                        if (given[i + 2].kind == Value::Kind::List) {
                            out[code(n)] = letters(given[i + 2].list.at(static_cast<std::size_t>(n - from)).text);
                        } else {
                            out[code(n)] = QString(QChar(static_cast<ushort>(numberOf(given[i + 2].text) + n - from)));
                        }
                    }
                }
            }
            given.clear();
        }
        return out;
    }

    QByteArray m_data;
    std::map<int, qsizetype> m_places;
    Value m_trailer;
    std::vector<std::pair<int, Value>> m_pages; // by object
};

} // namespace bl::test
