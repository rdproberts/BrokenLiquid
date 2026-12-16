#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <memory>
#include <vector>

namespace bl::ui {

class SelectionBox;

// Curves in space (PLAN.md §12.1): a helix or flat spiral starting on a sketch's one circle, a
// sketch projected onto faces, or where faces meet a plane or other faces. The curve is previewed
// in yellow; OK adds the feature (or changes the edited one) as one undo step. Sweeps and pipes
// can then follow it.
class CurveCommand : public InteractiveCommand {
    Q_OBJECT
public:
    using Kind = doc::CurveKind;
    CurveCommand(CommandHost& host, Kind kind, const QUuid& selected = {}, const QUuid& editing = {});

    static QString icon(Kind kind);
    static QString label(Kind kind);

    QString id() const override { return QStringLiteral("features.") + iconName(); }
    QString title() const override { return label(m_feature.curve.kind); }
    QString iconName() const override { return icon(m_feature.curve.kind); }
    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting: picks a face of a body as if clicked into the active box.
    void pick(const kernel::FaceRef& face);
    void setParams(const doc::CurveParams& params);

private:
    void buildPanel();
    void preview();
    void apply(doc::PartModel& m) const;
    std::vector<kernel::FaceRef>& activeFaces();

    int m_index;
    bool m_editing;
    bool m_busy = false;
    bool m_done = false;
    doc::Feature m_feature;
    std::shared_ptr<const doc::BuildState> m_before;
    std::vector<doc::PlaneRef> m_planeChoices; // Intersection: what each entry of the plane list stands for
    SelectionBox* m_box[2] = {nullptr, nullptr};
    int m_activeBox = 0;
    QString m_hint;
};

} // namespace bl::ui
