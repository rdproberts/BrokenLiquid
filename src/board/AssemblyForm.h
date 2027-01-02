#pragma once

#include "assembly/Context.h"
#include "board/BoardDocument.h"

#include <memory>

namespace bl::board {

// A board as the assemblies that use it have it: its solid, after the sketches if those follow something. Only what
// differs from the last time is made again, and a change that does not show in it gives the same part as before.
class BoardInUse {
public:
    BoardInUse();
    const std::shared_ptr<const doc::PartModel>& of(const Design& design);

    struct Made; // what is made step by step, shared with the working copies of the assemblies

private:
    std::shared_ptr<Made> m_made;
    std::shared_ptr<const doc::PartModel> m_plain, m_sketches, m_part; // the solid and the sketches m_part was made of
};

// The board's form stands for it while editing links, the complete board while using it in a product.
FormDocument& assemblyForm(BoardDocument& board);
void watchDesign(doc::DocumentBase* opened, doc::DocumentBase* other);
void watchEditor(assembly::AssemblyDocument& assembly, doc::DocumentBase* document);
QString projectOutline(BoardDocument& board, const assembly::AssemblyModel& model, QUuid owner,
                       doc::ExternalReference& link, bool replace);
// "Left edge follows Housing, 0.5 mm from it"
QString follows(const doc::ExternalReference& link, const doc::PartModel& form);
// Says so when the outline follows something in another assembly than this one. Empty: it does not.
QString linkedElsewhere(const doc::PartModel& board, const QUuid& assembly);

} // namespace bl::board
