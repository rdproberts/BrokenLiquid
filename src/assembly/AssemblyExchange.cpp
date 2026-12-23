#include "assembly/AssemblyExchange.h"

#include "doc/PartExchange.h"
#include "doc/Thumbnail.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QRegularExpression>
#include <QSet>

#include <map>

namespace bl::assembly {
namespace {

// A name that can be a file's: without the characters Windows does not allow, never empty.
QString fileNameFor(const QString& name, const QString& otherwise) {
    QString s = name;
    s.replace(QRegularExpression(QStringLiteral("[<>:\"/\\\\|?*\\x00-\\x1f]")), QStringLiteral("_"));
    s = s.simplified().left(100);
    while (s.endsWith(QLatin1Char('.')) || s.endsWith(QLatin1Char(' '))) {
        s.chop(1);
    }
    static const QRegularExpression reserved(QStringLiteral("^(con|prn|aux|nul|com[0-9]|lpt[0-9])(\\..*)?$"),
                                             QRegularExpression::CaseInsensitiveOption);
    if (s.isEmpty() || s.startsWith(QLatin1String("Open CASCADE STEP translator"))) {
        return otherwise;
    }
    return reserved.match(s).hasMatch() ? s + QLatin1Char('_') : s;
}

} // namespace

QString importFolderFor(const QString& sourceFile) {
    const QFileInfo file(sourceFile);
    const QString stem = file.completeBaseName();
    QString folder = file.absoluteDir().filePath(stem);
    for (int n = 2; QFileInfo::exists(folder); ++n) {
        folder = file.absoluteDir().filePath(QStringLiteral("%1 (%2)").arg(stem).arg(n));
    }
    return folder;
}

ImportedAssembly importStepAssembly(const kernel::StepAssembly& step, const QString& sourceFile, const QString& folder,
                                    const Units& units) {
    ImportedAssembly out;
    out.model.units = units;
    const QString stem = QFileInfo(sourceFile).completeBaseName();
    if (step.instances.empty()) {
        out.error = QObject::tr("The file has no parts.");
        return out;
    }
    if (!QDir().mkpath(folder)) {
        out.error = QObject::tr("The folder %1 could not be created.").arg(QDir::toNativeSeparators(folder));
        return out;
    }
    std::vector<QUuid> ids;
    for (size_t i = 0; i < step.parts.size(); ++i) {
        const kernel::StepPart& part = step.parts[i];
        doc::PartModel model;
        model.units = units;
        const QString name = fileNameFor(QString::fromStdString(part.name), QStringLiteral("%1-%2").arg(stem).arg(i + 1));
        doc::addImport(model, part.shape, name, sourceFile, part.colors);
        doc::rebuild(model);
        QString path = QDir(folder).filePath(name + QStringLiteral(".blpart"));
        for (int n = 2; QFileInfo::exists(path); ++n) {
            path = QDir(folder).filePath(QStringLiteral("%1 (%2).blpart").arg(name).arg(n));
        }
        if (!doc::savePart(model, path, &out.error)) {
            for (const QString& written : out.files) {
                QFile::remove(written); // nothing half done is left behind
            }
            out.files.clear();
            return out;
        }
        out.files << QFileInfo(path).absoluteFilePath();
        ids.push_back(model.fileId);
    }
    for (const kernel::StepInstance& i : step.instances) {
        Component c;
        c.file = out.files[static_cast<qsizetype>(i.part)];
        c.fileId = ids[i.part];
        c.name = componentName(out.model, c.file);
        c.placement = Placement::of(i.at);
        c.fixed = true; // the file has no mates to hold it
        out.model.components.push_back(std::move(c));
    }
    out.ok = true;
    return out;
}

namespace {

void addExport(const AssemblyModel& model, const gp_Trsf& at, bool detached, std::map<const doc::PartModel*, size_t>& parts, AssemblyExport& out) {
    for (const Component& c : model.components) {
        if (!c.part || c.suppressed || c.hidden) {
            continue;
        }
        const gp_Trsf here = at * c.placement.trsf();
        if (c.assembly) {
            addExport(*c.assembly, here, detached, parts, out);
            continue;
        }
        const auto [known, fresh] = parts.try_emplace(c.part.get(), out.parts.size());
        if (fresh) {
            kernel::ExportPart part;
            part.name = QFileInfo(c.file).completeBaseName().toStdString();
            for (const doc::Body& b : c.part->bodies) {
                if (b.visible && !b.shape.IsNull()) {
                    part.bodies.push_back(doc::exportBodyOf(b, *c.part, detached));
                }
            }
            out.parts.push_back(std::move(part));
        }
        kernel::StepInstance i;
        i.part = known->second;
        i.name = c.name.toStdString();
        i.at = here;
        out.instances.push_back(std::move(i));
    }
}

} // namespace

AssemblyExport exportOf(const AssemblyModel& model, bool detached) {
    AssemblyExport out;
    std::map<const doc::PartModel*, size_t> parts;
    addExport(model, gp_Trsf(), detached, parts, out);
    return out;
}

QByteArray thumbnailOf(const AssemblyModel& model) {
    const AssemblyExport whole = exportOf(model, false);
    std::vector<kernel::ThumbnailItem> items;
    for (const kernel::StepInstance& instance : whole.instances) {
        for (const kernel::ExportBody& body : whole.parts[instance.part].bodies) {
            items.push_back({body.shape, body.color, body.faces, instance.at});
        }
    }
    return doc::thumbnailOf(items);
}

} // namespace bl::assembly
