#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;

namespace bl::ui {

class LengthField;

// Hole (PLAN.md 6.7): drills a hole at each point of a sketch (or at its circles' centres) into
// the material: a plain bore, or one with a counterbore or countersink, blind with a drill point
// or through everything. A size list fills in metric clearance holes for screws. The holes are
// previewed while the values change; OK adds the feature (or changes the edited one) as one undo
// step, and refuses while the feature would fail.
class HoleCommand : public InteractiveCommand {
    Q_OBJECT
public:
    // A new feature on `sketch`, or `editing` an existing hole feature (then `sketch` comes from it).
    HoleCommand(CommandHost& host, const QUuid& sketch, const QUuid& editing = {});

    QString id() const override { return QStringLiteral("features.hole"); }
    QString title() const override { return tr("Hole"); }
    QString iconName() const override { return QStringLiteral("hole"); }

    void start() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting: set the values as if chosen in the panel.
    void setType(doc::HoleType type);
    void setSize(const QString& size); // "M6": the clearance hole and the head's recess for it
    void setThroughAll(bool on);
    void setDepth(double mm);
    void setReverse(bool on);
    const doc::HoleParams& params() const { return m_params; }
    int holeCount() const { return m_holes; } // holes the preview shows

private:
    void buildPanel();
    void preview();
    void finish();
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;
    int sizeIndex() const; // the size list entry the values match (0: Custom)

    doc::HoleParams m_params;
    QUuid m_editing;
    QComboBox* m_type = nullptr;
    QComboBox* m_size = nullptr;
    LengthField* m_depth = nullptr;
    QComboBox* m_end = nullptr;
    QCheckBox* m_reverse = nullptr;
    int m_holes = 0;
    bool m_building = false;
    bool m_done = false;
};

} // namespace bl::ui
