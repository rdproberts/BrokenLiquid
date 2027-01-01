#include "board/Marks.h"
#include "kernel/Fonts.h"

#include <QObject>
#include <QPainterPath>
#include <algorithm>
#include <cmath>
#include <map>
#include <mutex>
#include <tuple>
#include <stdexcept>

namespace bl::board {
namespace {
using planar::Area;

// Our pen alphabet. Pairs are x and y on a grid four wide and six high; a and b are one and two below the line, and a space
// lifts the pen.
const char* paths(char16_t c) {
    switch (c) {
    case 'A':
        return "000516364540 0242";
    case 'B':
        return "000636453303 3342311000";
    case 'C':
        return "4536160501103041";
    case 'D':
        return "00062645412000";
    case 'E':
        return "46060040 0333";
    case 'F':
        return "000646 0333";
    case 'G':
        return "45361605011030414323";
    case 'H':
        return "0600 4640 0343";
    case 'I':
        return "1636 2620 1030";
    case 'J':
        return "164641301001";
    case 'K':
        return "0600 0146 2340";
    case 'L':
        return "060040";
    case 'M':
        return "0006234640";
    case 'N':
        return "00064046";
    case 'O':
        return "103041453616050110";
    case 'P':
        return "00063645443303";
    case 'Q':
        return "103041453616050110 2240";
    case 'R':
        return "00063645443303 2340";
    case 'S':
        return "453616050413334241301001";
    case 'T':
        return "0646 2620";
    case 'U':
        return "060110304146";
    case 'V':
        return "062046";
    case 'W':
        return "0610233046";
    case 'X':
        return "0640 0046";
    case 'Y':
        return "062346 2320";
    case 'Z':
        return "06460040";
    case '0':
        return "103041453616050110 0145";
    case '1':
        return "052620 0040";
    case '2':
        return "0516364544330040";
    case '3':
        return "064623334241301001";
    case '4':
        return "3630 360242";
    case '5':
        return "460603334241301001";
    case '6':
        return "453616050110304142331304";
    case '7':
        return "064610";
    case '8':
        return "13334445361605041302011030414233";
    case '9':
        return "011030414536160504133344";
    case 'a':
        return "0314344340 4212011040";
    case 'b':
        return "0600 0314344341301001";
    case 'c':
        return "4334140301103041";
    case 'd':
        return "4640 4334140301103041";
    case 'e':
        return "02424334140301103041";
    case 'f':
        return "20253646 1434";
    case 'g':
        return "44341403011030414a3b1b0a";
    case 'h':
        return "0600 0314344340";
    case 'i':
        return "142420 1030 2626";
    case 'j':
        return "14343a2b1b0a 3636";
    case 'k':
        return "0600 0144 2240";
    case 'l':
        return "16262130";
    case 'm':
        return "0004 03142320 23344340";
    case 'n':
        return "0400 0314344340";
    case 'o':
        return "103041433414030110";
    case 'p':
        return "0b04 0314344341301001";
    case 'q':
        return "4b44 4334140301103041";
    case 'r':
        return "0400 021434";
    case 's':
        return "4414031232413000";
    case 't':
        return "0601103041 0434";
    case 'u':
        return "0401103041 4440";
    case 'v':
        return "042044";
    case 'w':
        return "0410223044";
    case 'x':
        return "0440 0044";
    case 'y':
        return "042044 201b0b";
    case 'z':
        return "04440040";
    case u'Æ':
        return "002646 0242 262040";
    case u'Œ':
        return "2620100105162646 2343 2040";
    case u'ß':
        return "0005162635243342413010";
    case u'Þ':
        return "0006 053544423101";
    case u'æ':
        return "044442020040 2420";
    case u'œ':
        return "0004444222 0040 2420";
    case u'þ':
        return "0b06 0314344341301001";
    case u'Ł':
        return "161040 0234";
    case u'ł':
        return "16262130 1234";
    case u'ı':
        return "142420 1030";
    case u'α':
        return "4431100103143440";
    case u'β':
        return "0b051636352313334241301001";
    case u'γ':
        return "0414232b2044";
    case u'δ':
        return "461605344341301001031434";
    case u'ε':
        return "443414031223 1201103041";
    case u'ζ':
        return "064623011030412b";
    case u'η':
        return "0400 031434434b";
    case u'θ':
        return "103041453616050110 0343";
    case u'ι':
        return "141130";
    case u'κ':
        return "0400 0144 2240";
    case u'λ':
        return "061640 2300";
    case u'ν':
        return "042044";
    case u'ξ':
        return "46061523021130413b 1333";
    case u'ο':
        return "103041433414030110";
    case u'π':
        return "0444 1410 3430";
    case u'ρ':
        return "0b0314344341301001";
    case u'ς':
        return "44341403011030413b";
    case u'σ':
        return "441403011030414334";
    case u'τ':
        return "0444 242130";
    case u'υ':
        return "040110304144";
    case u'φ':
        return "1403011030414334242b";
    case u'χ':
        return "044b 0b44";
    case u'ψ':
        return "040211314244 242b";
    case u'ω':
        return "130201102130414233 2123";
    case u'Δ':
        return "00264000";
    case u'Г':
    case u'Γ':
        return "000646";
    case u'Θ':
        return "103041453616050110 1343";
    case u'Λ':
        return "002640";
    case u'Ξ':
        return "0646 1333 0040";
    case u'Π':
        return "00064640";
    case u'Σ':
        return "4606230040";
    case u'Φ':
        return "140402113142443414 2620";
    case u'Ψ':
        return "060313334346 2620";
    case u'Ω':
        return "00110105163645413140";
    case u'Б':
        return "4606003041423303";
    case u'Д':
        return "0a00404a 0016263640";
    case u'Ж':
        return "0603234346 2620 0003234340";
    case u'И':
        return "06004640";
    case u'Л':
        return "0011264640";
    case u'П':
        return "00064640";
    case u'У':
        return "062346 231000";
    case u'Ц':
        return "06004046 404a";
    case u'Ч':
        return "06031343 4640";
    case u'Ш':
        return "06004046 2620";
    case u'Щ':
        return "060040464a 2620";
    case u'Ъ':
        return "0616103041423313";
    case u'Ы':
        return "060020312303 4640";
    case u'Ь':
        return "06003041423303";
    case u'Э':
        return "0110304145361605 1343";
    case u'Ю':
        return "0600 0323 21253645413021";
    case u'Я':
        return "40461605041343 2300";
    case u'Є':
        return "4536160501103041 0333";
    case u'Ґ':
        return "00064647";
    case u'Ђ':
        return "0636 1610 1334434130";
    case u'Ћ':
        return "0636 1610 13344340";
    case u'Џ':
        return "06004046 202a";
    case u'Њ':
        return "0600 0323 26203041423323";
    case u'Љ':
        return "001126203041423323";
    case u'μ':
        return "040b 0110304144";
    case '+':
        return "0343 2521";
    case '-':
    case u'−':
    case u'–':
    case u'—':
        return "0343";
    case '=':
        return "0444 0242";
    case u'±':
        return "0343 2521 0040";
    case u'×':
        return "0541 0145";
    case u'÷':
        return "0343 2525 2121";
    case '.':
        return "2020";
    case ',':
        return "211a";
    case ':':
        return "2424 2121";
    case ';':
        return "2424 211a";
    case '!':
        return "2622 2020";
    case '?':
        return "0516364544332221 2020";
    case '/':
        return "0046";
    case '\\':
        return "0640";
    case '_':
        return "0040";
    case '|':
        return "2620";
    case '"':
    case u'“':
    case u'”':
    case u'„':
        return "1614 3634";
    case 39:
    case u'’':
    case u'‘':
        return "2614";
    case 96:
        return "1625";
    case '(':
        return "36141230";
    case ')':
        return "16343210";
    case '[':
        return "36161030";
    case ']':
        return "16363010";
    case '{':
        return "36262403222030";
    case '}':
        return "16262443222010";
    case '<':
        return "460340";
    case '>':
        return "064300";
    case '*':
        return "0541 0145 2620";
    case '#':
        return "2610 4630 0444 0242";
    case '%':
        return "0046 0616150506 3141403031";
    case '^':
        return "042644";
    case '~':
        return "02143244";
    case '&':
        return "402303051626351401103043";
    case '@':
        return "40100105163645421314243331";
    case '$':
        return "453616050413334241301001 272a";
    case u'¡':
        return "2024 2626";
    case u'¿':
        return "4130100102132425 2626";
    case u'¢':
        return "4435150402113142 2620";
    case u'¤':
        return "142533221214 1405 3546 1201 3241";
    case u'¥':
        return "062346 2320 0444 0242";
    case u'¦':
        return "2624 2220";
    case u'§':
        return "45361605143342321102143342301001";
    case u'¨':
        return "1616 3636";
    case u'©':
        return "103041453616050110 34141232";
    case u'ª':
        return "363414162636 0333";
    case u'«':
        return "250321 452341";
    case u'¬':
        return "044442";
    case 0xad:
        return "1343";
    case u'®':
        return "103041453616050110 121434332332";
    case u'¯':
        return "0646";
    case u'²':
        return "0616260424";
    case u'³':
        return "06262404 1525";
    case u'´':
        return "1536";
    case u'¶':
        return "202605042346364030";
    case u'¸':
        return "203a2b1b";
    case u'¹':
        return "051614";
    case u'º':
        return "1416363414 0333";
    case u'»':
        return "052301 254321";
    case u'¼':
        return "051614 0046 222141 4240";
    case u'½':
        return "051614 0046 22422040";
    case u'¾':
        return "06262404 1525 0046 222141 4240";
    case u'ẞ':
        return "0005163635133342413010";
    case u'€':
        return "4536160501103041 0434 0232";
    case u'£':
        return "45361615210040 0333";
    case u'°':
        return "1526352415";
    case u'→':
        return "0343 254321";
    case u'←':
        return "0343 250321";
    case u'↑':
        return "2026 042644";
    case u'↓':
        return "2620 022042";
    case u'⌀':
        return "103041453616050110 0046";
    case u'·':
    case u'•':
        return "2323";
    default:
        return nullptr;
    }
}

// As they stand over or under a capital.
const char* accent(char16_t c) {
    switch (c) {
    case 0x300:
        return "1827";
    case 0x301:
        return "2738";
    case 0x302:
        return "072847";
    case 0x303:
        return "07183748";
    case 0x304:
        return "0737";
    case 0x306:
        return "08173748";
    case 0x307:
        return "2727";
    case 0x308:
        return "1717 3737";
    case 0x30a:
        return "1827382918";
    case 0x30b:
        return "0718 3748";
    case 0x30c:
        return "082748";
    case 0x326:
        return "2a1b";
    case 0x327:
        return "203a2b1b";
    case 0x328:
        return "302a3b4b";
    case 0x335:
        return "0333";
    case 0x338:
        return "0046";
    default:
        return nullptr;
    }
}

const char* glyph(QChar c) {
    if (auto p = paths(c.unicode()))
        return p;
    const auto upper = c.toUpper();
    if (auto p = paths(upper.unicode()))
        return p;
    static const QString shapes = QStringLiteral("ΑΒΕΖΗΙΚΜΝΟΡΤΥΧАВЕКМНОРСТХЗІЈЅФ");
    static const QString latin = QStringLiteral("ABEZHIKMNOPTYXABEKMHOPCTX3IJSΦ");
    const auto index = shapes.indexOf(upper);
    if (index >= 0)
        return paths(latin[index].unicode());
    throw std::invalid_argument(
        QObject::tr("The pen does not know the letter %1. Choose a font of the computer.").arg(c).toStdString());
}

int topOf(const char* pen) {
    int top = 0;
    for (; *pen; ++pen) {
        if (*pen != ' ' && *++pen < 'a') top = std::max(top, *pen - '0');
    }
    return top;
}

QString words(const PrintText& t) {
    return t.displayed.isNull() ? t.text : t.displayed;
}
Point place(Point p, const PrintText& t, bool bottom) {
    if (bottom) p.x = -p.x;
    return t.at + planar::turned(p, t.angle);
}

// --- with the pen --------------------------------------------------------------------------------------------------

struct Letter {
    QString marks; // the letter and its accents
    Point at;      // its middle, from that of the text while this is upright
};

// In lines, one under another and each about its middle. All letters take as much room.
std::vector<Letter> lettersOf(const PrintText& t) {
    QString s = words(t).normalized(QString::NormalizationForm_D);
    static const std::vector<std::pair<QChar, QString>> others{
        {u'Ø', QStringLiteral("O\u0338")}, {u'ø', QStringLiteral("o\u0338")},
        {u'Đ', QStringLiteral("D\u0335")}, {u'đ', QStringLiteral("d\u0335")}, {u'Ð', QStringLiteral("D\u0335")}, {u'ð', QStringLiteral("d\u0335")},
        {u'Ħ', QStringLiteral("H\u0335")}, {u'ħ', QStringLiteral("h\u0335")}, {u'Ŧ', QStringLiteral("T\u0335")}, {u'ŧ', QStringLiteral("t\u0335")},
        {u'ŋ', QStringLiteral("n")},       {u'Ŋ', QStringLiteral("N")},       {u'ĸ', QStringLiteral("k")},       {u'ſ', QStringLiteral("s")},
        {u'Ĳ', QStringLiteral("IJ")},      {u'ĳ', QStringLiteral("ij")},      {u'ŉ', QStringLiteral("'n")},      {u'Ŀ', QStringLiteral("L·")},
        {u'ŀ', QStringLiteral("l·")},      {u'µ', QStringLiteral("μ")}};
    for (const auto& [letter, as] : others) s.replace(letter, as);
    const double unit = double(t.height) / 6.0, advance = std::max(6.0 * unit, 4.0 * unit + 1.5 * double(t.width));
    std::vector<Letter> out;
    const QStringList lines = s.split(QLatin1Char('\n'));
    for (qsizetype row = 0; row < lines.size(); ++row) {
        const QString& line = lines[row];
        const auto count = std::ranges::count_if(line, [](QChar c) { return !c.isMark(); });
        const Length y = std::llround((double(lines.size() - 1) * 0.5 - double(row)) * 12.0 * unit);
        double x = -0.5 * double(count + 1) * advance;
        bool isFirst = true;
        for (const QChar c : line) {
            if (!c.isMark()) x += advance;
            if (c.isSpace()) {
                isFirst = true;
            } else if (c.isMark() && !isFirst) {
                out.back().marks += c;
            } else {
                out.push_back({c, {std::llround(x), y}});
                isFirst = false;
            }
        }
    }
    return out;
}

// One letter, with its middle in (0, 0).
std::vector<PrintLine> strokesOf(const QString& letter, const PrintText& like, bool bottom) {
    PrintText t = like;
    t.at = {};
    const double unit = double(t.height) / 6.0;
    std::vector<PrintLine> out;
    const QChar base = letter[0];
    const bool hasAccent = std::ranges::any_of(letter, [](QChar c) { return c.combiningClass() == 230; }); // above it, in place of a dot
    const char* shape = hasAccent && base == QLatin1Char('i') ? "142420 1030" : hasAccent && base == QLatin1Char('j') ? "14343a2b1b0a" : base.isMark() ? nullptr : glyph(base);
    const double size = base.isLower() && base.script() == QChar::Script_Cyrillic ? 2.0 / 3.0 : 1.0; // small block letters are low capitals
    const double lower = shape ? 6.0 - topOf(shape) * size : 0.0;                                       // than a capital
    for (const QChar c : letter) {
        const char* pen = c.isMark() ? accent(c.unicode()) : shape;
        if (!pen) {
            throw std::invalid_argument(QObject::tr("The pen does not know an accent of this text. Choose a font of the computer.").toStdString());
        }
        const auto height = [&](double y) {
            if (!c.isMark()) return y * size;
            if (c.unicode() == 0x338) return y * (6.0 - lower) / 6.0;                                // right through it
            if (c.unicode() == 0x335) return y + (lower == 0.0 && base.isLower() ? 2.0 : 0.0);       // through its stem
            return c.combiningClass() == 230 ? y - lower : y;
        };
        std::optional<Point> last;
        for (; *pen; ++pen) {
            if (*pen == ' ') {
                last.reset();
                continue;
            }
            const int x = *pen++ - '0', y = *pen >= 'a' ? 'a' - *pen - 1 : *pen - '0';
            const Point p = place({std::llround((x - 2) * unit), std::llround((height(y) - 3.0) * unit)}, t, bottom);
            if (last) out.push_back({*last, p, t.width});
            last = p;
        }
    }
    return out;
}

std::vector<PrintLine> dimensionLines(const PrintText& t, bool bottom) { // under its text, with a stroke through both ends
    std::vector<PrintLine> out;
    if (t.span <= 0) return out;
    const auto add = [&](Point a, Point b) { out.push_back({place(a, t, bottom), place(b, t, bottom), t.width}); };
    const Length y = -t.height, part = t.height / 3;
    add({-t.span / 2, y}, {t.span / 2, y});
    for (const Length x : {-t.span / 2, t.span / 2}) add({x - part, y - part}, {x + part, y + part});
    return out;
}

Area inkOf(const std::vector<PrintLine>& strokes) {
    std::vector<Area> all;
    for (const PrintLine& l : strokes) all.push_back(Area::track(l.from, l.to, (l.width + 1) / 2));
    return Area::join(all);
}

// Joining the strokes of a letter takes a while, and a board has thousands of labels with the same few letters.
Area letterInk(const QString& letter, const PrintText& like, bool bottom) {
    static std::mutex lock;
    static std::map<std::tuple<QString, Length, Length, double, bool>, Area> known;
    const auto key = std::tuple(letter, like.height, like.width, like.angle, bottom);
    {
        const std::lock_guard guard(lock);
        if (const auto it = known.find(key); it != known.end()) return it->second;
    }
    Area ink = inkOf(strokesOf(letter, like, bottom));
    const std::lock_guard guard(lock);
    if (known.size() > 5000) known.clear();
    known.emplace(key, ink);
    return ink;
}

// --- with a font ---------------------------------------------------------------------------------------------------

Area filled(const PrintText& t, bool bottom) {
    sketch::Text text;
    text.text = words(t).toStdString();
    text.font = t.font.toStdString();
    text.height = planar::toMm(t.height);
    std::string error, left;
    if (!kernel::layoutText(text, &error, &left))
        throw std::invalid_argument(error);
    if (!left.empty())
        throw std::invalid_argument(
            QObject::tr("This font cannot draw %1.").arg(QString::fromStdString(left)).toStdString());
    QPainterPath path;
    for (const auto& g : text.glyphs) {
        const auto at = [&](sketch::P2 p) { return QPointF(p.x + g.x, p.y - g.y); };
        for (const auto& c : g.contours) {
            if (c.poles.empty())
                continue;
            path.moveTo(at(c.poles.front()));
            for (size_t i = 1; i + c.degree <= c.poles.size(); i += c.degree) {
                if (c.degree == 1)
                    path.lineTo(at(c.poles[i]));
                else if (c.degree == 2)
                    path.quadTo(at(c.poles[i]), at(c.poles[i + 1]));
                else
                    path.cubicTo(at(c.poles[i]), at(c.poles[i + 1]), at(c.poles[i + 2]));
            }
            path.closeSubpath();
        }
    }
    const auto centre = path.boundingRect().center();
    std::vector<planar::Ring> rings;
    for (const auto& loop : path.toSubpathPolygons(QTransform::fromScale(1000, 1000))) {
        auto& ring = rings.emplace_back();
        for (const auto& p : loop) {
            const auto q = p / 1000. - centre;
            ring.push_back(place({planar::fromMm(q.x()), planar::fromMm(q.y())}, t, bottom));
        }
    }
    return Area::clean(rings);
}
} // namespace

std::vector<PrintLine> lettering(const PrintText& t, bool bottom) {
    std::vector<PrintLine> out;
    for (const Letter& letter : lettersOf(t)) {
        const Point at = place(letter.at, t, bottom);
        for (const PrintLine& l : strokesOf(letter.marks, t, bottom)) out.push_back({l.from + at, l.to + at, l.width});
    }
    std::ranges::copy(dimensionLines(t, bottom), std::back_inserter(out));
    return out;
}

Area textInk(const PrintText& t, bool bottom) {
    if (!t.font.isEmpty() && t.font != kPen) return filled(t, bottom);
    std::vector<Area> all;
    for (const Letter& letter : lettersOf(t)) all.push_back(letterInk(letter.marks, t, bottom).moved(place(letter.at, t, bottom)));
    if (t.span > 0) all.push_back(inkOf(dimensionLines(t, bottom)));
    return Area::join(all);
}

} // namespace bl::board
