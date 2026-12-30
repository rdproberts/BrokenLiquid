#pragma once

#include "assembly/AssemblyDocument.h"
#include "electrical/RouteDraft.h"
#include "render/OcctViewer.h"
#include "ui/InteractiveCommand.h"

#include <gp_Pln.hxx>

class QListWidget;
class QCheckBox;
class QLabel;

namespace bl::ui {
class LengthField;

class RouteCommand : public InteractiveCommand, public render::ViewerInput {
public:
    RouteCommand(CommandHost& host, QUuid edit, assembly::AssemblyDocument* assembly, QUuid owner);
    QString id() const override { return QStringLiteral("electrical.route"); }
    QString title() const override { return tr("Route Cable (Preview)"); }
    QString iconName() const override { return QStringLiteral("route-cable"); }
    void start() override;
    void cancel() override;
    bool accept() override;
    void unitsChanged() override;
    void deletePressed() override;
    bool mousePress(QMouseEvent* event) override;
    void mouseMove(QMouseEvent* event) override;
    bool mouseRelease(QMouseEvent* event) override;
    bool mouseDoubleClick(QMouseEvent*) override { return true; }
    bool ownsButtons() const override { return m_held >= 0 || m_split >= 0; }
    void viewChanged() override;
    void demo(bool bare);

private:
    using Pick = electrical::RoutePick;
    void buildPanel();
    void refresh(int row);
    void selected();
    void preview(const Pick* hover = nullptr);
    void add(Pick p);
    Pick pick(QPointF at) const;
    int nearest(QPointF at, const std::vector<gp_Pnt>& positions, double pixels) const;
    const assembly::Component* owner() const;
    void finish();

    QUuid m_edit, m_owner;
    QPointer<assembly::AssemblyDocument> m_assembly;
    QPointer<render::OcctViewer> m_viewer;
    render::ViewerInput* m_previous = nullptr;
    electrical::RouteDraft m_draft;
    std::vector<Pick> m_targets;
    std::vector<gp_Pnt> m_mids, m_arrows;
    QListWidget* m_list = nullptr;
    QCheckBox* m_stick = nullptr;
    QLabel* m_note = nullptr;
    LengthField *m_radius = nullptr, *m_coords[3]{};
    int m_held = -1, m_axis = -1, m_before = -1, m_split = -1;
    bool m_dragging = false, m_busy = false;
    QPointF m_press;
    gp_Pnt m_origin;
    gp_Pln m_plane;
    QString m_colourError;
};
} // namespace bl::ui
