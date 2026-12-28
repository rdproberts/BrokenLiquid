// A picture of the 3D bodies of all kinds of packages, on their pads: --smoke-demo package-bodies.

#include "board/PackageForm.h"
#include "doc/Document.h"
#include "doc/Rendering.h"
#include "render/OcctViewer.h"
#include "ui/DocumentView.h"
#include "ui/MainWindow.h"

#include <BRepPrimAPI_MakeBox.hxx>
#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

#include <algorithm>
#include <numbers>

namespace bl::ui {
namespace {

using namespace board;

Package package(PackageKind kind, const char* name, int pins, double pitch, Range span, Range foot, Range width, Range across, Range along, Range height) {
    Package p;
    p.name = name;
    p.kind = kind, p.pins = pins, p.pitch = pitch;
    p.span = span, p.foot = foot, p.leadWidth = width, p.bodyAcross = across, p.bodyAlong = along, p.height = height;
    return p;
}

// In rows, from the back to the front.
QList<QList<Package>> rows() {
    using enum PackageKind;
    Package plcc = package(Quad, "PLCC-44", 44, 1.27, 17.5, 1.3, 0.43, 16.6, 16.6, 4.4), qfn = package(NoLeadFour, "QFN-32", 32, 0.5, 5.0, 0.4, 0.24, {}, {}, 0.9);
    plcc.lead = LeadForm::J;
    qfn.thermalAcross = qfn.thermalAlong = 3.3;
    Package tab = package(SmallOutline, "SOT-223", 4, 2.3, 7.0, 0.95, 0.72, 3.5, 6.5, 1.8), small = package(SmallOutline, "SOT-23", 6, 0.95, 2.8, 0.45, 0.4, 1.6, 2.9, 1.1);
    tab.tab = 3.0;
    small.without = {"2", "4", "6"};
    Package flat = package(Moulded, "SMF", 2, 0, 3.7, 0.6, 1.0, 2.8, 1.8, 1.0), diode = package(Lying, "DO-41", 2, 0, 10.16, {}, 0.8, 5.0, 2.6, {});
    flat.lead = LeadForm::Flat;
    diode.polarised = true;
    Package can = package(Upright, "C 8x12", 2, 0, 3.5, {}, 0.6, 8.0, {}, 12.0), pins = package(Header, "Header", 16, 2.54, {}, {}, 0.64, {}, {}, 8.5);
    can.polarised = true;
    pins.pinsAcross = 2;
    return {{pins, can, package(DualInLine, "DIP-14", 14, 2.54, 7.62, {}, 0.46, 6.4, 19.0, 4.5), plcc},
            {package(BallGrid, "BGA-100", 100, 0.8, {}, {}, 0.45, 9.0, 9.0, 1.1), package(Quad, "LQFP-48", 48, 0.5, 9.0, 0.6, 0.22, 7.0, 7.0, 1.6),
             package(SmallOutline, "SOIC-16", 16, 1.27, 10.3, 0.8, 0.42, 7.5, 10.3, 2.5), tab, qfn, diode},
            {package(Lying, "R-0207", 2, 0, 10.16, {}, 0.6, 6.3, 2.4, {}), package(Moulded, "SMA", 2, 0, 5.1, 1.1, 1.45, 4.2, 2.7, 2.1), flat, small,
             package(NoLeadTwo, "DFN-8", 8, 0.65, 3.0, 0.32, 0.4, {}, 3.0, 0.75), package(Chip, "1206", 2, 0, 3.1, 0.45, 1.6, {}, {}, 0.6),
             package(Chip, "0603", 2, 0, 1.6, 0.3, 0.8, {}, {}, 0.45)}};
}

} // namespace

void MainWindow::runPackageDemo() {
    doc::Document* d = newPart();
    gp_Trsf upright; // Y is up in a part
    upright.SetRotation(gp::OX(), -std::numbers::pi / 2.0);
    const auto colors = doc::packageColors();
    BRep_Builder builder;
    TopoDS_Compound pads;
    builder.MakeCompound(pads);
    d->transact(tr("Import"), [&](doc::PartModel& m) {
        double y = 0.0;
        for (const QList<Package>& row : rows()) {
            double x = -34.0, most = 0.0;
            for (const Package& p : row) {
                const Footprint f = footprintOf(p);
                const double w = planar::toMm(f.courtyard[2].x), h = planar::toMm(f.courtyard[2].y);
                x += w;
                gp_Trsf at;
                at.SetTranslation(gp_Vec(x, y - h, 0.0));
                const TopLoc_Location place(upright * at); // one for all: faces are only the same with the same location
                kernel::PackageBody body = kernel::packageBody(formOf(p, BodySize::Usual));
                kernel::ShapeColors look = body.colors(colors);
                for (auto& [face, color] : look.faces) {
                    face.Move(place);
                }
                doc::addImport(m, body.shape.shape.Moved(place), p.name, {}, std::move(look));
                for (const Pad& pad : f.pads) {
                    const double px = planar::toMm(pad.size.x), py = planar::toMm(pad.shape == PadShape::Circle ? pad.size.x : pad.size.y);
                    builder.Add(pads, BRepPrimAPI_MakeBox(gp_Pnt(planar::toMm(pad.at.x) - 0.5 * px, planar::toMm(pad.at.y) - 0.5 * py, -0.035), px, py, 0.034)
                                          .Shape()
                                          .Moved(place));
                }
                x += w + 2.5;
                most = std::max(most, 2.0 * h);
            }
            y -= most + 2.0;
        }
        kernel::ShapeColors gold, green;
        gold.all = kernel::Rgb{0.82, 0.65, 0.34};
        green.all = kernel::Rgb{0.10, 0.36, 0.22};
        doc::addImport(m, pads, tr("Pads"), {}, gold);
        doc::addImport(m, BRepPrimAPI_MakeBox(gp_Pnt(-36.0, y, -1.6), 72.0, 2.0 - y, 1.565).Shape().Moved(TopLoc_Location(upright)), tr("Board"), {}, green);
        return true;
    });
    m_activeView->viewer()->setStandardView(render::StandardView::Isometric);
    m_activeView->viewer()->fitAll();
}

} // namespace bl::ui
