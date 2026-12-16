#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <TopoDS_Shape.hxx>

#include <QUuid>

#include <memory>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QSpinBox;

namespace bl::ui {

class LengthField;
class PanelGroup;
class SelectionBox;

// Linear and Circular Pattern (PLAN.md 6.7): copies extrudes, revolves and holes (each copy added or
// cut again where it lands) or whole bodies, in rows along one or two directions or round an
// axis. A direction is a model axis or an edge or face clicked in the graphics area (a straight
// edge, a round edge's axis, a flat face's normal, a cylinder's or cone's axis); a click goes to
// the active direction box. The copies are previewed in yellow; OK adds the feature (or changes
// the edited one) as one undo step.
class PatternCommand : public InteractiveCommand {
    Q_OBJECT
public:
    // `selected`: a feature picked in the tree beforehand, copied if it can be.
    PatternCommand(CommandHost& host, doc::PatternType type, const QUuid& editing = {}, const QUuid& selected = {});

    QString id() const override;
    QString title() const override;
    QString iconName() const override;

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting.
    void setLayout(const doc::PatternParams& p);
    void setFeatures(const std::vector<QUuid>& features); // pattern these features
    void setBodies(const std::vector<QUuid>& bodies);     // pattern bodies instead (empty: all)
    void setDirection(const doc::AxisRef& axis, bool second = false);
    void setUseDirection2(bool on);
    void setReverse(bool reverse, bool second = false);
    void setSpacing(double mm, bool second = false);
    void setCount(int count, bool second = false);
    void setAngle(double degrees);
    void setMerge(bool merge);
    // Picks an edge or face of a body as if clicked (into the active direction box).
    bool pickShape(const QUuid& body, const TopoDS_Shape& shape);
    int instanceCount() const; // copies the preview shows, the original left out

private:
    void buildPanel();
    void addDirection(PanelGroup* group, bool second);
    void addLayout();
    void updateBoxes();
    void itemsChanged();
    void setPickingSecond(bool second);
    void preview();
    void finish();
    bool linear() const { return m_params.type == doc::PatternType::Linear; }
    bool curve() const { return m_params.type == doc::PatternType::Curve; }
    bool fill() const { return m_params.type == doc::PatternType::Fill; }
    bool bodiesMode() const { return m_bodiesMode; }
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;
    doc::PatternParams params() const;
    // Features before this one that can be patterned (built extrudes and revolves).
    std::vector<QUuid> eligibleFeatures() const;

    QUuid m_editing;
    doc::PatternParams m_params;
    std::shared_ptr<const doc::BuildState> m_before; // the model as the pattern finds it
    int m_index = 0;                                 // where the feature sits (or will) in the history
    bool m_bodiesMode = false;
    bool m_pickingSecond = false;
    bool m_noBodies = false; // bodies mode with every body unticked
    QComboBox* m_mode = nullptr;
    std::vector<std::pair<QUuid, QCheckBox*>> m_itemChecks;
    QComboBox* m_axis[2] = {nullptr, nullptr};
    std::vector<doc::AxisRef> m_axisRefs[2]; // what each entry of m_axis stands for (the last, "Picked", aside)
    SelectionBox* m_box[2] = {nullptr, nullptr};
    QCheckBox* m_reverse[2] = {nullptr, nullptr};
    LengthField* m_spacing[2] = {nullptr, nullptr};
    QSpinBox* m_count[2] = {nullptr, nullptr};
    QDoubleSpinBox* m_angle = nullptr;
    PanelGroup* m_second = nullptr;
    QCheckBox* m_merge = nullptr;
    LengthField* m_margin = nullptr;
    QString m_badSkip;
    QString m_hint;
    int m_instances = 0;
    bool m_building = false;
    bool m_selecting = false;
    bool m_done = false; // accepted or cancelled: the model may change under it, nothing more to show
};

} // namespace bl::ui
