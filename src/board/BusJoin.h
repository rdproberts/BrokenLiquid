#pragma once

// A whole bus joined to the pins of a chip in one go: which signal goes to which pin, and the wires and names that do it.

#include "board/NetEdit.h"

namespace bl::board {

struct BusJoin {
    QUuid page, bus;        // one of the bus's lines, or its name
    QUuid symbol;           // whose pins
    QString start;          // the number of one of the pins, which says which of them are meant
    QStringList pins;       // or all of them by number, in the order of the signals
    QStringList signalNames; // of a bus with several names, or not all of them; empty: all that its first name stands for
    bool reversed = false;  // the last pin first
};

// How a pin and a signal find each other when only one pin was given:
// 1. By name: pin SDA (or PB7/SDA) and I2C.SDA, D3 and D3.
// 2. By number: from D0 to D7 and from A8 to A15, the lowest with the lowest.
// 3. By place: from that pin on down its side (or to the right), as many as there are signals, passing by those in use. The
//    signals come as the bus is written.
struct BusRow {
    QString signal, pin, pinName;
    QString kept; // why the pin stays as it is; empty: it gets the signal
};
struct BusJoined {
    QString problem;  // why nothing was done
    QList<BusRow> rows;
    QStringList notes; // left over signals and pins, in sentences
    QSet<QUuid> added; // lines and labels
    int joined() const;
};
// Each pin gets a wire that slants into the bus where one stands across its way, which is made longer for it when it is a little
// short, and the name of its signal. Where there is no such bus, or no room, the name alone does it. Pins in use are left alone.
BusJoined joinBus(Design& design, const BusJoin& how);

// Of a bus, by one of its lines or its name: the signal whose name stands on this page the least often, the first of these. So a
// bus between two chips gives each signal once to the one and once to the other. Empty for a bus without a name.
QString nextSignal(const Page& page, const QUuid& bus);
// Those that no pin is on. They are no nets yet: a signal becomes one with its first pin or wire.
QStringList unusedSignals(const Design& design, const QUuid& page, const QUuid& label);

} // namespace bl::board
