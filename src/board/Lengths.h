#pragma once

// Lengths on a board as people read and type them: millimetres, or thousandths of an inch (mil).

#include "planar/Area.h"

#include <QString>

#include <optional>

namespace bl::board {

enum class BoardUnit { Millimetre, Mil };

QString shown(planar::Length length, BoardUnit unit, bool withUnit = true); // "0.25 mm", "9.843 mil"; no zeros at the end
// "0.2", "10 mil", "0.1 in", "0,5mm". Without a unit it is in `unit`.
std::optional<planar::Length> readLength(const QString& text, BoardUnit unit);

} // namespace bl::board
