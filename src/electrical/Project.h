#pragma once

#include "core/Units.h"
#include "electrical/Symbol.h"
#include "electrical/WireTypes.h"
#include "electrical/WiringRules.h"
#include "route/Cut.h"

#include <QHash>
#include <QMap>
#include <QUuid>

namespace bl::electrical {

// Wiring between devices. The file and library boundaries are in ADR 0018.
struct FileLink {
    QUuid id;
    QString path;
};

struct Location {
    QUuid id = QUuid::createUuid();
    QString name;
};

struct DevicePin {
    QUuid id = QUuid::createUuid();
    QString number, name, signal;
    PinKind kind = PinKind::Unspecified;
    QString source; // connector and pin on the source board
};

struct Device {
    QUuid id = QUuid::createUuid();
    QString tag, partNumber;
    QUuid location;
    QList<QUuid> component; // path of occurrence ids in the assembly
    QList<DevicePin> pins;
    QString symbol;
    FileLink board;
};

struct Wire {
    QUuid id = QUuid::createUuid();
    QString number;
    QUuid from, to; // a pin or splice, null for an open end
    QString type;
    std::optional<WireColour> colour;
    bool locked = false;
    QString note;
    std::optional<WireSize> size; // for a wire without a library type
    QString core; // the printed core mark, independent of its order in a cable
};

struct Cable {
    QUuid id = QUuid::createUuid();
    QString tag, type;
    QList<QUuid> cores; // wire ids in core order
};

struct Splice {
    QUuid id = QUuid::createUuid();
    QString tag;
    QUuid location;
};

struct Harness {
    QUuid id = QUuid::createUuid();
    QString name;
    QList<QUuid> wires;
    FileLink part;
};

struct SignalName {
    QUuid anchor;
    QString name;
};

// A saved view. Values and totals are derived from the current project.
struct ReportSpec {
    QString source;
    QStringList columns, order, groups, sums;
    QString filter;
    int pageRows = 30;
    bool operator==(const ReportSpec&) const = default;
};

// Only positions and review marks belong to the diagram. A pin has a row relative to its box.
// A large device can continue in another box on another sheet.
struct DiagramPlace {
    int page = 0, column = 0, row = 0;
    QUuid box;
    bool fresh = false;
    bool operator==(const DiagramPlace&) const = default;
};
using DiagramLayout = QMap<QUuid, DiagramPlace>;

struct Project {
    QUuid id = QUuid::createUuid();
    FileLink assembly;
    QList<Location> locations;
    QList<Device> devices;
    QList<Wire> wires;
    QList<Cable> cables;
    QList<Splice> splices;
    QList<Harness> harnesses;
    QList<SignalName> labels;
    QList<Symbol> symbols;
    WireLibrary types;
    QMap<QString, int> tagCounters, numberCounters;
    Units units;
    route::CutOptions cuts;
    QMap<QString, ReportSpec> reports;
    std::optional<DiagramLayout> diagram;
    WiringRules rules; // of its check
};

struct Signal {
    QUuid id;
    QString name;
    QList<QUuid> pins, wires, splices;
};

struct Connections {
    QList<Signal> groups;
    QHash<QUuid, int> group; // by pin, wire or splice
    const Signal* of(const QUuid& id) const;
};

// Checks structural integrity. A loose wire is valid. A reference to a
// missing pin is not. Invalid data and refused edits throw std::runtime_error.
void checkProject(const Project& project);
Connections signalsOf(const Project& project);
QString nextTag(const Project& project, const QString& prefix);
QString nextNumber(const Project& project, const QString& prefix = {});

enum class WireEnd { From, To };
struct AfterDeletion {
    Project project;
    QList<QUuid> opened;
};

Project addDevice(Project project, Device device);
Project addWire(Project project, Wire wire);
Project renameDevice(Project project, const QUuid& id, const QString& tag);
Project moveEnd(Project project, const QUuid& wire, WireEnd end, const QUuid& terminal);
// The second length gets the next number with the same letters in front.
Project splitWire(Project project, const QUuid& wire, Splice splice = {});
AfterDeletion deleteDevice(Project project, const QUuid& id);
// Out of its cable and harness too. The number is not given again.
Project deleteWires(Project project, const QSet<QUuid>& ids);
Project nameSignal(Project project, const QUuid& anchor, const QString& name);

nlohmann::json toJson(const Project& project);
Project projectFrom(const nlohmann::json& json);

} // namespace bl::electrical
