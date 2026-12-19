#pragma once

#include "assistant/Connection.h"

#include <QWidget>

class QCheckBox;
class QLineEdit;
class QSpinBox;
class QComboBox;
class QLabel;
class QPushButton;

namespace bl::ui {

class AssistantOptions : public QWidget {
public:
    explicit AssistantOptions(QWidget* parent);
    void load(const Settings& settings);
    bool save(Settings& settings);

private:
    assistant::Config config() const;
    void test();
    assistant::Connection m_connection;
    QLineEdit *m_address, *m_key;
    QComboBox* m_model;
    QCheckBox *m_pictures, *m_reset;
    QSpinBox *m_limit, *m_timeout;
    QLabel* m_status;
    QPushButton* m_test;
};

} // namespace bl::ui
