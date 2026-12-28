#pragma once

#include "board/Idf.h"

#include <filesystem>
#include <string_view>

namespace bl::board::idf {

// Read the two files together or inspect either one independently.
// Malformed files raise std::invalid_argument with the record location.
// What other programs get slightly wrong is put right instead: a loop that runs the wrong way
// round, ends that miss each other by a rounding, repeated points, a date in another form
// (it becomes the fallback of Header) and sections after the placements.
Board readBoard(std::string_view text);
Library readLibrary(std::string_view text);
Design read(const Files& files);
Design open(const std::filesystem::path& board, const std::filesystem::path& library);

} // namespace bl::board::idf
