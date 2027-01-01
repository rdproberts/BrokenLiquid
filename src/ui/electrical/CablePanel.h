#pragma once

#include "assembly/CableMotion.h"

#include <QSlider>

class QCheckBox;
class QComboBox;
class QLabel;
class QPushButton;

namespace bl::ui {

// The time line of a motion study, with marks at the moments that need a look.
class MotionTime final : public QSlider {
public:
    MotionTime() : QSlider(Qt::Horizontal) {}
    std::vector<int> marks;

protected:
    void paintEvent(QPaintEvent* event) override;
};

// Whether the cables of an assembly reach and bend wide enough all through a recorded motion (CableMotion.h).
class CablePanel final : public QWidget {
public:
    CablePanel(MotionTime* time, std::function<void(int)> go, std::function<assembly::AssemblyModel()> model,
               std::shared_ptr<const assembly::Recording> recording, Units units);
    void frame(int index);

private:
    void check(const assembly::AssemblyModel& model, const assembly::Recording& recording, bool clashes);
    QString length(double mm) const;
    void choose();
    void showSample();
    MotionTime* m_time;
    Units m_units;
    int m_index = 0;
    QComboBox* m_which;
    QPushButton *m_shortest, *m_tightest, *m_clash;
    QLabel *m_info, *m_current;
    class CableGraph* m_graph;
    std::vector<assembly::MovingCable> m_result;
    QString m_others; // what was not checked
};

} // namespace bl::ui
