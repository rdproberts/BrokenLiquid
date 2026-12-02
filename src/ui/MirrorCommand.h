#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

#include <memory>
#include <vector>

class QCheckBox;
class QComboBox;

namespace bl::ui {

// Mirror (PLAN.md 6.7): mirrors bodies about a default plane, a reference plane or a flat face
// (clicked in the graphics area). Each image merges into its body where they touch, or becomes a
// body of its own. The plane and the images are previewed; OK adds the feature (or changes the
// edited one) as one undo step.
class MirrorCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit MirrorCommand(CommandHost& host, const QUuid& editing = {});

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

private:
    void buildPanel();
    void bodiesChanged();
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
    QCheckBox* m_merge = nullptr;
    bool m_noBodies = false; // every body unticked
    bool m_building = false;
    bool m_selecting = false;
    bool m_done = false; // accepted or cancelled: the model may change under it, nothing more to show
};

} // namespace bl::ui
