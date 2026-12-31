#include "drawing/PdfLinks.h"

#include <QObject>
#include <QRegularExpression>

#include <algorithm>
#include <map>
#include <stdexcept>

namespace bl::drawing {
namespace {

constexpr double kPoints = 72.0 / 25.4; // of a millimetre
constexpr double kAbove = 30.0, kBeside = 40.0; // mm: what is shown above and to the left of the place a link leads to

[[noreturn]] void strange() { throw std::runtime_error(QObject::tr("The PDF was not written as expected, so it cannot get links.").toStdString()); }

QByteArray number(double v) { return QByteArray::number(v, 'f', 2); }

QByteArray referTo(int object) { return QByteArray::number(object) + " 0 R"; }

QByteArray textOf(const QString& text) { // UTF-16, which every reader takes
    QByteArray out = "<FEFF";
    for (const QChar c : text) {
        out += QByteArray::number(c.unicode(), 16).rightJustified(4, '0').toUpper();
    }
    return out + '>';
}

// The first group of the pattern; empty when it is not there.
QByteArray found(const QByteArray& in, const char* pattern) {
    const auto match = QRegularExpression(QLatin1String(pattern), QRegularExpression::DotMatchesEverythingOption).match(QString::fromLatin1(in));
    return match.hasMatch() ? match.captured(1).toLatin1() : QByteArray();
}

// Finds the objects of a file by the table at its end.
class Objects {
public:
    explicit Objects(const QByteArray& pdf) : m_pdf(pdf) {
        const qsizetype start = pdf.lastIndexOf("startxref");
        m_table = start < 0 ? -1 : pdf.mid(start + 9, 40).simplified().split(' ').front().toLongLong();
        const qsizetype trailer = m_table < 0 ? -1 : pdf.indexOf("trailer", m_table);
        if (m_table <= 0 || trailer < 0 || pdf.mid(m_table, 4) != "xref") {
            strange();
        }
        m_trailer = pdf.mid(trailer + 7, start - trailer - 7).trimmed();
        const QList<QByteArray> lines = pdf.mid(m_table + 4, trailer - m_table - 4).trimmed().split('\n');
        int object = 0;
        for (const QByteArray& line : lines) {
            const QList<QByteArray> words = line.simplified().split(' ');
            if (words.size() == 2) {
                object = words[0].toInt();
            } else if (words.size() == 3) {
                if (words[2] == "n") {
                    m_places[object] = words[0].toLongLong();
                }
                ++object;
            }
        }
    }
    QByteArray operator[](const QByteArray& name) const { // what the object says, for those without a stream
        const auto it = m_places.find(name.toInt());
        const qsizetype begin = it == m_places.end() ? -1 : m_pdf.indexOf("obj", it->second);
        const qsizetype end = begin < 0 ? -1 : m_pdf.indexOf("endobj", begin);
        if (end < 0) {
            strange();
        }
        return m_pdf.mid(begin + 3, end - begin - 3).trimmed();
    }
    const QByteArray& trailer() const { return m_trailer; }
    qint64 table() const { return m_table; }

private:
    const QByteArray& m_pdf;
    qint64 m_table = -1;
    QByteArray m_trailer;
    std::map<int, qint64> m_places;
};

} // namespace

QByteArray appendixOf(const QByteArray& pdf, const PdfExtras& extras, const std::vector<double>& heights) {
    const Objects objects(pdf);
    const QByteArray root = found(objects.trailer(), R"(/Root\s+(\d+)\s+0\s+R)");
    int next = found(objects.trailer(), R"(/Size\s+(\d+))").toInt();
    QByteArray catalog = objects[root];
    struct Sheet {
        QByteArray object;
        double height = 0.0, up = 0.0; // in points: how high it is, and its lower edge, as Qt makes pages whole points high
    };
    std::vector<Sheet> sheets;
    for (const QByteArray& word : found(objects[found(catalog, R"(/Pages\s+(\d+)\s+0\s+R)")], R"(/Kids\s*\[([^\]]*)\])").simplified().split('R')) {
        if (const QByteArray object = word.trimmed().split(' ').front(); !object.isEmpty()) {
            const double height = found(objects[object], R"(/MediaBox\s*\[\s*\S+\s+\S+\s+\S+\s+([0-9.]+))").toDouble();
            const double wanted = sheets.size() < heights.size() ? heights[sheets.size()] * kPoints : 0.0;
            sheets.push_back({object, height, height - wanted});
        }
    }
    if (next <= 0 || sheets.size() != heights.size()) {
        strange();
    }

    QByteArray out;
    std::map<int, qint64> places;
    const auto put = [&](int object, const QByteArray& what) {
        places[object] = pdf.size() + out.size();
        out += QByteArray::number(object) + " 0 obj\n" + what + "\nendobj\n";
    };
    const auto place = [&](int sheet, const std::optional<P2>& at) {
        const Sheet& to = sheets.at(static_cast<std::size_t>(sheet));
        QByteArray where = '[' + referTo(to.object.toInt());
        if (!at) {
            return where + " /Fit]";
        }
        return where + " /XYZ " + number(std::max(0.0, (at->x - kBeside) * kPoints)) + ' ' +
               number(std::min(to.height, (at->y + kAbove) * kPoints + to.up)) + " 0]";
    };

    std::map<int, QByteArray> links; // by sheet: the objects of its links
    for (const PdfLink& link : extras.links) {
        const double up = sheets.at(static_cast<std::size_t>(link.sheet)).up;
        put(next, "<< /Type /Annot /Subtype /Link /Rect [" + number(link.area.x0 * kPoints) + ' ' + number(link.area.y0 * kPoints + up) + ' ' +
                      number(link.area.x1 * kPoints) + ' ' + number(link.area.y1 * kPoints + up) + "] /Border [0 0 0] /H /I /Dest " +
                      place(link.to, link.at) + " >>");
        links[link.sheet] += referTo(next++) + ' ';
    }
    for (const auto& [sheet, all] : links) {
        const QByteArray object = sheets[static_cast<std::size_t>(sheet)].object;
        QByteArray page = objects[object];
        if (const QByteArray list = found(page, R"(/Annots\s+(\d+)\s+0\s+R)"); !list.isEmpty()) {
            const QByteArray there = found(objects[list], R"(\[([^\]]*)\])");
            put(list.toInt(), '[' + there + all + ']');
        } else {
            put(object.toInt(), page.insert(page.lastIndexOf(">>"), "/Annots [" + all + "]\n"));
        }
    }

    QByteArray more;
    if (!extras.bookmarks.empty()) {
        const std::vector<PdfBookmark>& all = extras.bookmarks;
        const int top = next, first = next + 1;
        next += 1 + static_cast<int>(all.size());
        const auto nameOf = [&](std::size_t i) { return referTo(first + static_cast<int>(i)); };
        std::vector<QByteArray> texts(all.size());
        // The ones under `parent`, which begin at `at`. How many there are, those further down too.
        const auto under = [&](const auto& self, std::size_t& at, int level, const QByteArray& parent, QByteArray& holder) -> int {
            int count = 0;
            std::optional<std::size_t> last;
            while (at < all.size() && all[at].level >= level) {
                const std::size_t own = at++;
                texts[own] = "<< /Title " + textOf(all[own].title) + " /Parent " + parent + " /Dest " + place(all[own].sheet, {});
                if (last) {
                    texts[own] += " /Prev " + nameOf(*last);
                    texts[*last] += " /Next " + nameOf(own);
                } else {
                    holder += " /First " + nameOf(own);
                }
                last = own;
                QByteArray inside;
                const int below = self(self, at, level + 1, nameOf(own), inside);
                texts[own] += inside;
                count += 1 + below;
            }
            if (last) {
                holder += " /Last " + nameOf(*last) + " /Count " + QByteArray::number(count);
            }
            return count;
        };
        QByteArray outline = "<< /Type /Outlines";
        std::size_t at = 0;
        under(under, at, 0, referTo(top), outline);
        put(top, outline + " >>");
        for (std::size_t i = 0; i < all.size(); ++i) {
            put(first + static_cast<int>(i), texts[i] + " >>");
        }
        more += "/Outlines " + referTo(top) + "\n/PageMode /UseOutlines\n";
    }
    if (!extras.numbers.empty()) {
        more += "/PageLabels << /Nums [";
        for (std::size_t i = 0; i < extras.numbers.size(); ++i) {
            more += QByteArray::number(static_cast<qlonglong>(i)) + " << /S /D /St " + QByteArray::number(extras.numbers[i]) + " >> ";
        }
        more += "] >>\n";
    }
    if (!more.isEmpty()) {
        put(root.toInt(), catalog.insert(catalog.lastIndexOf(">>"), more));
    }

    const qint64 table = pdf.size() + out.size();
    out += "xref\n";
    for (auto it = places.begin(); it != places.end();) { // those that follow each other in one piece
        auto end = it;
        int count = 0;
        while (end != places.end() && end->first == it->first + count) {
            ++end, ++count;
        }
        out += QByteArray::number(it->first) + ' ' + QByteArray::number(count) + '\n';
        for (; it != end; ++it) {
            out += QByteArray::number(it->second).rightJustified(10, '0') + " 00000 n \n";
        }
    }
    QByteArray trailer = objects.trailer();
    trailer.replace("/Size " + found(trailer, R"(/Size\s+(\d+))"), "/Size " + QByteArray::number(next));
    trailer.insert(trailer.lastIndexOf(">>"), "/Prev " + QByteArray::number(objects.table()) + '\n');
    return out + "trailer\n" + trailer + "\nstartxref\n" + QByteArray::number(table) + "\n%%EOF\n";
}

} // namespace bl::drawing
