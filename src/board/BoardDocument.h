#pragma once

// An open board design: named, undoable changes, and its nets worked out after each.

#include "board/Check.h"
#include "board/CircuitCheck.h"
#include "board/FormDocument.h"
#include "board/Parts.h"
#include "doc/DocumentBase.h"

#include <functional>
#include <memory>
#include <optional>

namespace bl::board {

inline const doc::DocumentType kBoardType{QStringLiteral("board")};

class Choice; // Chosen.h
class CopperFill;
class SolidDocument;
struct LayoutComparison; // LayoutUpdate.h

class BoardDocument : public doc::DocumentBase {
    Q_OBJECT
public:
    BoardDocument(QString title, Design initial, QObject* parent = nullptr);
    ~BoardDocument() override;

    const Design& design() const { return m_design; }
    const Circuit& circuit() const { return m_design.circuit; }
    // What came out with the nets: pins with nothing on them, and what is drawn but cannot mean anything.
    const Drawn& drawn() const { return m_drawn; }
    void setFitFindings(QList<Finding> findings);
    // What the electrical check finds in the circuit. Brought up to date when it is asked for, and not while something is dragged.
    const QList<CircuitFinding>& circuitFindings() const;
    // Which copper of the layout touches, and what is still open. Brought up to date when it is asked for.
    const Continuity& continuity() const;
    const Check& check() const; // what may lie where, likewise
    // The same for a copy of the design that is only tried: they look at what differs from it, and take no longer than an edit
    // of that size. What the two above have given speaks of the copy from then on, until they are asked again.
    const Continuity& continuity(const Design& tried) const;
    const Check& check(const Design& tried) const;
    const QSet<QUuid>& outside() const; // what is not wholly on the board, likewise: see Outside
    const LayoutComparison& comparison() const; // of the circuit and the layout, likewise
    QList<Finding> problems() const; // what is drawn but cannot be, in the circuit and in the outline, and what is outside
    CopperFill& copper() { return *m_copper; } // keeps the areas filled
    const CopperFill& copper() const { return *m_copper; }

    // The outline and the keep-outs as a document of sketches. It is there as long as this one.
    FormDocument& form();
    SolidDocument& solid(); // the board in three dimensions, likewise: ask it to follow(), or to stay live

    Choice& choice() { return *m_choice; } // what is chosen, in whichever view: no part of the design

    // Runs `change` on a copy. If it returns true and changed what the design is made of, the nets are worked out and the
    // copy becomes current, with an undo entry named `label`. Returns whether it applied.
    // `accept` looks at the finished copy first: when it returns false nothing is changed or recorded.
    bool transact(const QString& label, const std::function<bool(Design&)>& change,
                  const std::function<bool(const Design&, const Drawn&)>& accept = {});

    // Dragging: the design as it was with `change` made, without an undo step and with the nets of before. Each call
    // starts again from that design; endPreview() records the last one as one step, cancelPreview() puts all back.
    void preview(const std::function<void(Design&)>& change);
    void endPreview(const QString& label);
    void cancelPreview();
    bool previewing() const { return m_before.has_value(); }
    const Design& committed() const { return m_before ? *m_before : m_design; } // without the preview

    Units units() const override { return m_design.units; }
    QUuid fileId() const override { return m_design.fileId; }
    void setFileId(const QUuid& id) override;
    bool keepsFileId() const override;
    void refreshForm(const doc::PartModel& part); // derived geometry, no new undo step

    bool canUndo() const override { return m_history.canUndo(); }
    bool canRedo() const override { return m_history.canRedo(); }
    QString undoLabel() const override { return QString::fromStdString(m_history.undoLabel()); }
    QString redoLabel() const override { return QString::fromStdString(m_history.redoLabel()); }
    void undo() override;
    void redo() override;
    size_t undoMark() override { return m_history.mark(); }
    void joinUndo(size_t mark, const QString& label) override;

    bool isModified() const override { return !m_history.isClean(); }
    void regenerate() override;
    void markSaved() override;
    void markRecovered() override;
    bool isPristine() const override;

signals:
    // After modelChanged(), when anything on the board is different: only that has to be drawn, checked or filled again.
    void layoutChanged(const bl::board::LayoutChange& change);

private:
    friend class CopperFill; // puts what it has filled into the design
    void show(Design design);
    Drawn settled(Design& next) const;

    Design m_design;
    Drawn m_drawn;
    QList<Finding> m_fit;
    UndoHistory<Design> m_history;
    std::optional<Design> m_before;
    mutable Continuity m_continuity;
    mutable Check m_check;
    mutable CircuitCheck m_circuitCheck;
    mutable Outside m_outside;
    mutable std::shared_ptr<const LayoutComparison> m_comparison; // null: not since the last change
    FormDocument* m_form = nullptr; // a child, once somebody asks for it
    SolidDocument* m_solid = nullptr;
    Choice* m_choice; // a child
    std::unique_ptr<CopperFill> m_copper; // the last one, as it works with the rest
};

} // namespace bl::board
