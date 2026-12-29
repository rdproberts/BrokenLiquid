#pragma once

#include "doc/PartModel.h"
#include "ui/InteractiveCommand.h"

#include <QUuid>

#include <memory>

class QCheckBox;
class QTableWidget;

namespace bl::ui {

class PanelGroup;
class SelectionBox;

// Connection Point and Clip Point (docs/adr/0019-connection-points.md). For a connector: click the first pin, click the
// one in the far corner, say how many there are. The way out comes from the first pick and Up from both, until they are
// chosen by hand. Arrows are previewed in yellow; OK adds the feature (or changes the edited one) as one undo step.
class ConnectionCommand : public InteractiveCommand {
    Q_OBJECT
public:
    ConnectionCommand(CommandHost& host, doc::ConnectionKind kind, const QUuid& editing = {});

    QString id() const override { return isClip() ? QStringLiteral("features.clip-point") : QStringLiteral("features.connection-point"); }
    QString title() const override { return isClip() ? tr("Clip Point") : tr("Connection Point"); }
    QString iconName() const override { return isClip() ? QStringLiteral("clip-point") : QStringLiteral("connection-point"); }

    void start() override;
    void selectionChanged() override;
    void unitsChanged() override;
    bool accept() override;
    void cancel() override;

    // For the smoke test / scripting.
    enum Box { First, Last, Out, Up, BoxCount };
    void setActiveBox(Box box);
    void findPins(bool demo = false);
    // Picks a sub-shape of a body for the active box, as if clicked.
    bool pickShape(const QUuid& body, const TopoDS_Shape& shape);
    void setPins(int perRow, int rows, doc::PinOrder order = doc::PinOrder::AlongRows);
    const doc::ConnectionParams& params() const { return m_params; }

private:
    bool isClip() const { return m_params.kind == doc::ConnectionKind::Clip; }
    void buildPanel();
    void addPlace(PanelGroup* group, Box box, const QString& hint, doc::PointParams& place);
    void addDirection(PanelGroup* group, Box box, const QString& label, doc::Heading& heading, bool& byHand);
    void addPins();
    void updateBoxes();
    void changed(); // works out what was not chosen by hand, and previews
    doc::ConnectionParams resolvedPins() const;
    void preview();
    void finish();
    doc::PartModel applied(QUuid* featureId) const;

    QUuid m_editing;
    doc::ConnectionParams m_params;
    std::shared_ptr<const doc::BuildState> m_before;
    SelectionBox* m_box[BoxCount]{};
    Box m_activeBox = First;
    bool m_outByHand = false, m_upByHand = false;
    bool m_building = false;
    bool m_selecting = false;
    bool m_done = false;
};

} // namespace bl::ui
