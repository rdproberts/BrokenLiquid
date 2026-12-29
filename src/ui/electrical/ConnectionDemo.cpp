#include "ui/MainWindow.h"

#include "doc/Connection.h"
#include "doc/Document.h"
#include "doc/Rebuild.h"
#include "ui/DocumentView.h"
#include "ui/electrical/ConnectionCommand.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRepPrimAPI_MakeTorus.hxx>
#include <BRep_Builder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>

#include <QTimer>

#include <spdlog/spdlog.h>

namespace bl::ui {

// A header of 2 x 8 pins as a supplier's file gives it, with a ring beside it: the pins from two clicks and a count, and
// the ring as a clip.
void MainWindow::runConnectionDemo(const QString& demo) {
    const bool stopInPanel = demo == QLatin1String("connection-points-panel"), find = demo.startsWith(QLatin1String("find-pins"));
    constexpr double kPitch = 2.54, kWide = 0.64;
    TopoDS_Compound header;
    BRep_Builder builder;
    builder.MakeCompound(header);
    builder.Add(header, BRepPrimAPI_MakeBox(8 * kPitch, 2.5, 2 * kPitch).Shape());
    const auto pin = [&](int column, int row) { return gp_Pnt((column + 0.5) * kPitch, 11.0, (1.5 - row) * kPitch); };
    for (int row = 0; row < 2; ++row) {
        for (int column = 0; column < 8; ++column) {
            const gp_Pnt end = pin(column, row);
            builder.Add(header, BRepPrimAPI_MakeBox(gp_Pnt(end.X() - kWide / 2, 2.5, end.Z() - kWide / 2), kWide, 8.5, kWide).Shape());
        }
    }
    const TopoDS_Shape ring = BRepPrimAPI_MakeTorus(gp_Ax2(gp_Pnt(28, 5, kPitch), gp::DX()), 4.0, 1.0).Shape();
    doc::Document* d = activeDocument();
    if (!d || !m_activeView) {
        spdlog::error("Connector demo needs a part");
        return;
    }
    d->transact(tr("Import"), [&](doc::PartModel& m) {
        doc::addImport(m, header, tr("Header"), QStringLiteral("header-2x8.step"), {});
        doc::addImport(m, ring, tr("Ring"), QStringLiteral("ring.step"), {});
        return true;
    });
    m_activeView->viewer()->setStandardView(render::StandardView::Isometric);

    const doc::Body body = d->model().bodies.front();
    const auto endOf = [&](const gp_Pnt& middle) {
        for (TopExp_Explorer it(body.shape, TopAbs_FACE); it.More(); it.Next()) {
            const kernel::FaceSignature s = kernel::signatureOf(TopoDS::Face(it.Current()));
            if (s.planar && s.centroid.Distance(middle) < 1e-6) {
                return TopoDS::Face(it.Current());
            }
        }
        return TopoDS_Face();
    };
    startCommand(std::make_unique<ConnectionCommand>(*this, doc::ConnectionKind::Pins));
    auto* command = dynamic_cast<ConnectionCommand*>(m_command.get());
    if (find && command) {
        if (demo == QLatin1String("find-pins-list")) {
            QTimer::singleShot(0, this, [this] {
                if (auto* running = dynamic_cast<ConnectionCommand*>(m_command.get())) running->findPins();
            });
            return;
        }
        command->findPins(true);
        finishCommand(true);
        const auto& found = d->model().connections;
        spdlog::info("demo find-pins: {} connections, {} pins", found.size(),
                     found.empty() ? 0 : found.front().pins.size());
        m_activeView->viewer()->fitAll();
        return;
    }
    if (!command || !command->pickShape(body.id, endOf(pin(0, 0))) || !command->pickShape(body.id, endOf(pin(7, 1)))) {
        spdlog::error("demo connection-points: picks refused");
        return;
    }
    command->setPins(8, 2, doc::PinOrder::Zigzag);
    if (stopInPanel) {
        return;
    }
    finishCommand(true);
    d->transact(tr("Clip"), [&](doc::PartModel& m) {
        doc::Feature f;
        f.type = doc::FeatureType::Connection;
        f.name = tr("Clip%1").arg(++m.clipCount);
        f.connection.kind = doc::ConnectionKind::Clip;
        f.connection.at = {doc::PointKind::Coordinates, {}, 28, 5, kPitch};
        f.connection.out.along = {1, 0, 0};
        f.connection.largest = 6.0;
        m.features.push_back(std::move(f));
        return true;
    });
    const doc::PartModel& m = d->model();
    if (m.connections.size() != 2 || m.connections[0].pins.size() != 16) {
        spdlog::error("demo connection-points: refused");
        return;
    }
    const gp_Pnt last = m.connections[0].pins.back().at;
    spdlog::info("demo connection-points: {} pins, the last at ({:.2f}, {:.2f}, {:.2f}), {:.6f} mm from its place",
                 m.connections[0].pins.size(), last.X(), last.Y(), last.Z(), last.Distance(pin(7, 1)));
    m_activeView->viewer()->fitAll();
}

} // namespace bl::ui
