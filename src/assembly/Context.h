#pragma once

#include "assembly/AssemblyModel.h"
#include "doc/PartModel.h"

namespace bl::doc {
class DocumentBase;
}

namespace bl::assembly {
class AssemblyDocument;
void watchContext(doc::DocumentBase* opened, doc::DocumentBase* other);
QString newContextPart(AssemblyDocument& assembly, const QString& path, doc::ExternalReference support,
                       QUuid& component);

// The first sketch of a new component can refer to the assembly before insertion.
QString addReference(const AssemblyModel& assembly, const Component& owner, doc::PartModel& part,
                     doc::ExternalReference& link);
QString changeReference(doc::PartModel& part, const QUuid& id, bool freeze, bool remove,
                        const AssemblyModel* assembly = nullptr);
QString geometryName(const doc::ExternalReference& link);
QString referenceState(const doc::ExternalReference& link);
// Why this change of a part would make a circle of features. Empty if it would not, or there is one already.
QString checkHistory(const AssemblyModel& assembly, const doc::PartModel& candidate);
bool refreshReferences(AssemblyModel& model);
void refreshMovingRoutes(AssemblyModel& model);
void previewRoutes(AssemblyModel& display);
QString moveGuides(const AssemblyModel& model, const Component& owner, doc::RouteGraph& graph);
QString replaceConnector(AssemblyDocument& document, const QUuid& component, const QString& file,
                         QStringList& matches);
// Why `component` cannot be moved: its first sketch lies on another component, so all of it stays
// there wherever the component is. Empty if it can.
QString heldInPlace(const AssemblyModel& model, const Component& component);
// Marks the links of a part whose component the assembly has no more; whether there were any.
bool markOrphans(doc::PartModel& part, const AssemblyModel& model);
gp_Trsf relativePlacement(const Component& owner, const Component& source);
} // namespace bl::assembly
