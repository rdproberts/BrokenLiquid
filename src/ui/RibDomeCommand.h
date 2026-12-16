#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

namespace bl::ui {

class LengthField;
class SelectionBox;

class RibDomeCommand : public InteractiveCommand {
    Q_OBJECT
public:
    enum class Kind { Rib, Web, Dome };
    RibDomeCommand(CommandHost& host, Kind kind, const QUuid& selected = {}, const QUuid& editing = {});

    QString id() const override { return QStringLiteral("features.") + iconName(); }
    QString title() const override;
    QString iconName() const override;
    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;
    void pick(const kernel::FaceRef& face);

private:
    void buildPanel();
    void preview();
    void apply(doc::PartModel& m) const;

    Kind m_kind;
    int m_index;
    bool m_editing;
    bool m_busy = false;
    bool m_done = false;
    doc::Feature m_feature;
    std::shared_ptr<const doc::BuildState> m_before;
    LengthField* m_size = nullptr;
    SelectionBox* m_box = nullptr;
    QString m_hint;
};

} // namespace bl::ui
