#pragma once

// Letters for sketch text (PLAN.md 12.1): the outlines of a text's letters in an installed font,
// from the font file itself, so they are exactly the font's curves (straight pieces, and quadratic
// or cubic Bezier pieces as the font has them).

#include "sketch/Sketch.h"

#include <string>
#include <vector>

namespace bl::kernel {

// The font families installed on this computer, sorted.
std::vector<std::string> fontFamilies();

// Fills `text.glyphs` from its words, font, style and height: one glyph a character, lines ("\n")
// one under another, capital letters `height` tall. An empty font, or one that is not installed,
// gives the nearest the computer has; `text.font` becomes the family used. Returns false (and why
// in `error`) only if there is no font at all.
bool layoutText(sketch::Text& text, std::string* error = nullptr);

} // namespace bl::kernel
