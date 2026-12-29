#include "kernel/Fonts.h"
#include "kernel/TextOrder.h"

#include <Font_FTFont.hxx>
#include <Font_FontMgr.hxx>
#include <Font_SystemFont.hxx>
#include <NCollection_Sequence.hxx>
#include <NCollection_UtfIterator.hxx>
#include <TCollection_HAsciiString.hxx>

#include <ft2build.h>
#include FT_OUTLINE_H

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <mutex>
#include <set>

namespace bl::kernel {

namespace {

using sketch::Glyph;
using sketch::P2;
using sketch::TextContour;

// Outlines are taken at this size (pixels to the em at 72 dpi; FreeType gives them in 1/64 pixel)
// and scaled to the text: large enough that the 1/64 steps are far below anything that matters.
constexpr unsigned kPixels = 1024;

std::mutex g_lock; // the font manager and the fonts are not for two threads at once

struct Loaded {
    occ::handle<Font_FTFont> font;
    std::string family;
};

Loaded open(const occ::handle<Font_SystemFont>& found, Font_FontAspect aspect) {
    Loaded out;
    Font_FTFontParams params(kPixels, 72u);
    bool synthesize = false;
    int face = 0;
    const TCollection_AsciiString& path = found->FontPathAny(aspect, synthesize, face);
    params.ToSynthesizeItalic = synthesize;
    occ::handle<Font_FTFont> font = new Font_FTFont();
    font->SetUseUnicodeSubsetFallback(false); // fontWith() does that, and says when there is none
    if (path.IsEmpty() || !font->Init(path, params, face)) {
        return out;
    }
    out.font = font;
    out.family = found->FontName().ToCString();
    return out;
}

// Fonts opened before, by family and style.
Loaded fontFor(const std::string& family, bool bold, bool italic) {
    static std::map<std::tuple<std::string, bool, bool>, Loaded> opened;
    const auto key = std::make_tuple(family, bold, italic);
    if (const auto it = opened.find(key); it != opened.end()) {
        return it->second;
    }
    const occ::handle<Font_FontMgr> manager = Font_FontMgr::GetInstance();
    Font_FontAspect aspect = bold && italic ? Font_FA_BoldItalic : bold ? Font_FA_Bold : italic ? Font_FA_Italic : Font_FA_Regular;
    const occ::handle<Font_SystemFont> found =
        manager->FindFont(TCollection_AsciiString(family.empty() ? "sans-serif" : family.c_str()), Font_StrictLevel_Any, aspect, false);
    Loaded out;
    if (found.IsNull()) {
        return out;
    }
    out = open(found, aspect);
    if (!out.font.IsNull()) {
        opened[key] = out;
    }
    return out;
}

std::set<std::string> installedFamilies() {
    NCollection_Sequence<occ::handle<TCollection_HAsciiString>> names;
    Font_FontMgr::GetInstance()->GetAvailableFontsNames(names);
    std::set<std::string> out;
    for (const auto& n : names) {
        if (!n.IsNull() && n->Length() > 0) {
            out.insert(n->ToCString());
        }
    }
    return out;
}

// A font that has a character the text's own lacks: the one the system keeps for its writing system, or one of
// the fonts made of symbols. Null if there is none.
occ::handle<Font_FTFont> fontWith(char32_t ch, bool bold, bool italic) {
    static std::map<int, Loaded> ofSubset;
    const Font_UnicodeSubset subset = Font_FTFont::CharSubset(ch);
    if (subset != Font_UnicodeSubset_Western) {
        const auto [it, fresh] = ofSubset.try_emplace(static_cast<int>(subset));
        if (fresh) {
            Font_FontAspect aspect = Font_FA_Regular;
            if (const occ::handle<Font_SystemFont> found = Font_FontMgr::GetInstance()->FindFallbackFont(subset, aspect); !found.IsNull()) {
                it->second = open(found, aspect);
            }
        }
        if (!it->second.font.IsNull() && it->second.font->HasSymbol(ch)) {
            return it->second.font;
        }
    }
    static const std::set<std::string> installed = installedFamilies();
    for (const char* family : {"Segoe UI", "Segoe UI Symbol", "Segoe UI Historic", "Segoe UI Emoji", "Arial Unicode MS", "Apple Symbols", "DejaVu Sans",
                               "Noto Sans", "Noto Sans Symbols", "Noto Sans Symbols2", "Noto Emoji", "FreeSans"}) {
        if (!installed.contains(family)) {
            continue;
        }
        const Loaded other = fontFor(family, bold, italic);
        if (!other.font.IsNull() && other.font->HasSymbol(ch)) {
            return other.font;
        }
    }
    return {};
}

// A character as a message shows it: itself, and its number.
std::string named(char32_t ch) {
    std::string out;
    if (ch < 0x80) {
        out += static_cast<char>(ch);
    } else if (ch < 0x800) {
        out += {static_cast<char>(0xC0 | (ch >> 6)), static_cast<char>(0x80 | (ch & 0x3F))};
    } else if (ch < 0x10000) {
        out += {static_cast<char>(0xE0 | (ch >> 12)), static_cast<char>(0x80 | ((ch >> 6) & 0x3F)), static_cast<char>(0x80 | (ch & 0x3F))};
    } else {
        out += {static_cast<char>(0xF0 | (ch >> 18)), static_cast<char>(0x80 | ((ch >> 12) & 0x3F)),
                static_cast<char>(0x80 | ((ch >> 6) & 0x3F)), static_cast<char>(0x80 | (ch & 0x3F))};
    }
    char number[16];
    std::snprintf(number, sizeof number, " (U+%04X)", static_cast<unsigned>(ch));
    return out + number;
}

// A contour as FreeType walks it: Bezier pieces of degree 1 to 3 end to end.
struct Piece {
    int degree;
    P2 a, b, c, d; // start, controls, end (a and the last used)
};
struct Walk {
    std::vector<std::vector<Piece>> contours;
    P2 at;
};
P2 toP2(const FT_Vector* v) { return {v->x / 64.0, v->y / 64.0}; }

int moveTo(const FT_Vector* to, void* user) {
    auto* w = static_cast<Walk*>(user);
    w->contours.emplace_back();
    w->at = toP2(to);
    return 0;
}
int lineTo(const FT_Vector* to, void* user) {
    auto* w = static_cast<Walk*>(user);
    const P2 b = toP2(to);
    if (!w->contours.empty() && std::hypot(b.x - w->at.x, b.y - w->at.y) > 1e-9) {
        w->contours.back().push_back({1, w->at, b, {}, {}});
    }
    w->at = b;
    return 0;
}
int conicTo(const FT_Vector* control, const FT_Vector* to, void* user) {
    auto* w = static_cast<Walk*>(user);
    const P2 c = toP2(control), b = toP2(to);
    if (!w->contours.empty()) {
        w->contours.back().push_back({2, w->at, c, b, {}});
    }
    w->at = b;
    return 0;
}
int cubicTo(const FT_Vector* c1, const FT_Vector* c2, const FT_Vector* to, void* user) {
    auto* w = static_cast<Walk*>(user);
    const P2 b = toP2(to);
    if (!w->contours.empty()) {
        w->contours.back().push_back({3, w->at, toP2(c1), toP2(c2), b});
    }
    w->at = b;
    return 0;
}

// The pieces of one contour at one degree (the highest among them; lower ones raised to it),
// scaled, as the poles of a loop.
TextContour contourOf(const std::vector<Piece>& pieces, double scale) {
    TextContour out;
    for (const Piece& p : pieces) {
        out.degree = std::max(out.degree, p.degree);
    }
    auto lerp = [](P2 a, P2 b, double t) { return a + (b - a) * t; };
    out.poles.push_back(pieces.front().a * scale);
    for (const Piece& p : pieces) {
        std::vector<P2> poles; // after the start
        if (p.degree == 1) {
            for (int i = 1; i <= out.degree; ++i) {
                poles.push_back(lerp(p.a, p.b, static_cast<double>(i) / out.degree));
            }
        } else if (p.degree == 2 && out.degree == 3) {
            poles = {lerp(p.a, p.b, 2.0 / 3.0), lerp(p.c, p.b, 2.0 / 3.0), p.c};
        } else if (p.degree == 2) {
            poles = {p.b, p.c};
        } else {
            poles = {p.b, p.c, p.d};
        }
        for (const P2& q : poles) {
            out.poles.push_back(q * scale);
        }
    }
    out.poles.back() = out.poles.front(); // closed exactly
    return out;
}

// The outline of one character the font has, scaled; nothing for a space.
std::vector<TextContour> outlineOf(Font_FTFont& font, char32_t ch, double scale) {
    std::vector<TextContour> out;
    const FT_Outline* outline = font.renderGlyphOutline(ch);
    if (!outline || outline->n_points == 0) {
        return out;
    }
    FT_Outline_Funcs funcs{};
    funcs.move_to = moveTo;
    funcs.line_to = lineTo;
    funcs.conic_to = conicTo;
    funcs.cubic_to = cubicTo;
    Walk walk;
    if (FT_Outline_Decompose(const_cast<FT_Outline*>(outline), &funcs, &walk) != 0) {
        return out;
    }
    for (std::vector<Piece>& pieces : walk.contours) {
        // FreeType closes a contour only with the piece it was given; close the rest with a line.
        if (!pieces.empty()) {
            const Piece& last = pieces.back();
            const P2 end = last.degree == 1 ? last.b : last.degree == 2 ? last.c : last.d;
            const P2 start = pieces.front().a;
            if (std::hypot(end.x - start.x, end.y - start.y) > 1e-9) {
                pieces.push_back({1, end, start, {}, {}});
            }
        }
        if (pieces.size() >= 2 || (pieces.size() == 1 && pieces.front().degree > 1)) {
            out.push_back(contourOf(pieces, scale));
        }
    }
    return out;
}

// How tall the font's capitals stand, in its pixels.
double capitalHeight(Font_FTFont& font) {
    for (char32_t ch : {U'H', U'I', U'E'}) {
        if (!font.HasSymbol(ch)) {
            continue;
        }
        const FT_Outline* outline = font.renderGlyphOutline(ch);
        if (!outline || outline->n_points == 0) {
            continue;
        }
        double top = 0.0;
        for (int i = 0; i < outline->n_points; ++i) {
            top = std::max(top, outline->points[i].y / 64.0);
        }
        if (top > 0.0) {
            return top;
        }
    }
    return std::max(1.0, 0.7 * font.Ascender());
}

} // namespace

std::vector<std::string> fontFamilies() {
    std::lock_guard<std::mutex> lock(g_lock);
    const std::set<std::string> sorted = installedFamilies();
    return {sorted.begin(), sorted.end()};
}

bool layoutText(sketch::Text& text, std::string* error, std::string* left) {
    std::lock_guard<std::mutex> lock(g_lock);
    const Loaded loaded = fontFor(text.font, text.bold, text.italic);
    if (loaded.font.IsNull()) {
        if (error) {
            *error = "no font is installed";
        }
        return false;
    }
    Font_FTFont& font = *loaded.font;
    text.font = loaded.family;
    const double height = text.height > 0.0 && std::isfinite(text.height) ? text.height : 5.0;
    const double scale = height / capitalHeight(font);
    const double lineSpacing = font.LineSpacing() * scale;

    std::vector<std::vector<char32_t>> lines(1);
    for (NCollection_UtfIterator<char> it(text.text.c_str()); *it != 0; ++it) {
        if (*it == U'\n') {
            lines.emplace_back();
        } else if (*it != U'\r') {
            lines.back().push_back(*it == U'\t' ? U' ' : *it);
        }
    }
    text.glyphs.clear();
    std::vector<char32_t> missing;
    const char* unsupported = nullptr;
    const auto has = [&font](char32_t ch) { return font.HasSymbol(ch); };
    for (size_t line = 0; line < lines.size(); ++line) {
        std::vector<char32_t> chars = setInOrder(std::move(lines[line]), has);
        std::erase_if(chars, isInvisible);
        double x = 0.0;
        bool afterArabic = false, raised = false;
        for (size_t i = 0; i < chars.size(); ++i) {
            char32_t ch = chars[i];
            if (ch == 0x00A0 || (ch >= 0x2000 && ch <= 0x200A) || ch == 0x202F || ch == 0x205F) {
                ch = font.HasSymbol(ch) ? ch : U' '; // some fonts only have the plain space
            }
            if (const char* script = needsComposing(ch)) {
                unsupported = script;
                continue;
            }
            const char32_t next = i + 1 < chars.size() ? chars[i + 1] : 0;
            occ::handle<Font_FTFont> own = loaded.font;
            if (!font.HasSymbol(ch)) {
                own = fontWith(ch, text.bold, text.italic);
                if (own.IsNull()) {
                    if (std::find(missing.begin(), missing.end(), ch) == missing.end()) {
                        missing.push_back(ch);
                    }
                    continue;
                }
            }
            Glyph g;
            g.x = x;
            g.y = static_cast<double>(line) * lineSpacing;
            g.advance = own->AdvanceX(ch, own == loaded.font && font.HasSymbol(next) ? next : 0) * scale;
            g.contours = outlineOf(*own, ch, scale);
            // The strokes that join Arabic letters lie over each other edge on edge, where nobody can say
            // which outline crosses which: every other letter stands a thousandth higher.
            if (!isMark(ch)) {
                raised = isArabic(ch) && afterArabic && !raised;
                afterArabic = isArabic(ch);
            }
            if (raised) {
                for (TextContour& contour : g.contours) {
                    for (P2& p : contour.poles) {
                        p.y += 1e-3 * text.height;
                    }
                }
            }
            x += g.advance;
            text.glyphs.push_back(std::move(g));
        }
    }
    if (left) {
        left->clear();
        if (unsupported) {
            *left = std::string(unsupported) + " letters cannot be set yet";
        } else if (!missing.empty()) {
            *left = "no font on this computer has ";
            for (size_t i = 0; i < missing.size() && i < 5; ++i) {
                *left += (i ? ", " : "") + named(missing[i]);
            }
        }
    }
    return true;
}

} // namespace bl::kernel
