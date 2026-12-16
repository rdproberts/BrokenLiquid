#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <memory>

namespace bl::ui {

class SelectionBox;

// Modelled Thread (PLAN.md §12.1): pick the side of a shaft or the wall of a hole, choose a
// standard and size (the one that suits the face is offered first), how long and where it starts.
// The threaded faces are previewed in yellow; OK adds the feature (or changes the edited one) as
// one undo step.
class ThreadCommand : public InteractiveCommand {
    Q_OBJECT
public:
    ThreadCommand(CommandHost& host, const QUuid& editing = {});

    QString id() const override { return QStringLiteral("features.thread"); }
    QString title() const override { return tr("Thread"); }
    QString iconName() const override { return QStringLiteral("thread"); }
    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting: picks the face as if clicked, then a size (empty: keep).
    void pick(const kernel::FaceRef& face, const QString& size = {});

private:
    void buildPanel();
    void preview();
    void apply(doc::PartModel& m) const;
    void setSize(const QString& size);
    // Picks the size that suits the face, unless the user chose one.
    void suggestSize();

    int m_index;
    bool m_editing;
    bool m_busy = false;
    bool m_done = false;
    bool m_sizeChosen = false; // the user picked a size: a new face does not change it
    doc::Feature m_feature;
    std::shared_ptr<const doc::BuildState> m_before;
    SelectionBox* m_box = nullptr;
};

} // namespace bl::ui
