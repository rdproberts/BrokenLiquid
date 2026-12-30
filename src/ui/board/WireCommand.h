#pragma once

#include "board/NetEdit.h"
#include "ui/InteractiveCommand.h"
#include "ui/board/SchematicView.h"

class QCheckBox;
class QLineEdit;

namespace bl::ui {

// Draws wires, or buses. What is typed meanwhile is the wire's name. A wire that starts or ends on a bus slants into it, under the
// name of a signal.
class WireCommand : public InteractiveCommand, public SheetTool {
    Q_OBJECT
public:
    explicit WireCommand(CommandHost& host, bool bus = false) : InteractiveCommand(host), m_bus(bus) {}
    QString id() const override { return m_bus ? QStringLiteral("board.bus") : QStringLiteral("board.wire"); }
    QString title() const override { return m_bus ? tr("Bus") : tr("Wire"); }
    QString iconName() const override { return m_bus ? QStringLiteral("schematic-bus") : QStringLiteral("schematic-wire"); }
    bool confirms() const override { return false; }
    void start() override;
    void unitsChanged() override { m_known.clear(); } // the design has changed
    void cancel() override;
    bool escapePressed() override;
    bool enterPressed() override; // ends the wire where it is
    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetDoubleClicked(const SheetHit& hit) override;
    void sheetLeft() override;
    std::vector<drawing::Item> overlay() const override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override; // letters for the name

private:
    struct Drawn { // what a click would leave
        std::vector<planar::Point> path;
        QString name;
        planar::Point at; // of the name
    };
    bool isBus() const; // or a wire that was given the name of one
    std::optional<electrical::BusEntry> entry(planar::Point at, planar::Point from) const;
    std::optional<Drawn> drawn() const;
    bool put(board::Design& design, const Drawn& what) const;
    void tell();
    void finish();
    void clear();

    const bool m_bus;
    QPointer<SchematicView> m_view;
    QLineEdit* m_name = nullptr;
    QCheckBox* m_onPage = nullptr;
    QUuid m_page;
    std::optional<SheetHit> m_hit;
    std::vector<planar::Point> m_fixed, m_tail;
    std::optional<planar::Point> m_from; // on a bus, where a wire starts
    QUuid m_entered;                     // the bus it starts or ends on
    bool m_free = false, m_up = false, m_join = false;
    QString m_known; // what was told last, and for what
};
} // namespace bl::ui
