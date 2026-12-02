#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

#include <TopoDS_Face.hxx>

#include <memory>
#include <vector>

class QCheckBox;
class QComboBox;

namespace bl::ui {

class SelectionBox;

// Mirror (PLAN.md 6.7): mirrors features, faces or bodies about a default plane, a reference plane
// or a flat face (clicked in the graphics area). A mirrored feature is added or cut again on the
// other side; a clicked face mirrors the feature that made it. A body's image merges into it where
// they touch, or becomes a body of its own. The plane and the images are previewed; OK adds the
// feature (or changes the edited one) as one undo step.
class MirrorCommand : public InteractiveCommand {
    Q_OBJECT
public:
    enum class Mode { Features, Faces, Bodies };
    // `selected`: a feature selected in the tree, mirrored when it can be.
    explicit MirrorCommand(CommandHost& host, const QUuid& editing = {}, const QUuid& selected = {});

    QString id() const override { return QStringLiteral("features.mirror"); }
    QString title() const override { return tr("Mirror"); }
    QString iconName() const override { return QStringLiteral("mirror"); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting.
    void setPlane(const doc::PlaneRef& plane);
    void setMerge(bool merge);
    void setMode(Mode mode);
    void setFeatures(const std::vector<QUuid>& features);
    bool pickFace(const QUuid& body, const TopoDS_Face& face); // a face to mirror (Faces mode)

private:
    void buildPanel();
    void bodiesChanged();
    void showFaces();
    // Earlier features whose solid can be made again (extrudes, revolves, holes, sweeps, lofts).
    std::vector<QUuid> eligibleFeatures() const;
    void preview();
    void finish();
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;

    QUuid m_editing;
    doc::MirrorParams m_params;
    std::shared_ptr<const doc::BuildState> m_before; // the bodies there are to mirror
    std::vector<doc::PlaneRef> m_choices;            // what each entry of the plane list stands for
    QComboBox* m_plane = nullptr;
    std::vector<std::pair<QUuid, QCheckBox*>> m_bodyChecks;
    std::vector<std::pair<QUuid, QCheckBox*>> m_featureChecks;
    Mode m_mode = Mode::Bodies;
    int m_index = 0;                   // where the feature sits in the history
    SelectionBox* m_facesBox = nullptr;
    SelectionBox* m_planeBox = nullptr;
    bool m_pickingPlane = false;       // Faces mode: a click sets the plane, not a face to mirror
    QCheckBox* m_merge = nullptr;
    bool m_noBodies = false; // every body unticked
    bool m_building = false;
    bool m_selecting = false;
    bool m_done = false; // accepted or cancelled: the model may change under it, nothing more to show
};

} // namespace bl::ui
