#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

#include <memory>
#include <vector>

class QCheckBox;

namespace bl::ui {

// Combine and Move/Copy Body (PLAN.md 6.7), the features that work on whole bodies.
//   Combine: a main body joined with (Add), cut by (Subtract) or cut down to what it shares with
//            (Common) other bodies.
//   Move/Copy: bodies turned about an axis and moved along X, Y and Z, or copies of them.
// Bodies are ticked in the panel or clicked in the graphics area. The result is previewed in
// yellow; OK adds the feature (or changes the edited one) as one undo step.
class BodyCommand : public InteractiveCommand {
    Q_OBJECT
public:
    BodyCommand(CommandHost& host, doc::FeatureType type, const QUuid& editing = {});

    QString id() const override;
    QString title() const override;
    QString iconName() const override;

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting.
    void setCombine(const doc::CombineParams& params);
    void setMove(const doc::MoveParams& params);

private:
    bool isCombine() const { return m_type == doc::FeatureType::Combine; }
    void buildPanel();
    void buildCombinePanel();
    void buildMovePanel();
    void checksChanged();
    void preview();
    void finish();
    QString bodyName(const doc::BuiltBody& body) const;
    // Shows the bodies of `state` in the graphics area in place of the model's, all but `skip`.
    void showBodies(const doc::BuildState& state, const QUuid& skip);
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;

    doc::FeatureType m_type;
    QUuid m_editing;
    doc::CombineParams m_combine;
    doc::MoveParams m_move;
    std::shared_ptr<const doc::BuildState> m_before; // the bodies there are
    std::vector<std::pair<QUuid, QCheckBox*>> m_checks;
    std::vector<doc::AxisRef> m_axisChoices;
    bool m_building = false;
    bool m_selecting = false;
    bool m_done = false; // accepted or cancelled: the model may change under it, nothing more to show
};

} // namespace bl::ui
