#pragma once

#include "assembly/AssemblyModel.h"
#include "ui/InteractiveCommand.h"
#include "ui/electrical/DatumPicks.h"

#include <QUuid>

#include <vector>

class QCheckBox;
class QComboBox;
class QLabel;

namespace bl::assembly {
class AssemblyDocument;
}

namespace bl::ui {

class LengthField;
class SelectionBox;

// Mate (PLAN.md 6.8): two faces, edges, planes or origins of different components, and how they go
// together. The likeliest type is chosen from what is picked, with the alignment that moves the
// components the least; the result is previewed. OK adds the mate and stays for the next one, OK
// with nothing picked closes. Editing a mate changes it as one undo step.
class MateCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit MateCommand(CommandHost& host, const QUuid& editing = {});

    QString id() const override { return QStringLiteral("assembly.mate"); }
    QString title() const override { return tr("Mate"); }
    QString iconName() const override { return QStringLiteral("mate"); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // Adds one side: from the graphics area, the Assembly Tree or a script. A third replaces the
    // second.
    void pick(const assembly::MateRef& ref);
    // For the smoke test / scripting.
    void setType(assembly::MateType type);
    void setValue(double value);

private:
    assembly::AssemblyDocument* document() const;
    void buildPanel();
    void picksChanged(); // which types fit, the likeliest one, its alignment
    void typeChanged();
    void orient();
    void preview();
    void showPicks();
    void apply(assembly::AssemblyModel& model) const; // the mate as it stands, added or changed
    bool complete() const { return m_picks.size() == 2 && !m_types.empty(); }
    QString nameOf(const assembly::MateRef& ref) const;

    QUuid m_editing;
    assembly::Mate m_mate;
    std::vector<assembly::MateRef> m_picks;
    std::vector<DatumPick> m_datums;
    std::vector<assembly::MateType> m_types; // what the type list offers
    SelectionBox* m_box = nullptr;
    QComboBox* m_type = nullptr;
    LengthField* m_distance = nullptr;
    LengthField* m_angle = nullptr;
    QCheckBox* m_alignment = nullptr;
    QCheckBox* m_flip = nullptr;
    QLabel* m_state = nullptr;
    int m_added = 0;
    bool m_selecting = false;
    bool m_building = false;
    bool m_previewing = false;
    bool m_done = false;
};

} // namespace bl::ui
