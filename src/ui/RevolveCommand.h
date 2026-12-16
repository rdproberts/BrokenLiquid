#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"
#include "ui/ThinGroup.h"

#include <AIS_Shape.hxx>

#include <QUuid>

#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

namespace bl::ui {

class PanelGroup;
class SelectionBox;

// Revolve and Revolve Cut (PLAN.md 6.7) turn closed regions or thin walls about a
// line of that sketch (its centerline by default), a default or reference axis, or a picked model
// edge or face. One direction or mid plane (or two directions), angle up to 360 degrees, reverse,
// and for bosses Merge result. Previewed like the extrude; OK refuses while the feature would fail.
class RevolveCommand : public InteractiveCommand {
    Q_OBJECT
public:
    RevolveCommand(CommandHost& host, const QUuid& sketch, bool cut, const QUuid& editing = {});

    QString id() const override { return m_params.cut ? QStringLiteral("features.revolveCut") : QStringLiteral("features.revolve"); }
    QString title() const override { return m_params.cut ? tr("Revolve Cut") : tr("Revolve"); }
    QString iconName() const override { return m_params.cut ? QStringLiteral("revolve-cut") : QStringLiteral("revolve"); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting.
    void setAngle(double degrees);
    void setThin(double mm) { m_thin.setThickness(mm); }
    void setMidPlane(bool on);
    void setReverse(bool on);
    void setDirection2(bool on, double degrees);
    void setAxisRef(const std::optional<doc::AxisRef>& ref); // unset: the sketch line `params().axis`
    bool pickAxis(const QUuid& body, const TopoDS_Shape& shape); // an edge or face of a body
    const doc::RevolveParams& params() const { return m_params; }

private:
    void buildPanel();
    void preview();
    void clearPreview();
    void finish();
    void showPick();
    const doc::BuildState& before() const;
    doc::PartModel applied(QUuid* featureId) const;

    doc::RevolveParams m_params;
    QUuid m_editing;
    ThinGroup m_thin;
    QString m_hint;
    std::vector<sketch::Id> m_axes;         // the lines offered as axis, first in the choice box ...
    std::vector<doc::AxisRef> m_axisRefs;   // ... then the default and reference axes (then "Picked")
    Handle(AIS_Shape) m_preview;
    QComboBox* m_axis = nullptr;
    SelectionBox* m_pickBox = nullptr;
    QComboBox* m_type = nullptr;
    QCheckBox* m_reverse = nullptr;
    QDoubleSpinBox* m_angle = nullptr;
    PanelGroup* m_direction2 = nullptr;
    QDoubleSpinBox* m_angle2 = nullptr;
    bool m_building = false;
    bool m_selecting = false;
    bool m_overridden = false; // the view shows the bodies as they were before the edited feature
};

} // namespace bl::ui
