#pragma once

// A circuit board as one device of a wiring project. Its pins are those of the board's connectors, "J1.3" with the signal SDA.
// They are read from the board; the project keeps what it read last, so that it opens alone, and says when the board is another
// one by now.

#include "doc/BoardConnectors.h"
#include "electrical/Project.h"

namespace bl::electrical {

using BoardPins = std::vector<doc::BoardPin>;

// The connectors of a board design, or of a part that holds a board made elsewhere. Throws std::runtime_error with the reason.
BoardPins readBoardPins(const QString& file);

// What is different on the board from what the project knows.
struct BoardChange {
    enum class Kind { Gone, Signal, Number, Name, New };
    Kind kind = Kind::Gone;
    QUuid device, pin; // no pin: it is new
    QString number;    // "J1.3", as the project has it, or for a new one as the board has it
    QString before, now;
    QStringList wires; // the numbers of those on it
    bool operator==(const BoardChange&) const = default;
};
QString textOf(const Project& project, const BoardChange& change); // "A1.J1.3 was SDA and is SCL now: wires W3, W4"

// What matters first: signals and pins with wires on them.
QList<BoardChange> boardChanges(const Project& project, const QUuid& device, const BoardPins& now);
// A new device for the board at `file`. `tag` empty: the next free "A1".
Project addBoard(Project project, const QString& file, const QString& tag = {});
// Takes over how the board is now. A pin that is gone stays while it has wires, and is told of until they are moved.
Project updateBoard(Project project, const QUuid& device, const BoardPins& now);

} // namespace bl::electrical
