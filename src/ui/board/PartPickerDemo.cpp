// The component picker with a few made-up components, in a folder of its own: --smoke-demo component-picker. With another name
// after it, component-picker-ldo, it searches for that.

#include "core/Settings.h"
#include "ui/MainWindow.h"
#include "ui/board/PartPicker.h"

#include <QCoreApplication>
#include <QTemporaryDir>
#include <QThread>

#include <spdlog/spdlog.h>

namespace bl::ui {
namespace {

using namespace board;

WholePart componentOf(const char* name, const char* symbol, const Package& package) {
    WholePart whole{.part = {.name = QString::fromUtf8(name), .symbol = QLatin1String(symbol)}};
    whole.symbol = std::make_shared<const electrical::Symbol>(*electrical::standardSymbols().find(whole.part.symbol));
    whole.part.built = QStringLiteral("In this picture");
    const Footprint footprint = footprintOf(package);
    whole.part.footprints = {{.footprint = footprint.name, .package = package}};
    whole.footprints.insert(footprint.name, std::make_shared<const Footprint>(footprint));
    return whole;
}

Package chip(const char* name, double length, double width, double end, double height) {
    Package p;
    p.name = QLatin1String(name);
    p.span = length, p.leadWidth = width, p.foot = end, p.height = height;
    return p;
}

void fill(Libraries& libraries) {
    const std::array sizes{chip("0402", 1.0, 0.5, 0.25, 0.35), chip("0603", 1.6, 0.8, 0.3, 0.45), chip("0805", 2.0, 1.25, 0.4, 0.5), chip("1206", 3.1, 1.6, 0.45, 0.6)};
    for (const Package& size : sizes) {
        for (const auto& [kind, symbol, family, volts] : {std::tuple{"Resistor", "resistor", Quantity::Resistance, "75 V"}, {"Capacitor", "capacitor", Quantity::Capacitance, "50 V"}}) {
            WholePart whole = componentOf(kind, symbol, size);
            whole.part.name = QStringLiteral("%1 %2").arg(QLatin1String(kind), size.name);
            whole.part.description = family == Quantity::Resistance ? QStringLiteral("Thick film, 1%") : QStringLiteral("Ceramic, X7R, 10%");
            whole.part.family = family;
            whole.part.fields = {{QStringLiteral("Voltage"), QLatin1String(volts)}};
            libraries.save(whole);
        }
    }
    Package tab;
    tab.kind = PackageKind::SmallOutline;
    tab.name = QStringLiteral("SOT-223");
    tab.pins = 4, tab.pitch = 2.3, tab.tab = 3.0;
    tab.span = 7.0, tab.foot = 0.95, tab.leadWidth = 0.72, tab.bodyAcross = 3.5, tab.bodyAlong = 6.5, tab.height = 1.8;
    WholePart ldo = componentOf("LDO 3.3 V 1 A", "regulator", tab);
    ldo.part.value = QStringLiteral("LDO33");
    ldo.part.description = QStringLiteral("Linear regulator with a low drop");
    ldo.part.numbers = {{QStringLiteral("Contoso"), QStringLiteral("CT1117-33")}, {QStringLiteral("Fabrikam"), QStringLiteral("FK33-S")}};
    ldo.part.fields = {{QStringLiteral("Current"), QStringLiteral("1 A")}};
    ldo.part.dataSheet = QStringLiteral("https://example.com/ct1117.pdf");
    ldo.part.footprints[0].pins = {{QStringLiteral("2"), {QStringLiteral("2"), QStringLiteral("4")}}};
    ldo.part.built.clear();
    libraries.save(ldo);
}

} // namespace

void MainWindow::runPartPickerDemo(const QString& search) {
    auto* folder = new QTemporaryDir; // for as long as the program runs
    auto* settings = new Settings;
    auto* libraries = new Libraries(*settings, folder->filePath(QStringLiteral("own")), this);
    connect(QCoreApplication::instance(), &QCoreApplication::aboutToQuit, this, [folder] { delete folder; });
    fill(*libraries);
    libraries->setFavourite({libraries->entries()[1].id, QStringLiteral("Resistor 0603")}, true);
    auto* dialog = new PartDialog(electrical::SymbolStyle::Iec, this, *libraries);
    dialog->picker().setText(search.isEmpty() ? QStringLiteral("10k 0603") : search);
    dialog->open();
    for (int i = 0; i < 200 && (i < 5 || dialog->picker().isDrawing()); ++i) { // the picture is to have the body in it
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(20);
    }
    const auto picked = dialog->picker().picked();
    spdlog::info("demo component-picker: {} {}", picked ? picked->key.name.toStdString() : "nothing", picked ? picked->value.toStdString() : "");
}

} // namespace bl::ui
