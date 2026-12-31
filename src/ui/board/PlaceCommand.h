#pragma once

// Putting things on a page: they follow the pointer from one point of the grid to the next, and a click leaves them there.

#include "board/Design.h"
#include "ui/InteractiveCommand.h"
#include "ui/board/PartPicker.h"
#include "ui/board/SchematicView.h"

#include <QPointer>

#include <functional>
#include <optional>

class QComboBox;
class QLabel;

namespace bl::ui {

class PlaceCommand : public InteractiveCommand, public SheetTool {
    Q_OBJECT
public:
    // A component from a library, again and again until Esc. `another`: asks for a different one.
    PlaceCommand(CommandHost& host, PickedPart part, std::function<void()> another);
    // The pieces of a component that is in the circuit, until all are placed. `unit`: the first; 0: the first that is missing.
    PlaceCommand(CommandHost& host, const board::Design& design, const QUuid& component, int unit = 0);
    // What was copied, once.
    PlaceCommand(CommandHost& host, board::Design copied);

    QString id() const override { return m_symbol ? QStringLiteral("board.place") : QStringLiteral("board.paste"); }
    QString title() const override { return m_part ? tr("Place Component") : m_symbol ? tr("Place Next Piece") : tr("Paste"); }
    QString iconName() const override { return m_symbol ? QStringLiteral("place-component") : QStringLiteral("paste"); }
    bool confirms() const override { return false; }
    void start() override;
    void unitsChanged() override; // the design has changed
    void cancel() override;

    void turn(int quarters = 1);
    void mirror();
    void takeNewNames(bool on); // for the signals of what was copied
    bool put(drawing::P2 at); // as a click there does

    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override { put(hit.at); }
    void sheetLeft() override;
    std::vector<drawing::Item> overlay() const override;

private:
    void stamp(); // makes what is put down from the part and the panel's values
    void show();
    void tryPaste(); // somewhere beside the page: what the copy is called there, and what is to be said about it
    void choosePiece(); // that is there and goes on, or a new component
    void showPieces();
    board::Design& putDown(board::Design& design, const electrical::Pose& pose);

    QPointer<SchematicView> m_view;
    std::optional<PickedPart> m_part;
    std::function<void()> m_another;
    board::Design m_stamp;             // a design of one page, whose origin follows the pointer
    std::optional<board::Design> m_shown; // what was copied, with the references and names it gets here
    bool m_newNames = false;
    electrical::Pose m_pose;           // turned and mirrored so
    std::optional<planar::Point> m_at; // the pointer
    std::vector<drawing::Item> m_items; // the stamp as it is drawn, at the origin
    std::shared_ptr<const electrical::Symbol> m_symbol; // of what is placed; null: something copied
    QUuid m_placed; // of a component drawn in several pieces: the one whose next piece comes now. Null: a new one
    int m_unit = 1;
    bool m_onlyThis = false; // no new ones
    QComboBox* m_pieces = nullptr;
    QList<QUuid> m_made;
    QLabel* m_next = nullptr;
    QComboBox* m_names = nullptr;
    QLabel* m_notes = nullptr;
};

} // namespace bl::ui
