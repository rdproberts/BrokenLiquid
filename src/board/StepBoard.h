#pragma once

#include "board/BoardImport.h"

#include <stdexcept>

namespace bl::board {
struct ChoosePlate : std::runtime_error {
    explicit ChoosePlate(const QStringList& choices);
    QStringList choices;
};

bool isStepBoard(const QString& file);
void readStepBoard(doc::BoardShape& board, Progress progress);

// Assign temporary matching ids before the ordinary reload comparison.
void matchStepBoard(const doc::BoardShape& before, doc::BoardShape& after, QStringList& messages);
} // namespace bl::board
