#pragma once

#include "assembly/StandardParts.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>
#include <memory>
#include <optional>

class QLabel;

namespace bl::assembly {
class AssemblyDocument;
}

namespace bl::ui {

class SelectionBox;

// Insert Standard Part (PLAN.md 12.1): a screw, nut, washer, pin or bearing of a standard, made as a
// part file in the assembly's "Standard Parts" folder. Picking the round face of a hole sizes it for
// the hole and mates it in from the hole's upper end (or the other, with Flip); without a hole it
// goes beside the assembly. The part is previewed where it will go; OK inserts it as one undo step.
class StandardPartCommand : public InteractiveCommand {
    Q_OBJECT
public:
    explicit StandardPartCommand(CommandHost& host);

    QString id() const override;
    QString title() const override;
    QString iconName() const override;

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // From the graphics area or a script: the hole the part goes in.
    bool pickHole(const assembly::MateRef& face);
    // For the smoke test / scripting.
    void setFamily(const QString& idOrName);
    void setSize(const QString& size);
    void setFlipped(bool other);
    void setFitting(const doc::Fitting& fitting);
    const assembly::StandardPart& part() const { return m_part; }
    QUuid inserted() const { return m_inserted; }

private:
    assembly::AssemblyDocument* document() const;
    const assembly::StandardFamily& family() const;
    void buildPanel();
    bool electricalPanel();
    int m_preset = 0;
    void fitHole();
    void sizeForHole();
    void preview();

    assembly::StandardPart m_part;
    std::optional<assembly::MateRef> m_holeFace;
    std::optional<assembly::HoleFit> m_hole;
    bool m_flipped = false;
    std::shared_ptr<const doc::PartModel> m_built; // the part as previewed
    QString m_builtName;
    QUuid m_inserted;
    SelectionBox* m_holeBox = nullptr;
    QLabel* m_state = nullptr;
    bool m_selecting = false;
    bool m_building = false;
    bool m_done = false;
};

} // namespace bl::ui
