#pragma once

// The names of nets on the pages of a design: putting them there, changing them everywhere at once, and saying what an edit does
// to what is connected before it is done.

#include "board/NameScope.h"
#include "board/PageEdit.h"

#include <functional>

namespace bl::board {

// What became of the nets, by the names they had. A name alone, on a wire without pins, connects nothing yet and is left out.
struct NetEffect {
    struct Parted {
        QString net;
        QStringList now; // what its pins are on, open ones left out
        bool open = false; // some of them are on nothing now
    };
    QList<QStringList> joined; // nets that are one now
    QList<Parted> parted;
    bool joinsNames = false; // among those joined are two that somebody had named

    bool empty() const { return joined.isEmpty() && parted.isEmpty(); }
    QString text() const; // in sentences; empty: every net is as it was
};
NetEffect effectOf(const Circuit& before, const Circuit& after);

// The design as `change` would leave it, with its nets worked out, and what that means for them. Nothing is changed.
struct Trial {
    bool done = false; // false: `change` said no
    Design design;
    Drawn drawn;
    NetEffect effect;
};
Trial tried(const Design& design, const std::function<bool(Design&)>& change);

// What there is at a place of a page for a name, a supply or a mark to stand on.
struct Meeting {
    bool wire = false, bus = false;
    QUuid line;                 // the wire's or the bus's
    QUuid symbol;               // of a pin
    QString pin;                // "R1.2"
    electrical::Side side = electrical::Side::Left; // the way that pin points
    QUuid net;                  // null: none yet
    QString name;               // of the net
    bool named = false;         // somebody gave it that name
    QStringList busNames;

    bool empty() const { return !wire && !bus && pin.isEmpty(); }
};
Meeting meetingAt(const Design& design, const Drawn& drawn, const QUuid& page, Point at);
bool isCalled(const QString& net, const QString& signal); // by its full name: "SDA", "Page 1/SDA" and "Left/SDA" are called SDA
QUuid netOf(const Design& design, const Drawn& drawn, const QUuid& page, const QUuid& item); // a wire, a label or a supply; null: none
// The place on a wire, a pin or a bus that is no further than that. Pins come first, then wires.
std::optional<Point> nameSnap(const Design& design, const Page& page, Point at, double reach, bool bus);
electrical::Side sideOf(electrical::Side side, const electrical::Pose& pose); // where that side is once the symbol is placed so

// Puts a name there. It is written away from the wire's end or along the wire unless `turns` says how.
QUuid addLabel(Design& design, const QUuid& page, Point at, const QString& text, bool onPage = false, std::optional<int> turns = {});
// Where a name stands well on a wire or bus that is drawn along these points: at its loose end, or else in the middle of its longest
// level piece. Never where another one crosses it, as the name would join the two.
Point spotFor(const Page& page, const std::vector<Point>& path, const QString& text, bool looseEnd);
QUuid addSupply(Design& design, const QUuid& page, const electrical::Pose& pose, const QString& name, const electrical::Symbol& symbol);

// A place where a net's name is written.
struct NetPlace {
    enum class Kind { Label, Port, Bus, Supply, BoxPin, New }; // New: a net nobody had named gets a label
    Kind kind = Kind::Label;
    QUuid page, item;
    QString was, now;
};
QString wordFor(NetPlace::Kind kind); // "Label", "Bus" ...

struct Renaming {
    QString problem; // why it cannot be done: then the design is as it was
    QString from, to;
    QList<NetPlace> places; // that are written anew
    NetEffect effect;       // nets it joins, as they get the same name
    QStringList notes;      // what else there is to know
};
// Gives a net another name wherever it is written: labels, supplies, names of buses it is in, pins of boxes. The net keeps its id,
// and with it its copper, and its class even where that went by the name. Other names it has are left, unless the net would be
// called by one of them. `written`: another of its names that is meant instead; empty: the one it is called by.
Renaming renameNet(Design& design, const QUuid& net, const QString& to, const QString& written = {});
// The same for all signals of a bus, the first to the first. `to`: a name with as many signals, or another stem ("Q" for D[0..7]).
Renaming renameBus(Design& design, const QUuid& page, const QUuid& label, const QString& to);

} // namespace bl::board
