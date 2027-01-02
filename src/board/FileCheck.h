#pragma once

// Are these the files of this board? What the program's reader makes of files for the factory is compared with the layout: the copper of
// every layer, which pads and tracks are joined, the holes, the edge, the solder mask over what must stay open, the paste and the
// print; the placement file with the layout, and the parts list with the circuit.
//
// What should be there is worked out here from the shapes of the layout, and not by what writes the files. No finding says that a
// board is right: only that the files show what the layout shows.

#include "board/CircuitRules.h"
#include "board/Design.h"
#include "board/GerberView.h"

#include <QDateTime>

#include <functional>

namespace bl::board {

enum class FileFault { // in the order they are listed
    Unreadable,   // cut short, or not understood in full
    NoFile,       // for a layer the board has, or for its holes
    SecondFile,   // for one layer
    OtherLayer,   // it holds the picture of another layer
    Misnamed,     // its name says another layer than it does itself
    Lies,         // the picture is right, but mirrored, turned or moved
    Joined,       // copper of two nets is one piece
    Cut,          // copper that the layout joins is not one piece
    Copper,       // missing or too much
    NetName,      // on copper of another net
    Hole,         // missing, too much, moved, of another size or plating
    Edge,         // of the board
    Mask,         // over what must be open, or open where it should cover
    Paste,
    Print,
    Placement,    // of a part, in the placement file
    PartsList,
};
inline constexpr int kFileFaults = 17;
std::string_view keyOf(FileFault fault); // "unreadable", "no-file": for Python and the command line
QString titleOf(FileFault fault);

struct FileFinding {
    FileFault fault = FileFault::Copper;
    FindingWeight weight = FindingWeight::Error; // a warning is about print only
    QString file;                                // its name; empty: about none
    std::optional<Layer> layer;
    QString text, help;
    std::optional<Point> at; // on the board
    Length width = 0;        // of a patch of copper, mask, paste or print: where it is widest
    QUuid item;              // of the layout it is about; null: none
};

QDateTime madeOf(const std::vector<BoardFile>& files); // what they say of themselves; not valid: nothing

struct FileCheckOptions {
    std::optional<Point> origin; // all files count from it; none: it is told from the edge of the board
    QDateTime made;              // the day that is printed on the board where it asks for one; not valid: today
    bool own = false;            // made from this layout just now: also compare the names of the nets in the files
};
struct FileReport {
    QList<FileFinding> findings; // the worst first
    QStringList compared;        // names of files
    QStringList others;          // that hold nothing to compare
    std::optional<Point> origin; // that the files count from, where that is not the one of the layout
};

// Knows what the files of a design should hold; then any number of files can be compared with it.
class FileCheck {
public:
    // Asked between two steps, with how many there are; false: stop, which throws std::runtime_error.
    using Progress = std::function<bool(int done, int total)>;

    // Throws std::runtime_error when the design cannot be made: see whyNoFiles().
    explicit FileCheck(const Design& design, const FileCheckOptions& options = {});
    FileReport of(const std::vector<BoardFile>& files, const Progress& progress = {}) const;

private:
    struct State;
    std::shared_ptr<const State> m;
};

QString summaryOf(const FileReport& report); // "12 files show the board as it is in the layout.", "2 errors, 1 warning in 12 files."

} // namespace bl::board
