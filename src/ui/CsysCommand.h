#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

#include <memory>
#include <vector>

namespace bl::ui {

class SelectionBox;

// Coordinate System (PLAN.md 6.7): an origin (the model origin, a reference point, or a picked
// corner, edge or face) with Z and X directions (default axes, reference axes, or a picked edge or
// face). The arrows are previewed in yellow; OK adds the feature (or changes the edited one) as
// one undo step.
class CsysCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit CsysCommand(CommandHost& host, const QUuid& editing = {});

    QString id() const override { return QStringLiteral("features.csys"); }
    QString title() const override { return tr("Coordinate System"); }
    QString iconName() const override { return QStringLiteral("csys"); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting.
    void setParams(const doc::CsysParams& params);
    // Picks a sub-shape of a body for the active box (origin, Z or X), as if clicked.
    bool pickShape(const QUuid& body, const TopoDS_Shape& shape);
    void setActiveBox(int box); // 0 origin, 1 Z direction, 2 X direction

private:
    void buildPanel();
    void addDirection(int box, const QString& title, doc::AxisRef& ref, bool& flip);
    void updateBoxes();
    void preview();
    void finish();
    doc::PartModel applied(QUuid* featureId) const;

    QUuid m_editing;
    doc::CsysParams m_params;
    std::shared_ptr<const doc::BuildState> m_before;
    std::vector<doc::PointRef> m_originChoices;   // what each Origin list entry stands for
    std::vector<doc::AxisRef> m_axisChoices[2];   // ... and each Z / X direction entry
    SelectionBox* m_box[3] = {nullptr, nullptr, nullptr};
    int m_activeBox = 0;
    bool m_building = false;
    bool m_selecting = false;
    bool m_done = false;
};

} // namespace bl::ui
