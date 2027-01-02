#pragma once

#include "electrical/RouteDraft.h"
#include "electrical/WiringDocument.h"

namespace bl::electrical {

struct ConnectorChoice {
    QList<QUuid> path;
    QString name, partNumber, maker;
    QUuid file; // the id of its file
};

QList<ConnectorChoice> connectors(const assembly::AssemblyModel& assembly);
QList<QUuid> suggestion(const Device& device, const QList<ConnectorChoice>& choices);
void bindDevice(WiringDocument& doc, const QString& tag, const assembly::AssemblyModel& assembly,
                const QString& component);
// Every device that has no component yet and one clear suggestion, in one step. Returns the tags still without.
QStringList bindDevices(WiringDocument& doc, const assembly::AssemblyModel& assembly);

struct HarnessItem {
    QString kind, name;
    int count = 0;
    double length = 0;
    QString maker;
};
const doc::Feature* harnessFeature(const doc::PartModel& part);
QList<HarnessItem> harnessItems(const doc::PartModel& part);
bool harnessStale(const Project& project, const doc::PartModel& part);
std::vector<bool> harnessesStale(const Project& project, const std::vector<const doc::PartModel*>& parts); // in one go
// The wires that run through a picked face or edge of the part, all of them when nothing smaller is picked.
QSet<QUuid> wiresAt(const doc::PartModel& part, const TopoDS_Shape& picked);

struct HarnessLine {
    QUuid owner, segment;
    QList<QUuid> wires;
    QColor colour;
    std::vector<gp_Pnt> points;
};
struct HarnessView {
    QList<HarnessLine> lines; // unassigned lines have no segment
    QStringList unrouted, stale;
    QHash<QUuid, QSet<QUuid>> rows;   // connector, harness occurrence or segment to wires
    QHash<QUuid, QList<int>> strokes; // wire to lines of its own and shared runs
    QSet<int> highlight(const QSet<QUuid>& wires) const;
};
HarnessView harnessView(const Project& project, const assembly::AssemblyModel& assembly);

// An empty list takes the wires already grouped under that name.
// A fallback outside diameter is supplied by the user, in millimetres.
QString makeHarness(WiringDocument& doc, assembly::AssemblyDocument& assembly, const QString& name,
                    const QStringList& numbers, const QString& file, double diameter = 0);
void refreshHarness(const Project& project, assembly::AssemblyDocument& assembly, doc::Document& part);

} // namespace bl::electrical
