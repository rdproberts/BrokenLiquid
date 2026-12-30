#pragma once

#include "board/BoardDocument.h"
#include "board/Numbering.h"

#include <QDialog>

#include <functional>

class QCheckBox;
class QComboBox;
class QLabel;
class QRadioButton;
class QSpinBox;
class QTableWidget;

namespace bl::ui {

// Numbers the parts again. The table says what each is called now and what it will be called, and the page behind shows it.
class NumberingDialog : public QDialog {
    Q_OBJECT
public:
    NumberingDialog(board::BoardDocument& document, std::function<void(const QList<QUuid>&)> show, QWidget* parent);
    ~NumberingDialog() override;

    void setAll(bool all); // or only the new ones
    void done(int result) override;

private:
    void work(); // out again, after a change of the settings or the locks
    void fill();

    board::BoardDocument& m_document;
    std::function<void(const QList<QUuid>&)> m_show;
    board::Design m_draft; // with the settings and the locks, but the references of before
    std::vector<board::Renumbered> m_parts;
    QRadioButton* m_new;
    QRadioButton* m_all;
    QComboBox* m_order;
    QSpinBox* m_first;
    QCheckBox* m_byPage;
    QTableWidget* m_pages;
    QTableWidget* m_table;
    QLabel* m_status;
};

} // namespace bl::ui
