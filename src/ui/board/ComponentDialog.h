#pragma once

#include "board/Component.h"

#include <QDialog>

class QCheckBox;
class QComboBox;
class QDialogButtonBox;
class QLabel;
class QLineEdit;

namespace bl::ui {

// What is written beside one component, and the footprint it has on the board.
class ComponentDialog : public QDialog {
    Q_OBJECT
public:
    // `field`: the text that was double-clicked, to begin with: "reference", "value" or another field's name.
    ComponentDialog(const board::Design& design, const board::Component& component, const QString& field, QWidget* parent);

    void apply(board::Component& component) const;

private:
    void check();

    QString m_reference; // as it was
    QStringList m_taken; // by others
    QLineEdit* m_name;
    QLineEdit* m_value;
    QLineEdit* m_number;
    QComboBox* m_footprint;
    QCheckBox* m_leftOut;
    std::vector<std::pair<QString, QLineEdit*>> m_fields;
    QLabel* m_problem;
    QDialogButtonBox* m_buttons;
};

} // namespace bl::ui
