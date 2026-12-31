#include "assembly/AssemblyDocument.h"
#include "assembly/Plug.h"
#include "ui/DocumentView.h"
#include "ui/electrical/ConnectorTools.h"

#include <QApplication>
#include <QMouseEvent>

#include <spdlog/spdlog.h>

namespace bl::ui {

// A pair of connectors, handled as people do: the joined pair is dragged, pulled apart, and put together again.
void runPlugDemo(DocumentView& view) {
    auto& doc = *view.assembly();
    auto* viewer = view.viewer();
    const auto model = [&]() -> const assembly::AssemblyModel& { return doc.model(); };
    const QUuid socket = model().components[0].id, plug = model().components[1].id;
    int wrong = 0;
    const auto expect = [&](bool ok, const char* what) {
        if (!ok) {
            ++wrong;
            spdlog::error("demo mating-pair-drag: {}", what);
        }
        QApplication::processEvents();
    };
    const auto placeOf = [&](const QUuid& id) { return gp_Pnt(model().component(id)->placement.position); };
    // Somewhere on a component that nothing else covers.
    const auto gripOf = [&](const QUuid& id) -> QPointF {
        QPointF best(-1, -1);
        double nearest = 1e9;
        const QPointF middle = viewer->toWidget(placeOf(id));
        for (int x = 4; x < viewer->width(); x += 8) {
            for (int y = 4; y < viewer->height(); y += 8) {
                const double away = QLineF(middle, QPointF(x, y)).length();
                if (away >= nearest) {
                    continue;
                }
                if (const auto hit = viewer->detectAt(QPointF(x, y)); hit && view.bodyOf(hit->object) == id) {
                    best = {double(x), double(y)};
                    nearest = away;
                }
            }
        }
        return best;
    };
    const auto drag = [&](QPointF from, QPointF to) {
        const auto send = [&](QEvent::Type type, QPointF at, Qt::MouseButton button, Qt::MouseButtons held) {
            QMouseEvent e(type, at, viewer->mapToGlobal(at), button, held, Qt::NoModifier);
            QApplication::sendEvent(viewer, &e);
            QApplication::processEvents();
        };
        send(QEvent::MouseMove, from, Qt::NoButton, Qt::NoButton);
        send(QEvent::MouseButtonPress, from, Qt::LeftButton, Qt::LeftButton);
        for (int i = 1; i <= 8; ++i) {
            send(QEvent::MouseMove, from + (to - from) * (i / 8.0), Qt::NoButton, Qt::LeftButton);
        }
        send(QEvent::MouseButtonRelease, to, Qt::LeftButton, Qt::NoButton);
    };

    doc.transact(QObject::tr("Float"), [&](assembly::AssemblyModel& m) { return m.component(socket)->fixed = false, true; });
    gp_Pnt was = placeOf(plug);
    const double apart = was.Distance(placeOf(socket));
    QPointF grip = gripOf(plug);
    drag(grip, grip + QPointF(70, 40));
    expect(placeOf(plug).Distance(was) > 1.0, "the joined pair does not move with its plug");
    expect(model().mates.size() == 1 && std::abs(placeOf(plug).Distance(placeOf(socket)) - apart) < 1e-6, "the pair comes apart when it is dragged");

    doc.transact(QObject::tr("Unplug"), [&](assembly::AssemblyModel& m) { return assembly::unplug(m, plug), true; });
    was = placeOf(plug);
    grip = gripOf(plug);
    drag(grip, grip + QPointF(-260, -120));
    expect(model().mates.empty() && placeOf(plug).Distance(was) > 10.0, "the plug cannot be pulled away");
    was = placeOf(plug);

    const auto& pins = model().component(socket)->part->connections.front().pins;
    const QPointF contact = viewer->toWidget(pins[pins.size() / 2].at.Transformed(model().component(socket)->shown()));
    drag(gripOf(plug), contact);
    expect(model().mates.size() == 1 && model().mates.front().contacts.size() == pins.size(), "the plug does not go into the socket it is dropped on");
    doc.undo();
    expect(model().mates.empty() && placeOf(plug).Distance(was) < 1e-6, "undo does not put the plug back to where the drag began");
    doc.redo();
    expect(model().mates.size() == 1, "redo does not plug it in again");
    view.viewer()->fitAll();
    spdlog::info("demo mating-pair-drag: {} wrong", wrong);
}

} // namespace bl::ui
