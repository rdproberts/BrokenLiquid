#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

class QComboBox;
class QSpinBox;

namespace bl::ui {

class LengthField;
class SelectionBox;

// Plate Joint and Dogbones (PLAN.md 12.1).
//   Plate Joint: two plates, chosen in the panel or clicked, cut into fingers where they overlap.
//   Dogbones: flat faces picked on the side the tool comes from; their bodies' inside corners
//             square to them get reliefs of the tool's diameter.
// The faces the feature makes are previewed in yellow; OK adds it (or changes the edited one).
class JointCommand : public InteractiveCommand {
    Q_OBJECT
public:
    enum class Kind { Joint, Dogbone };
    JointCommand(CommandHost& host, Kind kind, const QUuid& editing = {});

    QString id() const override;
    QString title() const override;
    QString iconName() const override;
    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting.
    void setPlates(const QUuid& first, const QUuid& second);
    void setFingers(int fingers);
    void pick(const kernel::FaceRef& face);

private:
    void buildPanel();
    void preview();
    void apply(doc::PartModel& m) const;
    QString bodyName(const doc::BuiltBody& body) const;

    Kind m_kind;
    int m_index;
    bool m_editing;
    bool m_busy = false;
    bool m_done = false;
    doc::Feature m_feature;
    std::shared_ptr<const doc::BuildState> m_before;
    std::vector<QUuid> m_bodies; // the choices of the plate lists, after "Choose a plate"
    QComboBox* m_plates[2] = {nullptr, nullptr};
    QSpinBox* m_fingers = nullptr;
    LengthField* m_size = nullptr; // clearance, or the tool's diameter
    SelectionBox* m_box = nullptr;
    QString m_hint;
};

} // namespace bl::ui
