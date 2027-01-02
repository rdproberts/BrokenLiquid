#pragma once

// The sketches of a board as a part document of sketches alone, for everything that works on those of a part: the sketch
// editor, equations, links to other parts, Python. What is changed in it is a change of the board's design, and the board has
// the only undo history: undoing here undoes there.

#include "doc/Document.h"

#include <functional>
#include <memory>

namespace bl::board {

class BoardDocument;
class BoardInUse;
struct Design;

class FormDocument : public doc::Document {
    Q_OBJECT
public:
    explicit FormDocument(BoardDocument& board); // which owns it

    BoardDocument& board() const { return m_board; }

    // Changes the sketches together with other things of the design, as one step. False: nothing was changed; `why` says why, if
    // there is a reason.
    bool edit(const QString& label, const std::function<bool(doc::PartModel&, Design&)>& change, QString* why = nullptr);
    // The next change made here also does this to the design, in the same step. Empty: nothing more.
    void next(std::function<void(Design&)> change) { m_next = std::move(change); }
    // Takes over the sketches the design has now. `boardChanged`: so has the rest of the design, which an assembly may show.
    void follow(bool boardChanged = false);
    std::shared_ptr<const doc::PartModel> forAssembly() const override;
    void refreshFromAssembly(const doc::PartModel& part) override;

    void setFileId(const QUuid& id) override;
    bool canUndo() const override;
    bool canRedo() const override;
    QString undoLabel() const override;
    QString redoLabel() const override;
    void undo() override;
    void redo() override;
    size_t undoMark() override;
    void joinUndo(size_t mark, const QString& label) override;
    bool isModified() const override;
    void markSaved() override {}
    void markRecovered() override {}
    bool isPristine() const override { return false; }

private:
    void handOver(); // what was changed here

    BoardDocument& m_board;
    std::shared_ptr<BoardInUse> m_use;
    std::shared_ptr<const doc::PartModel> m_seen; // what the assemblies were last told of
    std::shared_ptr<const doc::PartModel> m_shown; // what the design had when it was last looked at
    const Design* m_also = nullptr;                // what else changes with the sketches
    std::function<void(Design&)> m_next;
    bool m_quiet = false;
};

} // namespace bl::board
