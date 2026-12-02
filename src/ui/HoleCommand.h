#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

class QCheckBox;
class QComboBox;
class QDoubleSpinBox;
class QLabel;

namespace bl::ui {

class LengthField;

// Hole (PLAN.md 6.7): drills a hole at each point of a sketch (or at its circles' centres) into
// the material: a plain bore, one with a counterbore or countersink, or a tapped hole with a
// cosmetic thread, blind with a drill point or through everything. Size lists fill in clearance
// holes for screws and tapped holes, ISO metric or ANSI inch. The holes are previewed while the
// values change, with the callout a drawing would give them; OK adds the feature (or changes the
// edited one) as one undo step, and refuses while the feature would fail.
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
    void setSize(const QString& size); // "M6": the clearance hole and the head's recess; "M6x1": tapped
    void setStandard(doc::HoleStandard standard); // also moves to the nearest size of the new standard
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
    void syncThreadName(); // the thread's name follows its diameter and pitch (empty: custom)
    void showCallout();

    doc::HoleParams m_params;
    QUuid m_editing;
    QComboBox* m_type = nullptr;
    QComboBox* m_size = nullptr;
    LengthField* m_depth = nullptr;
    QComboBox* m_end = nullptr;
    QCheckBox* m_reverse = nullptr;
    QLabel* m_callout = nullptr;
    int m_holes = 0;
    bool m_building = false;
    bool m_done = false;
};

} // namespace bl::ui
