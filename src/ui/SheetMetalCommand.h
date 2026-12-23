#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

namespace bl::ui {

class PanelGroup;
class SelectionBox;

class SheetMetalCommand : public InteractiveCommand {
    Q_OBJECT
public:
    SheetMetalCommand(CommandHost& host, doc::SheetKind kind, const QUuid& selected = {}, const QUuid& editing = {});
    static QString label(doc::SheetKind kind);
    static QString icon(doc::SheetKind kind);
    QString id() const override { return QStringLiteral("features.") + iconName(); }
    QString title() const override { return label(m_feature.sheet.kind); }
    QString iconName() const override { return icon(m_feature.sheet.kind); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;
    void setParams(const doc::SheetParams& p);

private:
    void panel();
    void rules();
    void length(PanelGroup* group, const QString& label, double& value);
    void apply(doc::PartModel& m) const;
    void preview();

    doc::Feature m_feature;
    int m_index = 0;
    bool m_editing = false, m_busy = false, m_done = false;
    std::shared_ptr<const doc::BuildState> m_before;
    SelectionBox* m_edges = nullptr;
    QString m_hint;
    QString m_ruleMaterial;
};

} // namespace bl::ui
