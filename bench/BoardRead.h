#pragma once

#include "board/read/BoardFile.h"
#include "board/read/Parts.h"

namespace bl::bench {

inline std::string boardText(int count) {
    std::string text = R"((board_pcb (version 20240108)
    (general (thickness 1.6))
    (gr_rect (start 0 0) (end 160 110) (layer "Edge.Cuts"))
    (net 1 "Sense"))";
    for (int i = 0; i < count; ++i) {
        const auto name = "R" + std::to_string(i + 1);
        text += "(footprint Small (layer F.Cu) (at " + std::to_string(5 + 6 * (i % 25)) + " " +
                std::to_string(5 + 5 * (i / 25)) + ") (property Reference " + name + ")" +
                " (property Value 2k) (pad 1 smd rect (at -1 0) (size 1 1) (layers F.Cu) (net 1 Sense))"
                " (pad 2 smd rect (at 1 0) (size 1 1) (layers F.Cu)))";
    }
    return text + ")";
}

inline bool allPartsRead(const board::read::BoardFile& file) {
    return file.outline.size() == 1 && file.skippedCount() == 0 && file.parts.size() == 500 &&
           file.parts.back().reference == "R500" && file.parts.back().pads.size() == 2 &&
           file.parts.back().pads.front().net.name == "Sense";
}

inline std::string symbolLibraryText() {
    std::string text = "(board_symbol_lib (version 20231120)";
    for (int i = 0; i < 5000; ++i) {
        text += "(symbol Port" + std::to_string(i) + " (property Reference J)"
                " (pin passive line (at 0 0 0) (length 2.54) (name Out) (number 1)))";
    }
    return text + ")";
}

inline bool allSymbolsListed(const QStringList& names) {
    return names.size() == 5000 && names.front() == "Port0" && names.back() == "Port4999";
}

} // namespace bl::bench
