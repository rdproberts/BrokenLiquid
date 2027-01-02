#pragma once

#include <QStringList>
#include <QUuid>
#include <nlohmann/json_fwd.hpp>

namespace bl::doc {

// The same catalogue facts on a mechanical part and in a component library.
// Pins themselves belong to the connection feature. A size keeps its unit (AWG,
// square mm, etc.) as supplied. These choices do not certify compatibility.
struct ElectricalSpec {
    QString kind; // plug, socket, terminal, cable
    QString series, matingNumber;
    QStringList wireSizes, terminals, accessories;
    int wiresPerPin = 0; // that a terminal takes; 0: not known
    bool operator==(const ElectricalSpec&) const = default;
};

struct ElectricalData {
    ElectricalSpec spec;
    QString maker, number, description;
    QUuid point;    // empty when there is just one pin group
    QString beside; // only in an open document
    bool operator==(const ElectricalData&) const = default;
};

nlohmann::json electricalJson(const ElectricalData& data);
ElectricalData electricalFrom(const nlohmann::json& data);
bool keptBeside(const ElectricalData& data, const QString& source);
} // namespace bl::doc
