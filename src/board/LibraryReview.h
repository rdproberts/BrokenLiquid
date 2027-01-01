#pragma once

#include "board/Library.h"

#include <stdexcept>

namespace bl::board {

class BoardDocument;

// --- checks --------------------------------------------------------------------------------------------

struct LibraryIssue {
    QString part, area, item, reason;
};

using LibraryIssues = QList<LibraryIssue>;
LibraryIssues checkPart(const WholePart& whole);
LibraryIssues checkLibrary(const Library& library);
LibraryIssues checkCopies(const Design& design);

// --- differences ---------------------------------------------------------------------------------------

struct PartDifference {
    // Of the component: fields, symbol, footprint, body or pins. What an update would do: wire on the
    // drawing, pad and track on the board.
    QString area, item, before, after;
    int oldFootprint = -1, newFootprint = -1; // the one it is about, by its place in each component; -1: none
};

// A design and a library each give a copy another name when they have something else of that name:
// "SOIC-8 (2)". That says nothing about the copy, so names are compared without it.
QString plainName(const QString& name, bool file = false); // `file`: the count is in front of its ending
WholePart withPlainNames(const WholePart& whole);
QList<PartDifference> differencesBetween(const WholePart& before, const WholePart& after);
// Where a component's footprint is in another version of it: by its name, or in its place under a new one. -1: gone.
int followingFootprint(const LibraryPart& before, int index, const LibraryPart& after);

// --- updates -------------------------------------------------------------------------------------------

struct LibraryChange {
    QString name;
    QStringList references;
    WholePart source;
    QList<PartDifference> differences;
    QString problem; // why it cannot be taken; the design keeps its copy
};

// Reads a snapshot for the user to approve. The layout keeps what it has until it is brought up to date itself
// (LayoutUpdate.h). The saved copy of a shared part changes as one.
class LibraryReview {
public:
    LibraryReview(const Design& design, const Libraries& libraries);
    const QList<LibraryChange>& changes() const { return m_changes; }
    int apply(BoardDocument& board, const std::optional<QSet<QString>>& only = {}) const;

private:
    Design m_before;
    QList<LibraryChange> m_changes;
};

// Writes a copy without changing the design's link. Refuse a different
// entry of the same name unless the caller has agreed to replace it.
struct ReplacementRequired : std::runtime_error {
    using std::runtime_error::runtime_error;
};
bool publishCopy(const Design& design, const QString& name, Libraries& libraries, const QUuid& folder,
                 bool replace);

} // namespace bl::board
