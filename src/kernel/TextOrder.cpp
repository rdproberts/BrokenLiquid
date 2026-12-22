#include "kernel/TextOrder.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <iterator>
#include <utility>

namespace bl::kernel {
namespace {

bool between(char32_t ch, char32_t first, char32_t last) { return ch >= first && ch <= last; }

} // namespace

bool isMark(char32_t ch) {
    return between(ch, 0x0300, 0x036F) || between(ch, 0x0591, 0x05BD) || ch == 0x05BF || between(ch, 0x05C1, 0x05C2) ||
           between(ch, 0x05C4, 0x05C5) || ch == 0x05C7 || between(ch, 0x0610, 0x061A) || between(ch, 0x064B, 0x065F) ||
           ch == 0x0670 || between(ch, 0x06D6, 0x06DC) || between(ch, 0x06DF, 0x06E4) || between(ch, 0x06E7, 0x06E8) ||
           between(ch, 0x06EA, 0x06ED);
}

bool isArabic(char32_t ch) {
    return !isMark(ch) && (between(ch, 0x0620, 0x06EF) || between(ch, 0x06FA, 0x06FF) || between(ch, 0xFB50, 0xFDFF) || between(ch, 0xFE80, 0xFEFC));
}

namespace {

// --- Arabic letters joined ------------------------------------------------------------------------

// A letter's shapes stand in a row in Unicode: alone, joined to the letter before it, and for those
// that join on both sides, to the one after it and to both.
struct Joined {
    char32_t letter;
    char32_t alone;
    int shapes; // 1: joins nothing, 2: only the letter before it, 4: both
};
constexpr std::array<Joined, 51> kJoined{{
    {0x0621, 0xFE80, 1}, {0x0622, 0xFE81, 2}, {0x0623, 0xFE83, 2}, {0x0624, 0xFE85, 2}, {0x0625, 0xFE87, 2},
    {0x0626, 0xFE89, 4}, {0x0627, 0xFE8D, 2}, {0x0628, 0xFE8F, 4}, {0x0629, 0xFE93, 2}, {0x062A, 0xFE95, 4},
    {0x062B, 0xFE99, 4}, {0x062C, 0xFE9D, 4}, {0x062D, 0xFEA1, 4}, {0x062E, 0xFEA5, 4}, {0x062F, 0xFEA9, 2},
    {0x0630, 0xFEAB, 2}, {0x0631, 0xFEAD, 2}, {0x0632, 0xFEAF, 2}, {0x0633, 0xFEB1, 4}, {0x0634, 0xFEB5, 4},
    {0x0635, 0xFEB9, 4}, {0x0636, 0xFEBD, 4}, {0x0637, 0xFEC1, 4}, {0x0638, 0xFEC5, 4}, {0x0639, 0xFEC9, 4},
    {0x063A, 0xFECD, 4}, {0x0641, 0xFED1, 4}, {0x0642, 0xFED5, 4}, {0x0643, 0xFED9, 4}, {0x0644, 0xFEDD, 4},
    {0x0645, 0xFEE1, 4}, {0x0646, 0xFEE5, 4}, {0x0647, 0xFEE9, 4}, {0x0648, 0xFEED, 2}, {0x0649, 0xFEEF, 2},
    {0x064A, 0xFEF1, 4}, {0x0679, 0xFB66, 4}, {0x067E, 0xFB56, 4}, {0x0686, 0xFB7A, 4}, {0x0688, 0xFB88, 2},
    {0x0691, 0xFB8C, 2}, {0x0698, 0xFB8A, 2}, {0x06A9, 0xFB8E, 4}, {0x06AF, 0xFB92, 4}, {0x06BA, 0xFB9E, 2},
    {0x06BE, 0xFBAA, 4}, {0x06C1, 0xFBA6, 4}, {0x06CC, 0xFBFC, 4}, {0x06D2, 0xFBAE, 2}, {0x0671, 0xFB50, 2},
    {0x06D5, 0xFEE9, 2},
}};
const Joined* joinedShapes(char32_t ch) {
    const auto it = std::find_if(kJoined.begin(), kJoined.end(), [ch](const Joined& j) { return j.letter == ch; });
    return it == kJoined.end() ? nullptr : &*it;
}
constexpr char32_t kTatweel = 0x0640, kZeroWidthJoiner = 0x200D; // join on both sides

bool joinsNext(char32_t ch) {
    const Joined* j = joinedShapes(ch);
    return ch == kTatweel || ch == kZeroWidthJoiner || (j && j->shapes == 4);
}
bool joinsBefore(char32_t ch) {
    const Joined* j = joinedShapes(ch);
    return ch == kTatweel || ch == kZeroWidthJoiner || (j && j->shapes >= 2);
}

std::vector<char32_t> joinArabic(const std::vector<char32_t>& line, const std::function<bool(char32_t)>& has) {
    const auto letter = [&line](size_t from, int step) -> char32_t { // the next one that is no mark
        for (size_t i = from + static_cast<size_t>(step); i < line.size(); i += static_cast<size_t>(step)) {
            if (!isMark(line[i])) {
                return line[i];
            }
        }
        return 0;
    };
    std::vector<char32_t> out;
    for (size_t i = 0; i < line.size(); ++i) {
        const char32_t ch = line[i];
        const Joined* shapes = joinedShapes(ch);
        if (!shapes) {
            out.push_back(ch);
            continue;
        }
        const bool before = shapes->shapes >= 2 && joinsNext(letter(i, -1));
        const char32_t next = i + 1 < line.size() ? line[i + 1] : 0;
        if (ch == 0x0644) { // lam and an alef are one letter
            const char32_t both = next == 0x0622 ? 0xFEF5 : next == 0x0623 ? 0xFEF7 : next == 0x0625 ? 0xFEF9 : next == 0x0627 ? 0xFEFB : 0;
            if (both && has(both + (before ? 1 : 0))) {
                out.push_back(both + (before ? 1 : 0));
                ++i;
                continue;
            }
        }
        const bool after = shapes->shapes == 4 && joinsBefore(letter(i, 1));
        const char32_t shape = shapes->alone + (before && after ? 3 : after ? 2 : before ? 1 : 0);
        out.push_back(has(shape) ? shape : ch);
    }
    return out;
}

// --- Right to left --------------------------------------------------------------------------------

enum class Way { Left, Right, Arabic, Digit, ArabicDigit, Mark, Separator, Sign, Neutral };

Way wayOf(char32_t ch) {
    if (isMark(ch)) {
        return Way::Mark;
    }
    if (between(ch, '0', '9') || between(ch, 0x06F0, 0x06F9)) {
        return Way::Digit;
    }
    if (between(ch, 0x0660, 0x0669) || ch == 0x066B || ch == 0x066C) {
        return Way::ArabicDigit;
    }
    if (ch == 0x200F || between(ch, 0x0590, 0x05FF) || between(ch, 0x07C0, 0x085F) || between(ch, 0xFB1D, 0xFB4F)) {
        return Way::Right;
    }
    if (between(ch, 0x0600, 0x07BF) || between(ch, 0x0860, 0x08FF) || between(ch, 0xFB50, 0xFDFF) || between(ch, 0xFE70, 0xFEFE)) {
        return ch == 0x060C ? Way::Separator : Way::Arabic;
    }
    if (ch == '+' || ch == '-' || ch == '/' || ch == '.' || ch == ',' || ch == ':' || ch == 0x00A0) {
        return Way::Separator; // between digits part of the number
    }
    if (ch == '#' || ch == '$' || ch == '%' || between(ch, 0x00A2, 0x00A5) || ch == 0x00B0 || ch == 0x00B1 || ch == 0x066A ||
        between(ch, 0x20A0, 0x20CF)) {
        return Way::Sign; // beside digits part of the number
    }
    const bool letter = between(ch, 'A', 'Z') || between(ch, 'a', 'z') || ch == 0x00AA || ch == 0x00B5 || ch == 0x00BA || ch == 0x200E ||
                        (ch >= 0x00C0 && ch != 0x00D7 && ch != 0x00F7 && !between(ch, 0x2000, 0x2BFF) && !between(ch, 0x3000, 0x3004) &&
                         !between(ch, 0x3008, 0x3020) && !between(ch, 0xFE00, 0xFE6F) && !between(ch, 0x1F000, 0x1FAFF));
    return letter ? Way::Left : Way::Neutral;
}

char32_t mirrored(char32_t ch) {
    static constexpr std::array<std::pair<char32_t, char32_t>, 6> pairs{
        {{'(', ')'}, {'[', ']'}, {'{', '}'}, {'<', '>'}, {0x00AB, 0x00BB}, {0x2039, 0x203A}}};
    for (const auto& [a, b] : pairs) {
        if (ch == a || ch == b) {
            return ch == a ? b : a;
        }
    }
    return ch;
}

} // namespace

// The Unicode rules for a line of one paragraph without explicit directions (UAX 9, levels 0 to 2).
std::vector<char32_t> setInOrder(std::vector<char32_t> line, const std::function<bool(char32_t)>& has) {
    line = joinArabic(line, has);
    const size_t n = line.size();
    std::vector<Way> way(n);
    std::transform(line.begin(), line.end(), way.begin(), wayOf);
    const auto rightward = [](Way w) { return w == Way::Right || w == Way::Arabic; };
    if (std::none_of(way.begin(), way.end(), [&](Way w) { return rightward(w) || w == Way::ArabicDigit; })) {
        return line;
    }
    const auto strong = std::find_if(way.begin(), way.end(), [&](Way w) { return rightward(w) || w == Way::Left; });
    const Way base = strong != way.end() && rightward(*strong) ? Way::Right : Way::Left;

    // Marks go with their letter; numbers take their signs, and follow the letters before them.
    std::vector<bool> mark(n);
    for (size_t i = 0; i < n; ++i) {
        if ((mark[i] = way[i] == Way::Mark)) {
            way[i] = i ? way[i - 1] : base;
        }
    }
    Way before = base;
    for (Way& w : way) {
        if (rightward(w) || w == Way::Left) {
            before = w;
        } else if (w == Way::Digit && before == Way::Arabic) {
            w = Way::ArabicDigit;
        }
    }
    for (size_t i = 1; i + 1 < n; ++i) {
        if (way[i] == Way::Separator && way[i - 1] == way[i + 1] && (way[i - 1] == Way::Digit || way[i - 1] == Way::ArabicDigit)) {
            way[i] = way[i - 1];
        }
    }
    for (size_t i = 0; i < n; ++i) {
        if (way[i] == Way::Sign && i && way[i - 1] == Way::Digit) {
            way[i] = Way::Digit;
        }
    }
    for (size_t i = n; i-- > 0;) {
        if (way[i] == Way::Sign && i + 1 < n && way[i + 1] == Way::Digit) {
            way[i] = Way::Digit;
        }
    }
    before = base;
    for (Way& w : way) {
        if (w == Way::Arabic) {
            w = Way::Right;
        } else if (w == Way::Separator || w == Way::Sign) {
            w = Way::Neutral;
        }
        if (w == Way::Right || w == Way::Left) {
            before = w;
        } else if (w == Way::Digit && before == Way::Left) {
            w = Way::Left;
        }
    }
    // Spaces and punctuation between two words of one direction go that way, others the line's.
    for (size_t i = 0; i < n;) {
        if (way[i] != Way::Neutral) {
            ++i;
            continue;
        }
        size_t j = i;
        while (j < n && way[j] == Way::Neutral) {
            ++j;
        }
        const auto side = [](Way w) { return w == Way::Left ? Way::Left : Way::Right; };
        const Way a = i ? side(way[i - 1]) : base, b = j < n ? side(way[j]) : base;
        std::fill(way.begin() + static_cast<std::ptrdiff_t>(i), way.begin() + static_cast<std::ptrdiff_t>(j), a == b ? a : base);
        i = j;
    }
    std::vector<int> level(n);
    for (size_t i = 0; i < n; ++i) {
        const bool digits = way[i] == Way::Digit || way[i] == Way::ArabicDigit;
        level[i] = base == Way::Right ? (way[i] == Way::Right ? 1 : 2) : (digits ? 2 : way[i] == Way::Right ? 1 : 0);
    }
    for (size_t i = n; i-- > 0 && line[i] == U' ';) {
        level[i] = base == Way::Right ? 1 : 0;
    }

    std::vector<size_t> order(n);
    for (size_t i = 0; i < n; ++i) {
        order[i] = i;
    }
    for (int l = 2; l >= 1; --l) {
        for (size_t i = 0; i < n;) {
            size_t j = i;
            while (j < n && level[order[j]] >= l) {
                ++j;
            }
            std::reverse(order.begin() + static_cast<std::ptrdiff_t>(i), order.begin() + static_cast<std::ptrdiff_t>(j));
            i = j + 1;
        }
    }
    std::vector<char32_t> out;
    std::vector<char32_t> marks; // turned round with their letter: they still come after it
    for (const size_t i : order) {
        const bool turned = level[i] % 2 == 1;
        if (turned && mark[i]) {
            marks.insert(marks.begin(), line[i]);
            continue;
        }
        out.push_back(turned ? mirrored(line[i]) : line[i]);
        out.insert(out.end(), marks.begin(), marks.end());
        marks.clear();
    }
    out.insert(out.end(), marks.begin(), marks.end());
    return out;
}

bool isInvisible(char32_t ch) {
    return ch < 0x20 || between(ch, 0x7F, 0x9F) || ch == 0x00AD || ch == 0x061C || between(ch, 0x200B, 0x200F) ||
           between(ch, 0x202A, 0x202E) || between(ch, 0x2060, 0x206F) || between(ch, 0xFE00, 0xFE0F) || ch == 0xFEFF ||
           between(ch, 0xE0000, 0xE0FFF);
}

const char* needsComposing(char32_t ch) {
    struct Script {
        char32_t first, last;
        const char* name;
    };
    static constexpr std::array<Script, 15> scripts{{{0x0700, 0x074F, "Syriac"}, {0x0780, 0x07BF, "Thaana"}, {0x07C0, 0x07FF, "N'Ko"},
                                      {0x0900, 0x097F, "Devanagari"}, {0x0980, 0x09FF, "Bengali"}, {0x0A00, 0x0A7F, "Gurmukhi"},
                                      {0x0A80, 0x0AFF, "Gujarati"}, {0x0B00, 0x0B7F, "Oriya"}, {0x0B80, 0x0BFF, "Tamil"},
                                      {0x0C00, 0x0C7F, "Telugu"}, {0x0C80, 0x0CFF, "Kannada"}, {0x0D00, 0x0D7F, "Malayalam"},
                                      {0x0D80, 0x0DFF, "Sinhala"}, {0x0F00, 0x109F, "Tibetan and Burmese"}, {0x1780, 0x17FF, "Khmer"}}};
    for (const Script& s : scripts) {
        if (between(ch, s.first, s.last)) {
            return s.name;
        }
    }
    return nullptr;
}

} // namespace bl::kernel
