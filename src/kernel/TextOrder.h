#pragma once

// The order letters are set in (PLAN.md 12.1): Hebrew and Arabic run from right to left, with numbers
// and other words in them from left to right, and Arabic letters take the shape that joins them to
// their neighbours.

#include <functional>
#include <vector>

namespace bl::kernel {

// The letters of one line as they stand from left to right, given in the order they are read and
// typed. `has` says whether the font has a character: joined Arabic shapes it lacks stay as they are.
std::vector<char32_t> setInOrder(std::vector<char32_t> line, const std::function<bool(char32_t)>& has);

// Characters that are never drawn themselves (they say how others are joined or ordered).
bool isInvisible(char32_t ch);

// Accents and vowel signs, set over or under the letter before them.
bool isMark(char32_t ch);

// Whether a character is one of the Arabic letters, whose strokes run into each other.
bool isArabic(char32_t ch);

// The writing systems whose letters have to be put together from parts, which is not done here:
// their name, or null.
const char* needsComposing(char32_t ch);

} // namespace bl::kernel
