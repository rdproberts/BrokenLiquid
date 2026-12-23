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
    enum class Kind { Length, Angle, Count, Number };
    QString name;       // "Sketch1.D1", "Extrude1.Depth"
    Kind kind = Kind::Length;
    double value = 0.0; // mm, radians, or a count
};

// Every settable value: driving sketch dimensions, then feature values (depths, radii, angles,
// counts ...), in history order.
std::vector<ModelValue> modelValues(const PartModel& model);
void restoreDimensions(PartModel& model, const QMap<QString, double>& values);

// Works the equations out and writes their values into the model, re-solving sketches whose
// dimensions changed. Fills each equation's `valueText` or `error`. Called by rebuild().
void applyEquations(PartModel& model);

// Sets a value of the model ("Extrude1.Depth", "Sketch1.D1") once, to what `expression` says ("25",
// "2 * Width"); for a variable ("Width") that becomes its equation. False, with `error`, if there is no such value, an equation sets it or the
// expression cannot be worked out.
bool setModelValue(PartModel& model, const QString& name, const QString& expression, QString* error);

// What is wrong with the equations and the configuration in use, a text each.
QStringList equationProblems(const PartModel& model);
// The same, and before them the features that did not build with why: what is wrong with the part, as texts.
QStringList partProblems(const PartModel& model);

// The equation (one without an error) that sets the value `name` ("Sketch1.D1", "Extrude1.Depth"),
// or null. Whatever the user types for such a value is replaced on the next rebuild.
const Equation* equationSetting(const PartModel& model, const QString& name);

// The name equations use for driving dimension `constraint` of a sketch ("Sketch1.D3"), or empty.
QString dimensionValueName(const PartModel& model, const QUuid& sketch, int constraint);

// The equations (without errors) that set values of a feature or sketch, in the order written.
std::vector<const Equation*> equationsSetting(const PartModel& model, const QUuid& feature);

// After a sketch or feature was renamed: rewrites the equations that refer to it.
void renameInEquations(PartModel& model, const QString& oldName, const QString& newName);

// Gives the variable `oldName` another name, in the equations that use it and the configurations too. Why it cannot
// have it (there is no such variable, or the name is taken or no name), or empty.
QString renameVariable(PartModel& model, const QString& oldName, const QString& newName);

// Drops the equations (and configuration cells) of values that were in `before` and are gone because
// their dimension, sketch or feature was deleted.
void dropLostEquations(PartModel& model, const PartModel& before);

// Whether a sketch or feature other than `except` has this name. Equations and scripts find features
// by their names, so no two may have the same one.
bool featureNameTaken(const PartModel& model, const QString& name, const QUuid& except = {});

// Gives the sketches and features that are new or renamed since `before`, and whose name another one
// has, the next free number: "Base" -> "Base2".
void keepFeatureNamesApart(PartModel& model, const PartModel& before);

} // namespace bl::doc
