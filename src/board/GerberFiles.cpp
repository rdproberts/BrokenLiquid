#include "board/GerberView.h"

#include "doc/Archive.h"
#include "fabrication/read/Drill.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRegularExpression>

#include <algorithm>

namespace bl::board {
namespace {
using fabrication::read::Plot;
constexpr qint64 limit = 256 * 1024 * 1024;

[[noreturn]] void refuse(const QString& text) { throw std::runtime_error(text.toStdString()); }

const QMap<QString, QString> endings{
    {"gtl", "Copper,Top"}, {"gbl", "Copper,Bot"}, {"gto", "Legend,Top"}, {"gbo", "Legend,Bot"},
    {"gts", "Soldermask,Top"}, {"gbs", "Soldermask,Bot"}, {"gtp", "Paste,Top"}, {"gbp", "Paste,Bot"},
    {"gko", "Profile"}, {"gm1", "Profile"}, {"gml", "Profile"}, {"gpi", "Profile"}, {"gdo", "Drill"},
    {"drl", "Drill"}, {"xln", "Drill"}, {"exc", "Drill"}, {"rou", "Drill"}, {"ncd", "Drill"}
};

// A drill or Gerber file by its text. Plain text files with other things lie next to them in most folders.
bool plotText(const QByteArray& head) {
    if (head.contains("%FS") || head.contains("%TF.") || head.contains("M48")) return true;
    static const QRegularExpression line("^(?:T[0-9]+(?:C[0-9.]+)?|X[-+]?[0-9.]+(?:Y[-+]?[0-9.]+)?|Y[-+]?[0-9.]+)\\s*$",
                                         QRegularExpression::MultilineOption);
    return line.match(QString::fromLatin1(head)).hasMatch();
}

QString guess(QString name) {
    const auto file = QFileInfo(name.toLower());
    auto stem = file.completeBaseName();
    stem.replace(QRegularExpression("[^a-z0-9]+"), "-");
    const auto ext = file.suffix();
    if (stem.contains("npth") || stem.contains("non-plated") || stem.contains("unplated")) return "NonPlated";
    if (stem.contains("pth") || stem.contains("plated")) return "Plated";
    if (endings.contains(ext)) return endings[ext];
    if (stem.contains("drill") || stem.contains("holes")) return "Drill";
    if (stem.contains("edge-cuts") || stem.contains("outline") || stem.contains("profile")) return "Profile";
    // Inner layers are counted from one below the top, "layer 2" from the top itself.
    static const QRegularExpression inner("(?:^|-)(in|inner|layer|l)-?([0-9]+)(?:-|$)");
    const auto match = inner.match(stem);
    if (match.hasMatch())
        return "Copper,L" + QString::number(match.captured(2).toInt() + (match.captured(1).startsWith("in") ? 1 : 0));
    if (ext.startsWith('g') && ext.mid(1).toInt() > 0) return "Copper,L" + QString::number(ext.mid(1).toInt() + 1);
    if (ext.startsWith("gp") && ext.mid(2).toInt() > 0) return "Copper,Plane" + ext.mid(2);
    static const QRegularExpression back("(?:^|-)(?:bot|bottom|back|b)(?:-|$)");
    static const QRegularExpression front("(?:^|-)(?:top|front|f)(?:-|$)");
    const auto side = back.match(stem).hasMatch() ? ",Bot" : front.match(stem).hasMatch() ? ",Top" : "";
    if (stem.contains("mask") || stem.contains("resist")) return QString("Soldermask") + side;
    if (stem.contains("silk") || stem.contains("legend") || stem.contains("overlay")) return QString("Legend") + side;
    if (stem.contains("paste") || stem.contains("stencil")) return QString("Paste") + side;
    if (stem.contains("copper") || stem.endsWith("-cu") || *side) return QString("Copper") + side;
    return "Other";
}

QString attribute(const Plot& plot) {
    auto found = plot.file.find(".FileFunction");
    if (found == plot.file.end()) return {};
    QStringList parts;
    for (const auto& part : found->second) parts << QString::fromStdString(part);
    return parts.join(',');
}

using Files = QMap<QString, QByteArray>;
using Jobs = QMap<QString, QString>;

void jobs(const Files& files, Jobs& functions, QStringList& issues) {
    for (auto it = files.begin(); it != files.end(); ++it) {
        if (!it.key().endsWith(".gbrjob", Qt::CaseInsensitive)) continue;
        auto entries = QJsonDocument::fromJson(*it).object()["FilesAttributes"].toArray();
        if (entries.isEmpty()) issues << QObject::tr("%1 has no readable layer list.").arg(it.key());
        for (const auto& value : entries) {
            const auto obj = value.toObject();
            auto name = obj["Path"].toString();
            if (name.isEmpty()) continue;
            // Only label files already opened. Never follow a job path outside its input set.
            name = QDir::cleanPath(QFileInfo(it.key()).dir().filePath(name));
            functions[name] = obj["FileFunction"].toString();
        }
    }
}

void collect(const QString& path, Files& files, QStringList& issues, qint64& remaining, bool explicitFile, bool tables = false) {
    const QFileInfo info(path);
    if (info.isDir()) {
        for (const auto& entry : QDir(path).entryInfoList(QDir::Files | QDir::NoSymLinks, QDir::Name)) {
            if (entry.suffix().toLower() != "zip") collect(entry.absoluteFilePath(), files, issues, remaining, false, tables);
        }
        return;
    }
    if (info.suffix().toLower() == "zip") {
        QString why;
        const auto archive = doc::readArchive(path, &why, remaining);
        if (!archive) refuse(why.isEmpty() ? QObject::tr("Cannot read %1 as a ZIP file.").arg(path) : why);
        for (const auto& [key, bytes] : *archive) {
            remaining -= bytes.size();
            files.insert(info.absoluteFilePath() + "/" + key, bytes);
        }
        return;
    }
    const auto key = info.absoluteFilePath();
    if (files.contains(key)) return;
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly)) {
        issues << QObject::tr("%1 could not be opened. %2").arg(path, f.errorString());
        return;
    }
    if (!explicitFile && !gerberPath(key) && !(tables && isTable(key))) {
        if (!plotText(f.peek(2048))) return;
    }
    if (info.size() > remaining || files.size() >= 4096)
        refuse(QObject::tr("Too many or too large files. Choose fewer layers."));
    const auto data = f.read(remaining + 1);
    remaining -= data.size();
    if (remaining < 0) refuse(QObject::tr("Choose fewer layers."));
    files[key] = data;
}

bool drillFile(const QString& name, const QByteArray& data) {
    const auto head = data.left(2048);
    if (head.contains("%FS") || head.contains("%ADD")) return false;
    if (head.contains("M48") || head.contains("METRIC") || head.contains("INCH")) return true;
    const auto role = guess(name);
    return role == "Drill" || role.endsWith("Plated") || name.endsWith(".txt", Qt::CaseInsensitive);
}

// Whether it is worth opening, and not a text about the board or something else that lies there.
bool isArtwork(const QString& name, const QByteArray& data, bool named) {
    const auto head = data.left(2048);
    if (!named && !gerberPath(name) && !head.contains("%FS") && !head.contains("M48")) return false;
    if (head.contains('\0') || name.endsWith(".zip", Qt::CaseInsensitive)) return false;
    return !name.endsWith(".txt", Qt::CaseInsensitive) || plotText(head);
}

} // namespace

bool isTable(const QString& name) { return name.endsWith(".csv", Qt::CaseInsensitive) || name.endsWith(".tsv", Qt::CaseInsensitive); }
bool looksDrilled(const QString& name) {
    const auto role = guess(name);
    return role == "Drill" || role.endsWith("Plated");
}

std::vector<BoardFile> boardFilesIn(const QStringList& paths) {
    Files files;
    QStringList issues;
    qint64 remaining = limit;
    for (const auto& path : paths) {
        if (!QFileInfo::exists(path)) refuse(QObject::tr("There is no file or folder %1.").arg(path));
        collect(path, files, issues, remaining, true, true);
    }
    Jobs functions;
    jobs(files, functions, issues);
    std::vector<BoardFile> out;
    for (auto it = files.begin(); it != files.end(); ++it) {
        const auto name = QFileInfo(it.key()).fileName();
        if (name.endsWith(".gbrjob", Qt::CaseInsensitive)) continue;
        if (isTable(name) || isArtwork(name, *it, functions.contains(it.key()))) out.push_back({name, *it, functions.value(it.key())});
    }
    if (out.empty()) refuse(issues.isEmpty() ? QObject::tr("There are no files for a factory in %1.").arg(paths.join(", ")) : issues.front());
    return out;
}

Artwork readArtwork(const BoardFile& from) {
    Artwork file;
    file.name = from.name;
    file.drill = drillFile(from.name, from.bytes);
    const std::string_view data(from.bytes.constData(), size_t(from.bytes.size()));
    file.plot = file.drill ? fabrication::read::drill(data) : fabrication::read::gerber(data);
    file.role = gerberRole(from.name, file.plot, from.job);
    file.identifiedBy = !attribute(file.plot).isEmpty() ? QObject::tr("File attribute") :
                        !from.job.isEmpty() ? QObject::tr("Job file") : QObject::tr("File name");
    file.image = file.plot.polygons();
    return file;
}

QString gerberPatterns() {
    QStringList patterns{"*.gbr", "*.ger", "*.grb", "*.gbrjob", "*.pho", "*.art", "*.g[0-9]*", "*.gp[0-9]*", "*.zip", "*.txt"};
    for (auto it = endings.begin(); it != endings.end(); ++it) patterns << "*." + it.key();
    return patterns.join(' ');
}

bool gerberPath(const QString& path) {
    static const auto patterns = gerberPatterns().split(' ');
    return QFileInfo(path).isDir() || QDir::match(patterns, QFileInfo(path).fileName());
}

bool gerberFile(const QString& path) {
    const QFileInfo info(path);
    if (info.isDir()) {
        const auto entries = QDir(path).entryInfoList(QDir::Files | QDir::NoSymLinks);
        return std::ranges::any_of(entries, [](const QFileInfo& entry) {
            return entry.suffix().toLower() != "zip" && gerberFile(entry.absoluteFilePath());
        });
    }
    if (!gerberPath(path)) return false;
    if (info.suffix().toLower() != "txt") return true;
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && plotText(file.read(2048));
}

QString gerberRole(const QString& name, const Plot& plot, const QString& job) {
    const auto role = attribute(plot);
    if (!role.isEmpty()) return role;
    return job.isEmpty() ? guess(name) : job;
}

std::shared_ptr<GerberView> openGerber(const QStringList& paths) {
    auto view = std::make_shared<GerberView>();
    auto& issues = view->warnings;
    Files files;
    qint64 remaining = limit;
    for (const auto& path : paths) {
        if (path.trimmed().isEmpty()) refuse(QObject::tr("Choose a file or folder."));
        if (path.endsWith(".gbrjob", Qt::CaseInsensitive)) collect(QFileInfo(path).absolutePath(), files, issues, remaining, false);
        else collect(path, files, issues, remaining, true);
    }
    Jobs functions;
    jobs(files, functions, issues);
    for (auto it = files.begin(); it != files.end(); ++it) {
        const auto key = it.key();
        const auto name = QFileInfo(key).fileName();
        if (name.endsWith(".gbrjob", Qt::CaseInsensitive)) continue;
        if (!isArtwork(name, *it, functions.contains(key))) continue;
        try {
            Artwork file = readArtwork({name, *it, functions.value(key)});
            if (file.role == "Other") issues << QObject::tr("%1 has no known layer. Choose its function.").arg(name);
            for (const auto& word : file.plot.unknown)
                issues << QObject::tr("%1 has an unknown command %2").arg(name, QString::fromStdString(word).left(140));
            for (const auto& word : file.plot.legacy)
                issues << QObject::tr("%1 uses the older command %2").arg(name, QString::fromStdString(word).left(140));
            if (file.image.empty()) issues << QObject::tr("%1 has no filled area.").arg(name);
            if (!file.plot.shapes.empty()) view->files.push_back(std::move(file));
        } catch (const std::exception& e) {
            issues << QObject::tr("%1 could not be read. %2").arg(name, QString::fromUtf8(e.what()));
        }
    }
    if (view->files.empty())
        refuse(QObject::tr("No Gerber layers or drill hits found. %1").arg(issues.value(0)));
    view->sources = paths;
    for (auto it = files.begin(); it != files.end(); ++it)
        if (QFileInfo(it.key()).isFile()) view->sources << it.key();
    view->build();
    return view;
}

} // namespace bl::board
