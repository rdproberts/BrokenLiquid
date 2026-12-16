#pragma once

#include "assembly/AssemblyModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

class QLabel;

namespace bl::assembly {
class AssemblyDocument;
}

namespace bl::ui {

class SelectionBox;

// Component Pattern and Mirror Components (PLAN.md 12.1): components to copy, and the edge, axis or
// plane the copies go along, round or across. Picks go to the box that is active: the components
// first (any face of one picks the component), then the direction. The copies are previewed; OK
// adds the pattern, or changes the one being edited, as one undo step.
class ComponentPatternCommand : public InteractiveCommand {
    Q_OBJECT
public:
    ComponentPatternCommand(CommandHost& host, assembly::ComponentPattern::Kind kind,
                            const QUuid& editing = {});

    QString id() const override;
    QString title() const override;
    QString iconName() const override;

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // From the graphics area, the Assembly Tree or a script: a component to copy, or the direction.
    void pickComponent(const QUuid& component);
    void pickDirection(const assembly::MateRef& ref);
    // For the smoke test / scripting.
    void setCount(int count);
    void setSpacing(double value); // mm in a row, degrees round an axis (0: evenly)

private:
    assembly::AssemblyDocument* document() const;
    void buildPanel();
    void preview();
    void showPicks();
    void apply(assembly::AssemblyModel& model) const;
    bool complete() const { return !m_pattern.seeds.empty() && m_hasDirection; }

    QUuid m_editing;
    assembly::ComponentPattern m_pattern;
    bool m_hasDirection = false;
    bool m_directionActive = false; // which box picks go to
    SelectionBox* m_seedBox = nullptr;
    SelectionBox* m_directionBox = nullptr;
    QLabel* m_state = nullptr;
    bool m_selecting = false;
    bool m_building = false;
    bool m_previewing = false;
    bool m_done = false;
};

} // namespace bl::ui
