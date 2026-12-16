#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

class QListWidget;

namespace bl::ui {

class LengthField;
class SelectionBox;

class SplitScaleCommand : public InteractiveCommand {
    Q_OBJECT
public:
    SplitScaleCommand(CommandHost& host, doc::FeatureType type, const QUuid& editing = {});
    QString id() const override;
    QString title() const override;
    QString iconName() const override;
    void start() override;
    void unitsChanged() override;
    void selectionChanged() override;
    bool accept() override;
    void cancel() override;

    void pickFace(const kernel::FaceRef& face);
    void setScale(const doc::ScaleParams& scale);

private:
    void buildPanel();
    void scalePanel();
    void cutterPanel();
    void preview();
    void apply(doc::PartModel& m) const;
    std::vector<QUuid>& targets();

    doc::Feature m_feature;
    std::shared_ptr<const doc::BuildState> m_before;
    int m_index = 0;
    bool m_editing = false;
    bool m_busy = false;
    bool m_done = false;
    bool m_pickPlane = false;
    bool m_noneKept = false;
    QListWidget* m_pieces = nullptr;
    SelectionBox* m_faces = nullptr;
    std::vector<LengthField*> m_coords;
    QString m_hint;
};

} // namespace bl::ui
