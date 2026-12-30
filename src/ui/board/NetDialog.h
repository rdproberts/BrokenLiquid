#pragma once

// The name of a net, with all places it is written, and the list of supplies somebody places by one key.

#include "board/NetEdit.h"
#include "board/Supplies.h"

#include <QDialog>
#include <QIcon>

#include <functional>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;
class QRadioButton;
class QTableWidget;
class QTimer;

namespace bl::ui {

// Another name for a net or a bus, everywhere or for one label. The places are listed before anything is changed, and one that is
// selected is shown on its page.
class NetDialog : public QDialog {
    Q_OBJECT
public:
    // `item`: the label or supply it was opened from; null: `net` alone. `reveal`: shows a thing on a page.
    NetDialog(const board::Design& design, const QUuid& page, const QUuid& item, const QUuid& net,
              std::function<void(const QUuid& page, const QUuid& item)> reveal, QWidget* parent);

    const board::Design& result() const { return m_result; } // the design with the change made
    QString label() const;                                  // of the undo step
    void type(const QString& name);                         // for demos

private:
    void look();

    const board::Design m_design;
    board::Design m_result;
    QUuid m_page, m_item, m_net;
    bool m_isBus = false, m_isLabel = false;
    QString m_was;
    bool m_wasOnPage = false;
    std::function<void(const QUuid&, const QUuid&)> m_reveal;
    QList<board::NetPlace> m_places;
    QLineEdit* m_name;
    QRadioButton *m_everywhere, *m_here;
    QComboBox* m_reach;
    QTableWidget* m_table;
    QLabel *m_effect, *m_notes;
    QDialogButtonBox* m_buttons;
    QTimer* m_later;
};

// The names and symbols of the supplies to place.
class SupplyDialog : public QDialog {
    Q_OBJECT
public:
    SupplyDialog(const board::Design& design, QWidget* parent);
    void accept() override; // keeps them in the settings

private:
    void add(const board::SupplyKind& kind);
    void fill(const QList<board::SupplyKind>& kinds);
    void move(int by);
    QList<board::SupplyKind> kinds() const;

    const board::Design m_design;
    std::vector<std::shared_ptr<const electrical::Symbol>> m_symbols;
    std::vector<QIcon> m_icons; // of these
    QTableWidget* m_table;
    QLabel* m_problem;
};

QIcon symbolIcon(const electrical::Symbol& symbol, electrical::SymbolStyle style);

} // namespace bl::ui
