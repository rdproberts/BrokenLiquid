#pragma once

// Placing names, supplies and "not connected" marks, and joining a whole bus to the pins of a chip. What a click would do to the
// nets is said before it is made.

#include "board/BusJoin.h"
#include "board/Supplies.h"
#include "ui/InteractiveCommand.h"
#include "ui/board/SchematicView.h"

#include <QPointer>

#include <optional>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QTableWidget;

namespace bl::ui {

class NameCommand : public InteractiveCommand, public SheetTool {
    Q_OBJECT
public:
    enum class Kind { Label, Supply, Mark };
    // `ground`: starts with one, not with a supply.
    NameCommand(CommandHost& host, Kind kind, bool ground = false) : InteractiveCommand(host), m_kind(kind), m_ground(ground) {}

    QString id() const override;
    QString title() const override;
    QString iconName() const override;
    bool confirms() const override { return false; }
    void start() override;
    void unitsChanged() override; // the design has changed
    void cancel() override;

    bool turns() const { return m_kind != Kind::Mark; }
    void turn();
    void setName(const QString& name, bool onPage = false); // for a label
    bool put(planar::Point at);                             // as a click there does

    int wanted() const override { return Nothing; }
    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetLeft() override;
    std::vector<drawing::Item> overlay() const override;

private:
    void listSupplies();
    void follow(planar::Point at); // shows what a click there would leave, and says what it would do
    QString name() const;
    bool apply(board::Design& design, planar::Point at) const;
    std::vector<planar::Point> openPins() const; // on this page

    Kind m_kind;
    bool m_ground;
    QPointer<SchematicView> m_view;
    QLineEdit* m_name = nullptr;
    QComboBox* m_reach = nullptr;
    QListWidget* m_list = nullptr;
    QCheckBox* m_count = nullptr;
    QList<board::SupplyKind> m_supplies;
    std::shared_ptr<const electrical::Symbol> m_symbol;
    std::optional<int> m_turns; // of a label: none, as it fits there
    std::optional<planar::Point> m_at;
    std::vector<drawing::Item> m_items;
    std::vector<planar::Point> m_open;
    QString m_known, m_said; // what the last effect was worked out for, and that effect
    bool m_warns = false;
};

class BusJoinCommand : public InteractiveCommand, public SheetTool {
    Q_OBJECT
public:
    explicit BusJoinCommand(CommandHost& host) : InteractiveCommand(host) {}

    QString id() const override { return QStringLiteral("board.joinBus"); }
    QString title() const override { return tr("Join Bus to Pins"); }
    QString iconName() const override { return QStringLiteral("bus-join"); }
    bool confirms() const override { return false; }
    void start() override;
    void unitsChanged() override;
    void cancel() override;
    bool escapePressed() override; // lets go of the bus first

    void sheetMoved(const SheetHit& hit) override;
    void sheetClicked(const SheetHit& hit) override;
    void sheetLeft() override;
    std::vector<drawing::Item> overlay() const override;

    void takeBus(const QUuid& bus);
    void reverse(bool on);

private:
    void plan(); // for the pin under the pointer
    std::optional<board::BusJoin> how() const;

    QPointer<SchematicView> m_view;
    QLabel* m_which = nullptr;
    QLineEdit* m_signals = nullptr;
    QCheckBox* m_reversed = nullptr;
    QTableWidget* m_table = nullptr;
    QLabel* m_notes = nullptr;
    QUuid m_bus, m_symbol;
    QString m_pin;
    std::vector<drawing::Item> m_items;
};

} // namespace bl::ui
