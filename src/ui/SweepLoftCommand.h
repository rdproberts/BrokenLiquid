#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

#include <memory>
#include <utility>
#include <vector>

class QCheckBox;
class QComboBox;

namespace bl::ui {

// Sweep, Loft and their cuts (PLAN.md 6.7). A sweep moves the closed contours of one sketch (the
// profile) along the lines and arcs of another (the path); a loft makes a solid through the
// closed contour of each ticked sketch, in history order. The solid is previewed (yellow added,
// red cut away); OK adds the feature (or changes the edited one) as one undo step, and refuses
// while the feature would fail.
class SweepLoftCommand : public InteractiveCommand {
    Q_OBJECT
public:
    // `type`: Sweep or Loft. `sketch`: the open, selected or newest unused sketch, a starting
    // guess for the profile or path. Or `editing` an existing sweep or loft.
    SweepLoftCommand(CommandHost& host, doc::FeatureType type, bool cut, const QUuid& sketch,
                     const QUuid& editing = {});

    QString id() const override;
    QString title() const override;
    QString iconName() const override;

    void start() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting.
    void setProfile(const QUuid& sketch);
    void setPath(const QUuid& sketch);
    void setProfiles(const std::vector<QUuid>& sketches);
    void setRuled(bool ruled);
    void setKeepNormal(bool on);
    bool previewed() const { return m_previewed; }

private:
    bool sweep() const { return m_type == doc::FeatureType::Sweep; }
    bool cut() const { return sweep() ? m_sweep.cut : m_loft.cut; }
    void buildPanel();
    void preview();
    void finish();
    // The model with this feature applied (new or edited) and rebuilt.
    doc::PartModel applied(QUuid* featureId) const;
    // Sketches before the feature that no other feature uses, in history order, with whether
    // each has a closed contour.
    std::vector<std::pair<QUuid, bool>> candidates() const;

    doc::FeatureType m_type;
    QUuid m_editing;
    doc::SweepParams m_sweep;
    doc::LoftParams m_loft;
    int m_index = 0; // where the feature sits (or will) in the history
    std::vector<QUuid> m_profileChoices, m_pathChoices;
    std::vector<std::pair<QUuid, QCheckBox*>> m_loftChecks, m_railChecks;
    bool m_previewed = false;
    bool m_building = false;
    bool m_done = false;
};

} // namespace bl::ui
