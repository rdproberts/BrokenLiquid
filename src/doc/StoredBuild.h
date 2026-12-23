#pragma once

// What a part's features made, kept in its file: a part that takes seconds to build opens at once, and
// a change builds only what comes after it, as if the part had never been closed. Only a copy: without
// it, or when it was written by a program that builds in another way, the part is built from its features.

#include "doc/PartModel.h"

#include <QByteArray>

namespace bl::doc {

inline constexpr const char* kBuiltEntry = "built.bin"; // in the part file

// Another text whenever the code changes that builds parts and works out their views (cmake/BuildKey.cmake).
const char* buildKey();

// The time (ms) the part's features took to build, now or when what they made was stored.
double buildTime(const PartModel& model);

// What the features made and what they said about it; empty when there is nothing to store: something is
// not built, or it builds faster than it would load. `modelJson`: the part's data as its file has it.
QByteArray packBuild(const PartModel& model, const QByteArray& modelJson);

// Gives the features of `model`, just loaded from `modelJson`, what packBuild() stored, for the next
// rebuild() to go on from. Whether it did.
bool unpackBuild(PartModel& model, const QByteArray& stored, const QByteArray& modelJson);

} // namespace bl::doc
