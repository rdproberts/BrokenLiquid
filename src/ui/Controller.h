#pragma once

#include "core/SixAxis.h"

#include <QWidget>
#include <functional>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

namespace bl::ui {
class CommandRegistry;
class DocumentView;

class ControllerPage : public QWidget {
public:
    explicit ControllerPage(QWidget* parent);
    void load(const sixaxis::Options& settings);
    sixaxis::Options options() const;

private:
    QDoubleSpinBox *m_speed, *m_deadZone;
    QCheckBox *m_dominant, *m_translation, *m_rotation;
    std::array<QDoubleSpinBox*, 6> m_gains;
    std::array<QCheckBox*, 6> m_invert;
    std::array<QComboBox*, 32> m_buttons;
};

void startController(QWidget* parent, CommandRegistry& commands, QAction* search,
                     std::function<DocumentView*()> active);
void demoController(QWidget* parent);

} // namespace bl::ui
