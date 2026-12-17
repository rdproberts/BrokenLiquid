#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

namespace bl::ui {

class PanelGroup;

class PlasticCommand : public InteractiveCommand {
    Q_OBJECT
public:
    PlasticCommand(CommandHost& host, doc::PlasticKind kind, const QUuid& editing = {});
    static QString label(doc::PlasticKind kind);
    static QString icon(doc::PlasticKind kind);
    QString id() const override { return QStringLiteral("features.") + iconName(); }
    QString title() const override { return label(m_feature.plastic.kind); }
    QString iconName() const override { return icon(m_feature.plastic.kind); }

    void start() override;
    void unitsChanged() override;
    void selectionChanged() override;
    bool accept() override;
    void cancel() override;
    void setParams(const doc::PlasticParams& p);

private:
    void buildPanel();
    void locations(PanelGroup* group);
    void sizes();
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
