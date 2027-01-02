#include "assembly/AssemblyExchange.h"

#include "assembly/AssemblyFile.h"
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
#include <optional>
#include <set>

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

// What each use in a group is called: as in the file, but no name twice; by what it is a use of where the
// file has none, or only the number every use must have.
QStringList namesOf(const kernel::StepGroup& group, const std::vector<QString>& parts, const std::vector<QString>& groups) {
    static const QRegularExpression number(QStringLiteral("^(NAUO|=>\\[|#)?[0-9:\\]]*$"));
    std::vector<QString> wanted;
    std::map<QString, int> count;
    for (const kernel::StepGroup::Use& use : group.uses) {
        const QString given = QString::fromStdString(use.name).simplified();
        wanted.push_back(number.match(given).hasMatch() ? QString() : given);
        ++count[wanted.back()];
    }
    QStringList names;
    std::set<QString> used;
    for (const auto& [name, n] : count) {
        if (n == 1) {
            used.insert(name);
        }
    }
    std::map<QString, int> last;
    for (size_t i = 0; i < wanted.size(); ++i) {
        if (!wanted[i].isEmpty() && count[wanted[i]] == 1) {
            names << wanted[i];
            continue;
        }
        const kernel::StepGroup::Use& use = group.uses[i];
        const QString base = !wanted[i].isEmpty() ? wanted[i] : use.group ? groups[use.index] : parts[use.index];
        QString name;
        do {
            name = QStringLiteral("%1<%2>").arg(base).arg(++last[base]);
        } while (!used.insert(name).second);
        names << name;
    }
    return names;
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
    const auto failed = [&out] {
        for (const QString& written : out.files) {
            QFile::remove(written); // nothing half done is left behind
        }
        out.files.clear();
        return out;
    };
    const auto freePath = [&](const QString& name, const QString& ending) {
        QString path = QDir(folder).filePath(name + ending);
        for (int n = 2; QFileInfo::exists(path) || path == QDir(folder).filePath(stem + QStringLiteral(".blasm")); ++n) {
            path = QDir(folder).filePath(QStringLiteral("%1 (%2)%3").arg(name).arg(n).arg(ending));
        }
        return QFileInfo(path).absoluteFilePath();
    };
    struct File {
        QString path;
        QUuid id;
    };
    std::vector<File> parts, groups;
    std::vector<QString> partNames, groupNames;
    for (size_t i = 0; i < step.parts.size(); ++i) {
        const kernel::StepPart& part = step.parts[i];
        doc::PartModel model;
        model.units = units;
        const QString name = fileNameFor(QString::fromStdString(part.name), QStringLiteral("%1-%2").arg(stem).arg(i + 1));
        doc::addImport(model, part.shape, name, sourceFile, part.colors);
        doc::rebuild(model);
        const QString path = freePath(name, QStringLiteral(".blpart"));
        if (!doc::savePart(model, path, &out.error)) {
            return failed();
        }
        out.files << path;
        parts.push_back({path, model.fileId});
        partNames.push_back(QFileInfo(path).completeBaseName());
    }
    const auto fill = [&](AssemblyModel& model, const kernel::StepGroup& group) {
        const QStringList names = namesOf(group, partNames, groupNames);
        for (size_t i = 0; i < group.uses.size(); ++i) {
            const kernel::StepGroup::Use& use = group.uses[i];
            const File& file = use.group ? groups[use.index] : parts[use.index];
            Component c;
            c.file = file.path;
            c.fileId = file.id;
            c.name = names[static_cast<qsizetype>(i)];
            c.placement = Placement::of(use.at);
            c.fixed = true; // the file has no mates to hold it
            model.components.push_back(std::move(c));
        }
    };
    for (size_t i = 0; i + 1 < step.groups.size(); ++i) {
        AssemblyModel model;
        model.units = units;
        fill(model, step.groups[i]);
        const QString name = fileNameFor(QString::fromStdString(step.groups[i].name), QStringLiteral("%1-assembly-%2").arg(stem).arg(i + 1));
        const QString path = freePath(name, QStringLiteral(".blasm"));
        if (!saveAssembly(model, path, &out.error)) {
            return failed();
        }
        out.files << path;
        groups.push_back({path, model.fileId});
        groupNames.push_back(QFileInfo(path).completeBaseName());
    }
    fill(out.model, step.groups.back());
    out.ok = true;
    return out;
}

namespace {

struct Exported {
    const PreparePart& prepare;
    std::map<const doc::PartModel*, kernel::StepGroup::Use> parts;
    std::map<const AssemblyModel*, std::optional<size_t>> groups; // nothing: there is nothing in it to see
};

kernel::StepGroup addExport(const AssemblyModel& model, const gp_Trsf& at, bool detached, bool exploded, Exported& known, AssemblyExport& out) {
    kernel::StepGroup group;
    for (const Component& c : model.components) {
        if (!c.part || c.suppressed || c.hidden) {
            continue;
        }
        const gp_Trsf local = exploded ? c.shown() : c.placement.trsf(), here = at * local;
        if (c.assembly) {
            const AssemblyModel& own = exploded && c.apart ? *c.apart->assembly : *c.assembly;
            kernel::StepGroup inside = addExport(own, here, detached, exploded && c.apart, known, out);
            const auto [it, fresh] = known.groups.try_emplace(&own);
            if (fresh && !inside.uses.empty()) {
                inside.name = QFileInfo(c.file).completeBaseName().toStdString();
                it->second = out.groups.size();
                out.groups.push_back(std::move(inside));
            }
            if (it->second) {
                group.uses.push_back({true, *it->second, c.name.toStdString(), local});
            }
            continue;
        }
        const auto [it, fresh] = known.parts.try_emplace(c.part.get());
        if (fresh) {
            const auto name = QFileInfo(c.file).completeBaseName().toStdString();
            if (auto inside = known.prepare ? known.prepare(*c.part, out.parts) : std::nullopt) {
                inside->name = name;
                it->second = {true, out.groups.size(), {}, {}};
                out.groups.push_back(std::move(*inside));
            } else {
                kernel::ExportPart part;
                part.name = name;
                for (const doc::Body& b : c.part->bodies) {
                    if (b.visible && !b.shape.IsNull()) {
                        part.bodies.push_back(doc::exportBodyOf(b, *c.part, detached));
                    }
                }
                it->second = {false, out.parts.size(), {}, {}};
                out.parts.push_back(std::move(part));
            }
        }
        const auto& use = it->second;
        group.uses.push_back({use.group, use.index, c.name.toStdString(), local});
        if (use.group) {
            for (const auto& child : out.groups[use.index].uses) {
                out.instances.push_back({child.index, c.name.toStdString() + " " + child.name, here * child.at});
            }
        } else {
            out.instances.push_back({use.index, c.name.toStdString(), here});
        }
    }
    return group;
}

} // namespace

AssemblyExport exportOf(const AssemblyModel& model, bool detached, bool exploded, const PreparePart& prepare) {
    AssemblyExport out;
    Exported known{prepare, {}, {}};
    kernel::StepGroup whole = addExport(model, gp_Trsf(), detached, exploded, known, out);
    out.groups.push_back(std::move(whole));
    return out;
}

namespace {

void count(const AssemblyModel& model, bool hidden, bool suppressed, PartCount& out) {
    for (const Component& c : model.components) {
        const bool gone = suppressed || c.suppressed, away = hidden || c.hidden;
        if (c.assembly) {
            count(*c.assembly, away, gone, out);
        } else {
            ++(gone ? out.suppressed : away ? out.hidden : out.shown);
        }
    }
}

} // namespace

PartCount countParts(const AssemblyModel& model) {
    PartCount out;
    count(model, false, false, out);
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
