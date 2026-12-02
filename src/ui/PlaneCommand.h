#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QStringList>
#include <QUuid>

#include <memory>
#include <vector>

class QCheckBox;
class QComboBox;

namespace bl::ui {

class LengthField;

// The planes a feature can use, for a list to choose from: the default planes, the reference
// planes in `before` (built before the feature; `skip` left out) and `current` when it is a face.
struct PlaneChoices {
    std::vector<doc::PlaneRef> refs;
    QStringList names;
    int current = 0; // the entry that is `current`
};
PlaneChoices planeChoices(const doc::PartModel& model, const doc::BuildState& before, const doc::PlaneRef& current,
                          const QUuid& skip = {});

// Reference Plane (PLAN.md 6.7): a plane at a distance from a default plane, another reference
// plane or a flat face (clicked in the graphics area). The new plane is previewed in yellow; OK
// adds the feature (or changes the edited one) as one undo step.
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
    void setBase(const doc::PlaneRef& base);
    void setDistance(double mm);
    void setFlip(bool flip);

private:
    void buildPanel();
    void preview();
    void finish();
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;

    QUuid m_editing;
    doc::PlaneParams m_params;
    std::shared_ptr<const doc::BuildState> m_before; // what the plane can be built from
    std::vector<doc::PlaneRef> m_choices;            // what each entry of the base list stands for
    QComboBox* m_base = nullptr;
    LengthField* m_distance = nullptr;
    QCheckBox* m_flip = nullptr;
    bool m_building = false;
    bool m_selecting = false;
    bool m_done = false; // accepted or cancelled: the model may change under it, nothing more to show
};

} // namespace bl::ui
