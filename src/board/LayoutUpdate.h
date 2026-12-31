#pragma once

// What the circuit and the board say differently, and how the board follows. The layout keeps what it took over from the circuit
// (Taken.h), so nothing on a board changes until somebody has seen the list and agreed, to all of it or line by line.
//
//   Parts are matched by id: one that is numbered again is the same part and stays where it is.
//   A new part is put beside the board. One that is gone leaves it. With another footprint a part keeps its place, side and
//   angle, and the tracks to pads that are still there, by their number.
//   Copper follows the pads it touches. Where these are on several nets now, or on none, it stays as it is and is listed.

#include "board/Continuity.h"

#include <QSet>

#include <memory>
#include <optional>
#include <vector>

namespace bl::board {

class Check;

struct LayoutDifference {
    enum class Kind { NewPart, GonePart, Footprint, Value, Reference, Pins, NetName, Copper };
    enum class Ready { Yes, WithTracks, No }; // WithTracks: only when tracks of what is gone are taken away

    Kind kind{};
    QString key; // the same for the same difference, as long as it is there
    QString text, note; // a sentence for people; why it cannot be done, or what there is to know
    Ready ready = Ready::Yes;
    bool locked = false; // a part that somebody locked: it only leaves the board when this very line is agreed to

    QUuid placement, component; // of parts; a new one has no placement
    Path path;
    QUuid from, to;            // of nets; null: none
    std::vector<Piece> things; // on the board: the pads or the copper this is about
    QString before, now;
};

struct LayoutComparison {
    std::vector<LayoutDifference> list; // kind by kind, and in each as people sort names

    bool agrees() const { return list.empty(); } // the same parts and the same nets
    const LayoutDifference* find(const QString& key) const;
};
// Changes nothing. For checks and before files are written (RUL-5). `check`: one that follows this very design, if there is one:
// otherwise it is made when copper has to be looked at, which takes its time on a large board.
LayoutComparison compareWithCircuit(const Design& design, const Check* check = nullptr);

class LayoutUpdate {
public:
    explicit LayoutUpdate(const Design& design, const Check* check = nullptr); // which is there for as long as this
    ~LayoutUpdate();
    LayoutUpdate(LayoutUpdate&&) noexcept;
    LayoutUpdate& operator=(LayoutUpdate&&) noexcept;

    const LayoutComparison& comparison() const;

    struct Wish {
        std::optional<QSet<QString>> only; // the keys of what is agreed to; none: all that can be done, but locked parts stay
        bool takeTracks = false;           // those that led to what is gone, back to the next pad or branch
    };
    struct Result {
        Design design;
        QSet<QString> done;        // the keys
        std::vector<QUuid> placed; // new on the board
        std::vector<Piece> unclear;    // copper that is left between nets, or on one that is gone
        std::vector<Piece> notReached; // tracks that ended on a pad which is elsewhere now, with something in the way
        int taken = 0;                 // tracks and vias that are gone
    };
    Result apply(const Wish& wish) const; // may be asked again and again, each time from the design as it was

private:
    struct State;
    std::unique_ptr<State> m;
};

} // namespace bl::board
