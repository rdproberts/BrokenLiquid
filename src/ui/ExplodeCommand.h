#pragma once

#include "assembly/AssemblyModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

namespace bl::assembly {
class AssemblyDocument;
}

namespace bl::ui {

class SelectionBox;

// Exploded View (PLAN.md 12.1): the components moved apart step by step. A step is the components
// it moves, the edge, axis or face whose direction it moves them along, and how far. Picks go to
// the box that is active: the components first (any face of one picks the component), then the
// direction. New Step starts the next one. The view is shown exploded while it is made; OK keeps
// it, shown, as one undo step.
class ExplodeCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit ExplodeCommand(CommandHost& host, const QUuid& editing = {});

    QString id() const override;
    QString title() const override;
    QString iconName() const override;

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // From the graphics area, the Assembly Tree or a script: for the step being made.
    void pickComponent(const QUuid& component, const QUuid& inner = {}); // `inner`: one component of that sub-assembly
    void pickDirection(const assembly::MateRef& ref);
    void setDistance(double mm);
    void newStep();
    int steps() const { return static_cast<int>(m_view.steps.size()); }

private:
    assembly::AssemblyDocument* document() const;
    assembly::ExplodeStep& step() { return m_view.steps[static_cast<size_t>(m_current)]; }
    const assembly::ExplodeStep& step() const { return m_view.steps[static_cast<size_t>(m_current)]; }
    bool hasDirection() const;
    void buildPanel();
    void preview();
    void showPicks();
    void apply(assembly::AssemblyModel& model) const;

    QUuid m_editing;
    assembly::ExplodedView m_view;
    int m_current = 0;
    std::vector<bool> m_directed; // whether each step has had its direction picked
    bool m_directionActive = false;
    bool m_pickInside = false; // clicks take parts of sub-assemblies
    SelectionBox* m_componentBox = nullptr;
    SelectionBox* m_directionBox = nullptr;
    bool m_selecting = false;
    bool m_building = false;
    bool m_previewing = false;
    bool m_done = false;
};

} // namespace bl::ui
