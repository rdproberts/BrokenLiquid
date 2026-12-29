#pragma once

// Paper sizes, and the border and title block of a sheet: of a drawing, or of a page of a schematic.

#include "drawing/Curves.h"

#include <QString>

#include <vector>

namespace bl::drawing {

// How drawings are laid out and annotated: ISO (first-angle projection, A sizes) or ANSI
// (third-angle, letter sizes).
enum class DraftingStandard { Iso, Ansi };

enum class Paper { A4, A3, A2, A1, A0, AnsiA, AnsiB, AnsiC, AnsiD, AnsiE };
struct PaperSize {
    Paper paper;
    const char* name; // "A3", "ANSI B"
    double width, height; // landscape, mm
};
const std::vector<PaperSize>& paperSizes();
const PaperSize& sizeOf(Paper paper);

struct FormatLine {
    P2 a, b;
    bool thick = false;

    bool operator==(const FormatLine& o) const;
};
enum class TextAlign { Left, Centre, Right };
struct FormatText {
    P2 at; // baseline
    QString text; // with fields: "{Title}", "{Scale}", ...
    double height = 2.5;
    TextAlign align = TextAlign::Left;
    double width = 0.0; // the room it has; longer text is drawn narrower (0: any)

    bool operator==(const FormatText& o) const;
};
// The border and title block of a sheet.
struct SheetFormat {
    std::vector<FormatLine> lines;
    std::vector<FormatText> texts;
    Box2 area;  // inside the border
    Box2 title; // the title block: views keep out of it

    bool operator==(const SheetFormat& o) const;
};
// `circuit`: for a schematic. Its title block names the page and the file in place of material, mass, scale, units and
// projection.
SheetFormat standardFormat(DraftingStandard standard, double width, double height, bool circuit = false);

} // namespace bl::drawing
