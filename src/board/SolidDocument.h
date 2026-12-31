#pragma once

// The board in three dimensions as a part document, for the views, tools and scripts that work with parts. It shows the design
// of its board and nothing of its own: the layout, the circuit and the outline are what one edits.

#include "board/SolidBoard.h"
#include "doc/Document.h"

namespace bl::board {

class BoardDocument;

class SolidDocument : public doc::Document {
    Q_OBJECT
public:
    explicit SolidDocument(BoardDocument& board); // which owns it

    BoardDocument& board() const { return m_board; }

    void follow();         // takes over how the board is now, without what is only being dragged
    void setLive(bool on); // on: after every change, as long as somebody looks at it

    void setFileId(const QUuid&) override {} // it has that of the board
    bool canUndo() const override { return false; } // the board has the history
    bool canRedo() const override { return false; }
    bool isModified() const override;
    void regenerate() override; // starts from nothing
    void markSaved() override {}
    void markRecovered() override {}
    bool isPristine() const override { return false; }

private:
    void take();

    BoardDocument& m_board;
    SolidBoard m_solid;
    bool m_live = false;
};

} // namespace bl::board
