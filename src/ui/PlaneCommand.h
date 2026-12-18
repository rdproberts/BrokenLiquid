#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QPointer>
#include <QStringList>
#include <QUuid>

#include <Bnd_Box.hxx>
#include <gp_Ax3.hxx>

#include <memory>
#include <vector>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

namespace bl::ui {

class LengthField;
class LengthHandle;
class PanelGroup;
class SelectionBox;

// The planes a feature can use, for a list to choose from: the default planes, the reference
// planes in `before` (built before the feature; `skip` left out) and `current` when it is a face.
struct PlaneChoices {
    std::vector<doc::PlaneRef> refs;
    QStringList names;
    int current = 0; // the entry that is `current`
};
PlaneChoices planeChoices(const doc::PartModel& model, const doc::BuildState& before, const doc::PlaneRef& current,
                          const QUuid& skip = {});

// Reference Plane (PLAN.md 6.7): at a distance from a plane (a default plane, another reference
// plane or a flat face clicked in the graphics area), at an angle to a plane through a line along
// it, through three points, parallel to a plane through a point, square to an edge, or midway
// between two parallel planes. The new plane is previewed in yellow; OK adds the feature (or
// changes the edited one) as one undo step.
class PlaneCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit PlaneCommand(CommandHost& host, const QUuid& editing = {});

    QString id() const override { return QStringLiteral("features.plane"); }
    QString title() const override { return tr("Plane"); }
    QString iconName() const override { return QStringLiteral("plane"); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting.
    void setParams(const doc::PlaneParams& params);
    void setBase(const doc::PlaneRef& base);
    void setDistance(double mm);
    void setFlip(bool flip);
    // Picks a sub-shape (vertex, edge or face) of a body as if clicked.
    bool pickShape(const QUuid& body, const TopoDS_Shape& shape);

private:
    void buildPanel();
    // A list of the planes the plane can start from, setting `*target` when one is chosen.
    QComboBox* addPlaneChoice(PanelGroup* group, const QString& label, doc::PlaneRef* target, int slot);
    void addPointBox(PanelGroup* group, const QString& label, doc::PointRef* target, int box);
    void updateBoxes();
    // The points `m_params` uses, in box order.
    std::vector<doc::PointRef*> points();
    void preview();
    void finish();
    void showHandle(const gp_Ax3& axes, const Bnd_Box& around); // Offset: the arrow that drags the distance
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;

    QUuid m_editing;
    doc::PlaneParams m_params;
    std::shared_ptr<const doc::BuildState> m_before; // what the plane can be built from
    std::vector<doc::PlaneRef> m_choices[2];         // what each entry of the plane lists stands for
    std::vector<doc::AxisRef> m_axisChoices;         // Angle: what each entry of the line list stands for
    LengthField* m_distance = nullptr;
    QPointer<LengthHandle> m_handle;
    QDoubleSpinBox* m_angle = nullptr;
    QCheckBox* m_flip = nullptr;
    SelectionBox* m_box[3] = {nullptr, nullptr, nullptr};
    int m_activeBox = 0;   // the point box a pick goes to
    int m_activePlane = 0; // Mid plane: the plane a picked face goes to
    bool m_building = false;
    bool m_selecting = false;
    bool m_done = false; // accepted or cancelled: the model may change under it, nothing more to show
};

} // namespace bl::ui
