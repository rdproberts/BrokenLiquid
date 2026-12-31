#pragma once

// How the name of a bus is written, and which signals it stands for (signalsOf and isBus are in Page.h, as all of a page needs
// them). The notation is our own:
//
//   D[0..7]       D0, D1, ... D7
//   D[7..0]       the same signals from the other end: D7 first
//   D[0..7]_N     D0_N, D1_N, ...
//   SDA,SCL       both, separated by commas; ranges and lists may stand among them
//   I2C{SDA SCL}  a list with a name of its own, which its signals carry: I2C.SDA and I2C.SCL. Spaces or commas separate them
//   {SDA SCL}     the same as SDA,SCL
//   MEM{A[0..15] D[0..7] WE}  lists have ranges inside, but no other lists
//
// The order counts: two names on one bus join their signals one by one, the first with the first. Anything written otherwise
// is the name of a single net, such as D[3] or X{; faultOf() says so to somebody who may have meant a bus.

#include "electrical/Page.h"

#include <functional>

namespace bl::electrical {

// Why a name may not mean what it looks like. Empty when there is nothing to say.
QString faultOf(const QString& name);
// A name that stands for these signals in this order, as short as this notation has it. Always a bus, for one signal too.
QString busNameFor(const QStringList& signalNames);
// "D[0..7]" with the stem "Q" is "Q[0..7]", and "I2C{SDA SCL}" with "X" is "X{SDA SCL}". Empty: that bus has no single stem.
QString withStem(const QString& bus, const QString& stem);
// The same for each part of it that has a stem: what `stem` makes of the "D" of D[0..7] and of the "I2C" of I2C{SDA SCL}, which is a
// list. The rest stays, such as the CS of D[0..7],CS and all names in a list with a stem.
QString withStems(const QString& bus, const std::function<QString(const QString& stem, bool list)>& stem);

} // namespace bl::electrical
