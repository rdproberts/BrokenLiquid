#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <memory>

namespace bl::ui {

class SelectionBox;

// Emboss and Engrave (PLAN.md §12.1): choose a sketch of closed shapes or text and pick the face to
// raise them from or cut them into: a flat face parallel to the sketch, or a cylinder they wrap
// round. The new faces are previewed in yellow; OK adds the feature (or changes the edited one) as
// one undo step.
class EmbossCommand : public InteractiveCommand {
    Q_OBJECT
public:
    EmbossCommand(CommandHost& host, bool engrave, const QUuid& selected = {}, const QUuid& editing = {});

    QString id() const override { return m_engrave ? QStringLiteral("features.engrave") : QStringLiteral("features.emboss"); }
    QString title() const override { return m_engrave ? tr("Engrave") : tr("Emboss"); }
    QString iconName() const override { return m_engrave ? QStringLiteral("engrave") : QStringLiteral("emboss"); }
    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting: picks the face as if clicked.
    void pick(const kernel::FaceRef& face);

private:
    void buildPanel();
    void preview();
    void apply(doc::PartModel& m) const;

    bool m_engrave; // as made: the name it gets
    int m_index;
    bool m_editing;
    bool m_busy = false;
    bool m_done = false;
    doc::Feature m_feature;
    std::shared_ptr<const doc::BuildState> m_before;
    SelectionBox* m_box = nullptr;
};

} // namespace bl::ui
