#pragma once

#include "doc/PartModel.h"
#include "render/OcctViewer.h"
#include "ui/InteractiveCommand.h"

namespace bl::ui {

class LengthField;
class SelectionBox;

class FaceEditCommand final : public InteractiveCommand, public render::ViewerInput {
    Q_OBJECT
public:
    FaceEditCommand(CommandHost& host, doc::FaceEditKind kind, const QUuid& editing = {});
    static QString label(doc::FaceEditKind kind);
    static QString icon(doc::FaceEditKind kind);
    QString id() const override { return QStringLiteral("features.") + iconName(); }
    QString title() const override { return label(m_feature.faceEdit.kind); }
    QString iconName() const override { return icon(m_feature.faceEdit.kind); }

    void start() override;
    void unitsChanged() override;
    void selectionChanged() override;
    bool accept() override;
    void cancel() override;

    bool ownsButtons() const override { return false; }
    bool mousePress(QMouseEvent* event) override;
    void mouseMove(QMouseEvent* event) override;
    bool mouseRelease(QMouseEvent* event) override;
    bool mouseDoubleClick(QMouseEvent*) override { return false; }

    void setParams(const doc::FaceEditParams& p);

private:
    void panel();
    void preview();
    void apply(doc::PartModel& next) const;
    void pick(const render::OcctViewer::Pick& hit);
    doc::Feature m_feature;
    std::shared_ptr<const doc::BuildState> m_before;
    int m_index;
    bool m_editing, m_busy = false, m_done = false;
    SelectionBox* m_faces = nullptr;
    SelectionBox* m_target = nullptr;
    LengthField* m_distance = nullptr;
    bool m_drag = false;
    double m_initial = 0;
    QPointF m_start, m_perMm;
};

} // namespace bl::ui
