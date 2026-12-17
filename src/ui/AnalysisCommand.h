#pragma once

#include "ui/InteractiveCommand.h"

#include <TopoDS_Shape.hxx>
#include <gp_Dir.hxx>

#include <array>
#include <vector>

class QComboBox;
class QDoubleSpinBox;
class QLabel;

namespace bl::ui {

class PanelGroup;

class AnalysisCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit AnalysisCommand(CommandHost& host) : InteractiveCommand(host) {}
    QString id() const override { return QStringLiteral("evaluate.analysis"); }
    QString title() const override { return tr("Analysis Displays"); }
    QString iconName() const override { return QStringLiteral("analysis"); }
    bool confirms() const override { return false; }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override { preview(); }
    void cancel() override;
    bool demo(const TopoDS_Shape& edge);

private:
    enum Mode { Zebra, Curvature, Comb, Draft, Distance, Deviation };
    void changeMode();
    void preview();
    void draw(Mode mode);
    TopoDS_Shape operand(int index) const;

    PanelGroup* m_controls = nullptr;
    QComboBox *m_mode = nullptr, *m_curvature = nullptr, *m_pull = nullptr;
    QDoubleSpinBox *m_width = nullptr, *m_direction = nullptr, *m_angle = nullptr, *m_scale = nullptr;
    QComboBox* m_body[2] = {};
    std::array<TopoDS_Shape, 2> m_picks;
    int m_next = 0;
    std::vector<gp_Dir> m_directions;
    TopoDS_Shape m_edge;
    QLabel* m_result = nullptr;
    bool m_ready = false;
};

} // namespace bl::ui
