#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

#include <memory>
#include <vector>

class QComboBox;
class QLabel;

namespace bl::ui {

class LengthField;
class SelectionBox;

// A point reference for a picked vertex, edge or face of `body` (nullopt if it gives none).
std::optional<doc::PointRef> pointRefFor(const doc::BuiltBody& body, const TopoDS_Shape& shape);
// How a selection box shows a point reference ("Corner<1>", "Point2", ...; empty when unset).
QString pointRefText(const doc::PointRef& ref, const doc::PartModel& model);

// Reference Axis and Reference Point (PLAN.md 6.7).
//   Axis: a picked edge or face (a straight or round edge, a cylinder's or cone's axis, a flat
//         face's normal) or a default axis; where two planes cross; or through two points.
//   Point: typed coordinates, or a picked corner, edge (its middle, or the centre of a round one)
//          or face (its centre).
// The result is previewed in yellow; OK adds the feature (or changes the edited one) as one undo
// step.
class AxisPointCommand : public InteractiveCommand {
    Q_OBJECT
public:
    AxisPointCommand(CommandHost& host, doc::FeatureType type, const QUuid& editing = {});

    QString id() const override;
    QString title() const override;
    QString iconName() const override;

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting.
    void setAxis(const doc::AxisParams& params);
    void setPoint(const doc::PointParams& params);
    // Picks a sub-shape (vertex, edge or face) of a body as if clicked.
    bool pickShape(const QUuid& body, const TopoDS_Shape& shape);

private:
    bool isAxis() const { return m_type == doc::FeatureType::Axis; }
    void buildPanel();
    void buildAxisPanel();
    void buildPointPanel();
    void updateBoxes();
    void preview();
    void finish();
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;

    doc::FeatureType m_type;
    QUuid m_editing;
    doc::AxisParams m_axis;
    doc::PointParams m_point;
    std::shared_ptr<const doc::BuildState> m_before; // what it can be built from
    std::vector<doc::AxisRef> m_axisChoices;         // Reference axes: what each list entry stands for
    std::vector<doc::PlaneRef> m_planeChoices[2];    // Two planes: same
    SelectionBox* m_box[2] = {nullptr, nullptr};     // picked edge/face, or the two points
    int m_activeBox = 0;
    QLabel* m_where = nullptr;
    bool m_building = false;
    bool m_selecting = false;
    bool m_done = false; // accepted or cancelled: the model may change under it, nothing more to show
};

} // namespace bl::ui
