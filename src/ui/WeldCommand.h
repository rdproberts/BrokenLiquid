#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

namespace bl::ui {

class PanelGroup;

class WeldCommand : public InteractiveCommand {
    Q_OBJECT
public:
    WeldCommand(CommandHost& host, doc::WeldKind kind, const QUuid& editing = {});
    static QString label(doc::WeldKind kind);
    static QString icon(doc::WeldKind kind);
    QString id() const override { return QStringLiteral("features.") + iconName(); }
    QString title() const override { return label(m_feature.weld.kind); }
    QString iconName() const override { return icon(m_feature.weld.kind); }

    void start() override;
    void unitsChanged() override;
    void selectionChanged() override;
    bool accept() override;
    void cancel() override;
    void setParams(const doc::WeldParams& p);

private:
    void buildPanel();
    void paths(PanelGroup* group);
    void length(PanelGroup* group, const QString& label, double& value);
    void angle(PanelGroup* group, const QString& label, double& value);
    void apply(doc::PartModel& m) const;
    void preview();

    doc::Feature m_feature;
    int m_index;
    bool m_editing;
    bool m_busy = false, m_done = false;
    std::shared_ptr<const doc::BuildState> m_before;
    QString m_hint;
};

} // namespace bl::ui
