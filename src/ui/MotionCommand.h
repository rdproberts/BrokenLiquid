#pragma once

#include "assembly/Motion.h"
#include "ui/InteractiveCommand.h"

#include <QTimer>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QSlider;
class QSpinBox;

namespace bl::render {
class ViewerInput;
}

namespace bl::ui {

class MotionGraph;
class MotionTime;
class CablePanel;

class MotionCommand final : public InteractiveCommand {
    Q_OBJECT
public:
    explicit MotionCommand(CommandHost& host) : InteractiveCommand(host) {}
    QString id() const override { return QStringLiteral("assembly.motion"); }
    QString title() const override { return tr("Motion Studies"); }
    QString iconName() const override { return QStringLiteral("motion"); }
    bool confirms() const override { return false; }

    void start() override;
    void cancel() override;
    void record();
    void showFrame(int index);

private:
    void load(const QUuid& id);
    void editMotor(int index);
    void showMotors();
    void showOutcome();
    void timeline();
    void plot();
    void exportFrames();
    void play(bool on);

    assembly::MotionStudy m_study;
    render::ViewerInput* m_previous = nullptr;
    QLineEdit* m_name = nullptr;
    QDoubleSpinBox* m_seconds = nullptr;
    QSpinBox* m_rate = nullptr;
    QListWidget *m_motors = nullptr, *m_solids = nullptr;
    QComboBox *m_source = nullptr, *m_other = nullptr, *m_quantity = nullptr, *m_axis = nullptr;
    QLineEdit *m_from = nullptr, *m_to = nullptr;
    MotionGraph* m_graph = nullptr;
    QWidget* m_bar = nullptr;
    MotionTime* m_scrub = nullptr;
    CablePanel* m_cables = nullptr;
    QCheckBox* m_loop = nullptr;
    QComboBox* m_speed = nullptr;
    QLabel* m_time = nullptr;
    QTimer m_timer;
};

} // namespace bl::ui
