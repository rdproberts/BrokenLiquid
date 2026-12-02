#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <TopoDS_Face.hxx>

#include <QUuid>

#include <memory>
#include <optional>
#include <vector>

class QCheckBox;
class QDoubleSpinBox;

namespace bl::ui {

class SelectionBox;

// Draft (PLAN.md 6.7): tilts the faces clicked in the graphics area by an angle about where they
// cross the neutral plane, a flat face that stays put. The panel has a box for each: a click goes
// to the active box, and picking the neutral plane moves on to the faces. While the command runs
// the bodies are see-through, the neutral plane shows in blue and the tilted faces in yellow; OK
// adds the feature (or changes the edited one) as one undo step.
class DraftCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit DraftCommand(CommandHost& host, const QUuid& editing = {});

    QString id() const override { return QStringLiteral("features.draft"); }
    QString title() const override { return tr("Draft"); }
    QString iconName() const override { return QStringLiteral("draft"); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting: choose the box that takes picks, pick a face of a body as if
    // clicked, and set values.
    void setPickingNeutral(bool neutral);
    bool pickFace(const QUuid& body, const TopoDS_Face& face);
    void setAngle(double degrees);
    void setReverse(bool reverse);
    bool hasNeutral() const { return m_neutral.has_value(); }
    int faceCount() const { return static_cast<int>(m_faces.size()); }

private:
    struct Pick {
        QUuid body;
        TopoDS_Face face;
        bool operator==(const Pick& o) const { return body == o.body && face.IsSame(o.face); }
    };

    void buildPanel();
    void updateBoxes();
    void preview();
    void setSeeThrough(bool on);
    void finish();
    void drop(const Pick& pick); // takes a pick out of the viewer's selection
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;
    doc::DraftParams params() const;

    QUuid m_editing;
    doc::DraftParams m_params;                       // angle and direction; the faces come from the picks
    std::shared_ptr<const doc::BuildState> m_before; // the bodies the feature works on
    std::optional<Pick> m_neutral;
    std::vector<Pick> m_faces;
    bool m_pickingNeutral = true;
    SelectionBox* m_neutralBox = nullptr;
    SelectionBox* m_facesBox = nullptr;
    QDoubleSpinBox* m_angle = nullptr;
    QCheckBox* m_reverse = nullptr;
    bool m_building = false;
    bool m_selecting = false;
};

} // namespace bl::ui
