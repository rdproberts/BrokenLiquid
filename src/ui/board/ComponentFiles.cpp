#include "ui/board/ComponentFiles.h"

#include "assembly/AssemblyFile.h"
#include "assembly/AssemblyRebuild.h"
#include "assembly/SubAssembly.h"
#include "core/Settings.h"
#include "doc/PartFile.h"

#include <QCoreApplication>
#include <QFileInfo>
#include <QStringList>

namespace bl::ui {
namespace {

QString tr(const char* text) { return QCoreApplication::translate("ComponentFiles", text); }

QString partFilter() { return tr("BrokenLiquid parts (*.blpart)"); }
QString assemblyFilter() { return tr("BrokenLiquid assemblies (*.blasm)"); }
QString boardFilter() { return tr("BrokenLiquid circuit boards (*.blpcb)"); }

} // namespace

bool isModelFile(const QString& path) {
    return QFileInfo(path).suffix().compare(QLatin1String(doc::kPartExtension), Qt::CaseInsensitive) == 0 || assembly::isAssemblyFile(path) ||
           assembly::partReaderFor(path);
}

QString modelFilter() {
    const bool boards = Settings::global().get<bool>("ui.previewBoards", false);
    QStringList all{boards ? tr("Parts, assemblies and circuit boards (*.blpart *.blasm *.blpcb)") : tr("Parts and assemblies (*.blpart *.blasm)"), partFilter(),
                    assemblyFilter()};
    if (boards) {
        all << boardFilter();
    }
    return all.join(QStringLiteral(";;"));
}

QString filterFor(const QString& file) { return assembly::isAssemblyFile(file) ? assemblyFilter() : assembly::partReaderFor(file) ? boardFilter() : partFilter(); }

QString modelIcon(const QString& file) {
    const assembly::PartReader* reader = assembly::partReaderFor(file);
    return reader ? reader->icon : assembly::isAssemblyFile(file) ? QStringLiteral("tree-assembly") : QStringLiteral("tree-part");
}

QString openModelText(const QString& file) {
    return assembly::partReaderFor(file) ? tr("Open Circuit Board") : assembly::isAssemblyFile(file) ? tr("Open Assembly") : tr("Open Part");
}

} // namespace bl::ui
