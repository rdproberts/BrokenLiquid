#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"
#include "ui/ThinGroup.h"

#include <AIS_Shape.hxx>

#include <QPointer>
#include <QUuid>

#include <gp_Pnt.hxx>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

namespace bl::ui {

class LengthField;
class LengthHandle;
class PanelGroup;
class SelectionBox;

// Extrude and Extrude Cut (PLAN.md 6.7) sweep closed regions or thin walls along
// its normal. Direction 1 (Blind, Through All, Mid Plane, Up To Vertex, Up To Surface, reverse,
// draft angle), an optional blind Direction 2 and, for bosses, Merge result. The point or face to
// go up to is clicked in the graphics area. The swept solid is previewed while the values change;
// OK adds the feature (or changes the edited one) as one undo step, and refuses while the feature
// would fail.
class ExtrudeCommand : public InteractiveCommand {
    Q_OBJECT
public:
    // A new feature on `sketch`, or `editing` an existing extrude feature (then `sketch`/`cut` come
    // from it).
    ExtrudeCommand(CommandHost& host, const QUuid& sketch, bool cut, const QUuid& editing = {});

    QString id() const override { return m_params.cut ? QStringLiteral("features.extrudeCut") : QStringLiteral("features.extrude"); }
    QString title() const override { return m_params.cut ? tr("Extrude Cut") : tr("Extrude"); }
    QString iconName() const override { return m_params.cut ? QStringLiteral("extrude-cut") : QStringLiteral("extrude"); }

    void start() override;
    void unitsChanged() override;
    void selectionChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting: set the values as if typed in the panel.
    void setDepth(double mm);
    void setThin(double mm) { m_thin.setThickness(mm); }
    void setEnd(doc::EndCondition end);
    void setReverse(bool on);
    void setDraft(double degrees);
    void setFlipSide(bool on);
    void setParams(const doc::ExtrudeParams& params);
    // Picks a sub-shape (vertex, edge or face) of a body as if clicked, for Up To Vertex or Surface.
    bool pickShape(const QUuid& body, const TopoDS_Shape& shape);
    const doc::ExtrudeParams& params() const { return m_params; }

private:
    void buildPanel();
    void preview();
    void clearPreview();
    // The arrows that drag the depths, at `middle` on the sketch plane, sized for a model `size` across.
    void showHandles(const gp_Pnt& middle, double size);
    void finish();
    // What the feature builds on: the model before it.
    const doc::BuildState& before() const;
    bool upTo() const {
        return m_params.end == doc::EndCondition::UpToVertex || m_params.end == doc::EndCondition::UpToSurface;
    }
    // The model with this feature applied (new or edited) and rebuilt; null feature id on failure.
    doc::PartModel applied(QUuid* featureId) const;

    doc::ExtrudeParams m_params;
    QUuid m_editing;
    ThinGroup m_thin;
    QString m_hint;
    Handle(AIS_Shape) m_preview;
    QPointer<LengthHandle> m_handle;
    double m_modelSize = -1.0; // across the bodies before the feature (sizes the arrows); < 0: not yet known
    LengthField* m_depth = nullptr;
    LengthField* m_depth2 = nullptr;
    QComboBox* m_end = nullptr;
    QCheckBox* m_reverse = nullptr;
    QDoubleSpinBox* m_draft = nullptr;
    PanelGroup* m_direction2 = nullptr;
    SelectionBox* m_upToBox = nullptr;
    std::vector<doc::PlaneRef> m_planeChoices; // Up To Surface: what each entry of the plane list stands for
    bool m_building = false;
    bool m_selecting = false;
    bool m_overridden = false; // the view shows the bodies as they were before the edited feature
};

} // namespace bl::ui
