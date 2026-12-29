#pragma once

// The properties of things on a board, as a table beside it shows them: read from one thing or many, and set for all of them.

#include "board/Parts.h"

#include <QSet>
#include <QVariant>

namespace bl::board {

struct Property {
    enum class Kind { Length, Angle, Count, Text, Flag, Choice };

    QString key, label;
    Kind kind = Kind::Text;
    QVariant value; // qint64 nanometres, double degrees, int, QString, bool, or the key of the choice; none: they differ
    QList<std::pair<QString, QString>> choices; // keys and labels
    bool fixed = false; // only told: the circuit decides it, or the thing is locked

    bool operator==(const Property&) const = default;
};

// "Track", "Part R1", "3 vias", "12 things".
QString titleOf(const Design& design, const QSet<QUuid>& ids);
// What all of them have. Places are counted from the board's origin.
QList<Property> propertiesOf(const Design& design, const QSet<QUuid>& ids);
// Sets it for all that have it and are not locked. False: nothing changed; `why` says what is wrong with the value, if it is.
bool setProperty(Design& design, const QSet<QUuid>& ids, const QString& key, const QVariant& value, QString* why = nullptr);

QSet<QUuid> netsOf(const Layout& layout, const QSet<QUuid>& ids); // of the copper among them

} // namespace bl::board
