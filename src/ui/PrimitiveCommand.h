#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

namespace bl::ui {

class PanelGroup;

class PrimitiveCommand : public InteractiveCommand {
    Q_OBJECT
public:
    PrimitiveCommand(CommandHost& host, doc::PrimitiveKind kind, const QUuid& selected = {},
                     const QUuid& editing = {});

    static QString label(doc::PrimitiveKind kind);
    static QString icon(doc::PrimitiveKind kind);
    QString id() const override { return QStringLiteral("features.") + iconName(); }
    QString title() const override { return label(m_params.kind); }
    QString iconName() const override { return icon(m_params.kind); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    void setParams(const doc::PrimitiveParams& params); // smoke demo

private:
    void buildPanel();
    void pathPanel();
    void placementPanel();
    void length(PanelGroup* group, const QString& label, double& value);
    void preview();
    void apply(doc::PartModel& model) const;
    void finish();

    doc::PrimitiveParams m_params;
    QUuid m_editing, m_id;
    int m_index = 0;
    std::shared_ptr<const doc::BuildState> m_before;
    QString m_hint;
    bool m_busy = false;
    bool m_done = false;
};

} // namespace bl::ui
