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
bool refreshReferences(AssemblyModel& model);
gp_Trsf relativePlacement(const Component& owner, const Component& source);
} // namespace bl::assembly
