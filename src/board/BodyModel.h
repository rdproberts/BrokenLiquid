#pragma once

// The 3D models a design and a library keep as files: parts, STEP files, and whatever else can be imported.

#include "kernel/Import.h"

#include <QByteArray>
#include <QString>

#include <vector>

namespace bl::doc {
struct BuiltConnection;
}

namespace bl::board {

struct ModelPiece {
    TopoDS_Shape shape; // mm
    kernel::ShapeColors colors;
};
// `name`: the file's, whose ending says what it is. Throws std::runtime_error with the reason in plain words.
std::vector<ModelPiece> modelPieces(const QString& name, const QByteArray& content,
                                    std::vector<doc::BuiltConnection>* connections = nullptr);

} // namespace bl::board
