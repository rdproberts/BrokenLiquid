#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <TopoDS_Edge.hxx>
#include <TopoDS_Face.hxx>

#include <QUuid>

#include <memory>
#include <utility>
#include <vector>

class QCheckBox;
class QDoubleSpinBox;
class QComboBox;

namespace bl::ui {

class LengthField;
class PanelGroup;
class SelectionBox;

// Fillet (constant radius, or one that runs from a start to an end radius) and Chamfer (one or two
// distances, or a distance and an angle) on model edges (PLAN.md 6.7, 12.1). Clicking edges in the
// graphics area adds or removes them; edges tangent to a picked one are included. A clicked face, or
// a feature ticked in the panel, takes all its corner edges. A face fillet instead rounds where the
// faces of two sets, picked into two boxes, meet. The new faces are previewed in yellow; OK adds the feature (or changes the edited one) as
// one undo step. While editing, the model is shown as it was before the feature so its edges can be
// picked again.
class EdgeFeatureCommand : public InteractiveCommand {
    Q_OBJECT
public:
    // `type`: Fillet or Chamfer. `editing`: an existing feature of that type. `selected`: a feature
    // selected in the tree, taken whole when it made faces.
    EdgeFeatureCommand(CommandHost& host, doc::FeatureType type, const QUuid& editing = {},
                       const QUuid& selected = {});

    QString id() const override { return isFillet() ? QStringLiteral("features.fillet") : QStringLiteral("features.chamfer"); }
    QString title() const override { return isFillet() ? tr("Fillet") : tr("Chamfer"); }
    QString iconName() const override { return isFillet() ? QStringLiteral("fillet") : QStringLiteral("chamfer"); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting: pick an edge of a body as if clicked, and set values.
    bool pickEdge(const QUuid& body, const TopoDS_Edge& edge);
    bool pickFace(const QUuid& body, const TopoDS_Face& face);
    void setFeatures(const std::vector<QUuid>& features);
    void setSize(double mm); // fillet radius or chamfer distance
    void setTwoDistances(double first, double second);
    void setAngleDistance(double distance, double degrees);
    void setEndRadius(double mm);  // a fillet's radius then runs from the radius to this
    void setFaceFillet(bool on);   // round where two sets of faces meet
    void pickIntoSet(int set, const QUuid& body, const TopoDS_Face& face); // set 0 or 1
    int edgeCount() const { return static_cast<int>(m_edges.size()); }
    int faceCount() const { return static_cast<int>(m_faces.size()); }

private:
    bool isFillet() const { return m_type == doc::FeatureType::Fillet; }
    void buildPanel();
    void preview();
    void finish();
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;
    // Earlier features that made faces still on the bodies (they can be taken whole).
    std::vector<QUuid> eligibleFeatures() const;
    bool nothingPicked() const {
        return faceMode() ? m_fillet.faceSet1.empty() && m_fillet.faceSet2.empty()
                          : m_edges.empty() && m_faces.empty() && m_features.empty();
    }
    bool faceMode() const { return isFillet() && m_faceMode; }
    void showSets();

    doc::FeatureType m_type;
    QUuid m_editing;
    doc::FilletParams m_fillet;
    doc::ChamferParams m_chamfer;
    std::vector<kernel::EdgeRef> m_edges;
    std::vector<kernel::FaceRef> m_faces;
    std::vector<QUuid> m_features;
    std::vector<std::pair<QUuid, QCheckBox*>> m_featureChecks;
    PanelGroup* m_whole = nullptr; // the Whole Features group, when there are any
    std::shared_ptr<const doc::BuildState> m_before; // the bodies the feature works on
    int m_index = 0;                                 // where the feature sits in the history
    SelectionBox* m_box = nullptr;
    LengthField* m_size = nullptr;
    LengthField* m_size2 = nullptr;
    QComboBox* m_chamferType = nullptr;
    QCheckBox* m_flip = nullptr;
    QDoubleSpinBox* m_angle = nullptr;
    LengthField* m_endRadius = nullptr;
    QComboBox* m_radiusKind = nullptr;
    LengthField* m_setback = nullptr; // enabled while "Setback corners" is ticked
    bool m_faceMode = false;          // a face fillet: picks go into m_fillet.faceSet1/2
    SelectionBox* m_sets[2] = {};
    int m_activeSet = 0;
    void showChamferType();
    bool m_building = false;
    bool m_selecting = false;
};

} // namespace bl::ui
