#pragma once

#include "doc/PartModel.h"

#include <vector>

namespace bl::doc {

// Equations and global variables (PLAN.md 6.4). Each equation sets a global variable ("Width =
// 40mm") or a value of the model ("Sketch1.D1 = Width / 2", "Extrude1.Depth = Width * 0.25").
// They run in dependency order before the history rebuilds; an equation that cannot be worked out
// (a syntax error, an unknown name, a loop) keeps its error and changes nothing.

// A value of the model an equation can set or read.
struct ModelValue {
    enum class Kind { Length, Angle, Count };
    QString name;       // "Sketch1.D1", "Extrude1.Depth"
    Kind kind = Kind::Length;
    double value = 0.0; // mm, radians, or a count
};

// Every settable value: driving sketch dimensions, then feature values (depths, radii, angles,
// counts ...), in history order.
std::vector<ModelValue> modelValues(const PartModel& model);

// Works the equations out and writes their values into the model, re-solving sketches whose
// dimensions changed. Fills each equation's `valueText` or `error`. Called by rebuild().
void applyEquations(PartModel& model);

// After a sketch or feature was renamed: rewrites the equations that refer to it.
void renameInEquations(PartModel& model, const QString& oldName, const QString& newName);

} // namespace bl::doc
