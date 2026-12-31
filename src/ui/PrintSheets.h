#pragma once

// Drawn sheets on a printer: those of a drawing, and the pages of a circuit.

#include "drawing/Output.h"

#include <QPageLayout>

class QPrinter;

namespace bl::ui {

QPageLayout layoutFor(const drawing::Display& sheet); // paper as large as the sheet, the same way round, without margins
bool fitsOn(const drawing::Display& sheet, QSizeF paper); // whichever way round it lies

// Prints them one after the other in the middle of the printer's paper, each the way round it needs. `done` is told how many there
// are and may say false to stop: then the job is called off. False when it was, or when the printer does not start.
bool printSheets(QPrinter& printer, int count, const std::function<drawing::Display(int)>& sheet, bool shrink,
                 const drawing::ColorOf& color = {}, const std::function<bool(int)>& done = {});

} // namespace bl::ui
