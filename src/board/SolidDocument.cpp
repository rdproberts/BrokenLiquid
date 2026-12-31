#include "board/SolidDocument.h"

#include "board/BoardDocument.h"
#include "board/CopperFill.h"

namespace bl::board {

SolidDocument::SolidDocument(BoardDocument& board) : Document(doc::DocumentType::Part, board.title(), {}, &board), m_board(board) {
    connect(this, &Document::checkingEdit, this, [](const doc::PartModel&, QString& reason) {
        reason = tr("This is the board as its circuit, its outline and its layout make it. Change it there.");
    });
    connect(&board, &DocumentBase::titleChanged, this, &DocumentBase::setTitle);
    connect(&board, &DocumentBase::modelChanged, this, &SolidDocument::take);
    connect(&board.copper(), &CopperFill::changed, this, &SolidDocument::take);
    follow();
}

void SolidDocument::take() {
    if (m_live && !m_board.previewing()) {
        follow();
    }
}

void SolidDocument::follow() {
    if (m_solid.follow(m_board.committed())) {
        restore(*m_solid.part());
    }
}

void SolidDocument::setLive(bool on) {
    m_live = on;
    take();
}

bool SolidDocument::isModified() const { return m_board.isModified(); }

void SolidDocument::regenerate() {
    m_solid = SolidBoard();
    follow();
}

} // namespace bl::board
