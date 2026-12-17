#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

namespace bl::ui {

class LengthField;
class PanelGroup;

class SurfaceCommand : public InteractiveCommand {
    Q_OBJECT
public:
    SurfaceCommand(CommandHost& host, doc::SurfaceKind kind, const QUuid& sketch = {}, const QUuid& editing = {});
    static QString label(doc::SurfaceKind kind);
    static QString icon(doc::SurfaceKind kind);
    QString id() const override { return QStringLiteral("features.") + iconName(); }
    QString title() const override { return label(m_params.kind); }
    QString iconName() const override { return icon(m_params.kind); }

    // Initial settings for the smoke demo, before the panel opens.
    void setParameters(const doc::SurfaceParams& p) { m_params = p; }
    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

private:
    void buildPanel();
    void sheetChoices(PanelGroup* group);
    void trimChoices(PanelGroup* group);
    void patchPoints(PanelGroup* group);
    void picks(PanelGroup* group, bool faces, const QString& prompt);
    void preview();
    doc::PartModel applied() const;

    doc::SurfaceParams m_params;
    QUuid m_id;
    int m_index;
    bool m_editing;
    bool m_selecting = false;
    bool m_done = false;
    bool m_building = false;
    std::vector<LengthField*> m_fields;
    std::shared_ptr<const doc::BuildState> m_before;
};

} // namespace bl::ui
