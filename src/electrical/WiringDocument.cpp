#include "electrical/WiringDocument.h"

#include "assembly/AssemblyRebuild.h"
#include "bl/Version.h"
#include "doc/Archive.h"
#include "doc/Thumbnail.h"
#include "electrical/Json.h"
#include "electrical/WiringDiagram.h"

#include <QDir>
#include <QFile>
#include <QPainter>

namespace bl::electrical {

WiringDocument::WiringDocument(QString title, Project project, const QString& file)
    : DocumentBase(kElectricalType, std::move(title)), m_project(std::move(project)),
      m_connections(signalsOf(m_project)) {
    setFilePath(file);
    resolveAssembly();
    resolveBoards();
}

bool WiringDocument::find(FileLink& link, const QString& extensions) const {
    const auto matches = [&](const QString& file) {
        return extensions.split(QLatin1Char(' ')).contains(QFileInfo(file).suffix(), Qt::CaseInsensitive) && assembly::partFileId(file) == link.id;
    };
    if (matches(link.path)) return true;
    if (filePath().isEmpty()) return false;
    QString note;
    const auto files = assembly::partFilesIn(QFileInfo(filePath()).absolutePath());
    const auto moved = assembly::movedFile(files, link.id, link.path, note);
    if (!matches(moved)) return false;
    link.path = moved;
    return true;
}

void WiringDocument::resolveAssembly() {
    m_problem.clear();
    auto& link = m_project.assembly;
    if (!link.id.isNull() && !find(link, QStringLiteral("blasm")))
        m_problem = tr("Cannot find the linked assembly %1. Locate it with Link Assembly.").arg(link.path);
}

void WiringDocument::resolveBoards() {
    for (Device& device : m_project.devices) {
        if (device.board.id.isNull()) continue;
        const QString before = device.board.path;
        if (!find(device.board, QStringLiteral("blpcb blpart")))
            m_boards[device.board.path] = {{}, {}, tr("Cannot find the board %1. The pins it had last are shown.").arg(before)};
        else if (const auto known = m_boards.constFind(device.board.path); known != m_boards.cend() && !known->modified.isValid())
            m_boards.remove(device.board.path);
    }
    lookAtBoards();
}

void WiringDocument::lookAtBoards() {
    for (const Device& device : std::as_const(m_project.devices)) {
        if (device.board.id.isNull()) continue;
        const QString& file = device.board.path;
        const QDateTime modified = QFileInfo(file).lastModified();
        const auto known = m_boards.constFind(file);
        if (known != m_boards.cend() && known->modified == modified) continue;
        ReadBoard now{modified, {}, {}};
        try {
            if (assembly::partFileId(file) != device.board.id)
                throw std::runtime_error(tr("Cannot find the board %1. The pins it had last are shown.").arg(file).toStdString());
            now.pins = readBoardPins(file);
        } catch (const std::exception& e) {
            now.problem = QString::fromUtf8(e.what());
        }
        m_boards.insert(file, std::move(now));
    }
    compareBoards();
}

void WiringDocument::compareBoards() {
    QList<BoardChange> changes;
    QHash<QUuid, QString> problems;
    for (const Device& device : std::as_const(m_project.devices)) {
        const auto board = device.board.id.isNull() ? m_boards.cend() : m_boards.constFind(device.board.path);
        if (board == m_boards.cend()) continue;
        if (!board->problem.isEmpty()) problems.insert(device.id, board->problem);
        else changes << electrical::boardChanges(m_project, device.id, board->pins);
    }
    if (changes == m_boardChanges && problems == m_boardProblems) return;
    m_boardChanges = std::move(changes);
    m_boardProblems = std::move(problems);
    emit boardsChanged();
}

bool WiringDocument::updateBoards(const QSet<QUuid>& devices) {
    lookAtBoards();
    return transact(tr("Update from Board"), [&](Project& p) {
        const Project before = p;
        QSet<QUuid> different;
        for (const BoardChange& c : std::as_const(m_boardChanges))
            if ((devices.isEmpty() || devices.contains(c.device)) && (c.kind != BoardChange::Kind::Gone || c.wires.isEmpty())) // those stay
                different.insert(c.device);
        for (const Device& device : before.devices)
            if (different.contains(device.id)) p = updateBoard(std::move(p), device.id, m_boards.value(device.board.path).pins);
        return !different.isEmpty();
    });
}

void WiringDocument::show(Project next) {
    const bool changed = next.assembly.id != m_project.assembly.id || next.assembly.path != m_project.assembly.path;
    next.id = fileId(); // undo keeps the identity chosen in Save As
    m_project = std::move(next);
    m_connections = signalsOf(m_project);
    if (changed) resolveAssembly();
    lookAtBoards();
    modelReplaced();
    emit historyChanged();
}

bool WiringDocument::transact(const QString& label, const std::function<bool(Project&)>& change) {
    Project next = m_project;
    if (!change(next)) return false;
    next.id = fileId();
    checkProject(next);
    if (next.diagram) next.diagram = arrangeDiagram(next);
    m_history.push(label.toStdString(), m_project, next);
    show(std::move(next));
    return true;
}

void WiringDocument::keepDiagram() {
    if (!m_project.diagram) m_project.diagram = arrangeDiagram(m_project);
}

namespace {
// A step from before the diagram was first looked at has no places. It gets those of now.
Project placed(Project step, const Project& now) {
    if (!step.diagram && now.diagram) {
        step.diagram = now.diagram;
        step.diagram = arrangeDiagram(step);
    }
    return step;
}
} // namespace

void WiringDocument::undo() {
    if (canUndo()) show(placed(m_history.undo(), m_project));
}

void WiringDocument::redo() {
    if (canRedo()) show(placed(m_history.redo(), m_project));
}

void WiringDocument::joinUndo(size_t mark, const QString& label) {
    m_history.join(mark, label.toStdString());
    emit historyChanged();
}

void WiringDocument::regenerate() {
    resolveAssembly();
    resolveBoards();
    modelReplaced();
}

void WiringDocument::markSaved() {
    m_history.setClean();
    emit historyChanged();
}

void WiringDocument::markRecovered() {
    m_history.setDirty();
    emit historyChanged();
}

bool WiringDocument::isPristine() const {
    return !canUndo() && !canRedo() && filePath().isEmpty() && !isModified() && m_project.assembly.id.isNull()
           && m_project.devices.empty() && m_project.wires.empty() && m_project.cables.empty()
           && m_project.splices.empty() && m_project.harnesses.empty() && m_project.reports.empty();
}

namespace {
using nlohmann::json;

// Show a few of the connections, with a dot where an end is connected.
QByteArray thumbnail(const Project& project) {
    QImage image(256, 256, QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(QPen(QColor(31, 58, 90), 5));
    painter.setBrush(QColor(34, 195, 230));
    const int rows = std::min<int>(6, project.wires.size());
    for (int i = 0; i < rows; ++i) {
        const auto& wire = project.wires[i];
        const int y = 116 + (2 * i + 1 - rows) * 18;
        painter.drawPolyline(QPolygon{{34, y}, {128, y}, {128, y + 24}, {222, y + 24}});
        if (!wire.from.isNull()) painter.drawEllipse(QPoint(34, y), 9, 9);
        if (!wire.to.isNull()) painter.drawEllipse(QPoint(222, y + 24), 9, 9);
    }
    if (!rows) {
        painter.drawRoundedRect(54, 68, 148, 120, 12, 12);
        for (int x : {91, 128, 165}) painter.drawEllipse(QPoint(x, 128), 10, 10);
    }
    painter.end();
    return doc::thumbnailOf(image);
}

bool writeProject(const doc::DocumentBase& d, const QString& path, QString* error, bool recovery) {
    Project project = static_cast<const WiringDocument&>(d).project();
    const auto base = recovery ? d.filePath() : path;
    if (!base.isEmpty()) {
        const QDir folder = QFileInfo(base).absoluteDir();
        if (!project.assembly.id.isNull()) project.assembly.path = folder.relativeFilePath(project.assembly.path);
        for (Device& device : project.devices)
            if (!device.board.id.isNull()) device.board.path = folder.relativeFilePath(device.board.path);
    }
    json manifest{{"format", "BrokenLiquid"}, {"type", "electrical"}, {"schema", 1}, {"app", kVersion}};
    if (d.plainText()) {
        manifest["model"] = toJson(project);
        return doc::writeFileSafely(path, QByteArray::fromStdString(manifest.dump(1) + "\n"), error);
    }
    manifest["build"] = kBuildId;
    manifest["saved"] = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toStdString();
    doc::ArchiveEntries entries{{QStringLiteral("manifest.json"), QByteArray::fromStdString(manifest.dump(2))},
                                {QStringLiteral("model.json"), QByteArray::fromStdString(toJson(project).dump())}};
    if (!recovery) entries.emplace_back(QLatin1String(doc::kThumbnailEntry), thumbnail(project));
    return doc::writeArchive(path, entries, error);
}

doc::DocumentKind::Owned readProject(const doc::DocumentSource& src, assembly::PartCache&, QString* error) {
    const auto name = QFileInfo(src.file).fileName();
    try {
        QFile file(src.file);
        const bool plain = file.open(QIODevice::ReadOnly) && file.peek(64).trimmed().startsWith('{');
        json manifest, model;
        if (plain) {
            manifest = json::parse(file.readAll().toStdString());
            model = std::move(manifest.at("model"));
        } else {
            file.close();
            QString damage;
            const auto entries = doc::readArchive(src.file, &damage);
            if (!entries || !entries->contains(QStringLiteral("manifest.json")) ||
                !entries->contains(QStringLiteral("model.json"))) {
                *error = damage.isEmpty() ? QObject::tr("%1 is missing its wiring project data.").arg(name) : damage;
                return {};
            }
            manifest = json::parse(entries->at(QStringLiteral("manifest.json")).toStdString());
            model = json::parse(entries->at(QStringLiteral("model.json")).toStdString());
        }
        if (manifest.at("format") != "BrokenLiquid" || manifest.at("type") != "electrical") {
            *error = QObject::tr("%1 is not a BrokenLiquid wiring project.").arg(name);
            return {};
        }
        if (manifest.at("schema") != 1) {
            *error = QObject::tr("Unknown wiring project version in %1. Check for an update.").arg(name);
            return {};
        }
        auto project = projectFrom(model);
        if (!src.originalPath.isEmpty()) {
            const QDir folder = QFileInfo(src.originalPath).absoluteDir();
            const auto absolute = [&](FileLink& link) {
                if (!link.id.isNull()) link.path = QDir::cleanPath(folder.absoluteFilePath(link.path));
            };
            absolute(project.assembly);
            for (Device& device : project.devices) absolute(device.board);
        }
        auto d = std::make_unique<WiringDocument>(src.title, std::move(project), src.originalPath);
        d->setPlainText(plain);
        return d;
    } catch (const std::exception& e) {
        *error = QObject::tr("%1 could not be read: %2").arg(name, doc::readProblem(e));
        return {};
    }
}
} // namespace

doc::DocumentKind wiringKind() {
    return {kElectricalType, QObject::tr("Wiring Project"), QStringLiteral("blelec"),
            QStringLiteral("new-electrical"), QObject::tr("BrokenLiquid wiring projects"),
            [](const QString& title, const Units& units, assembly::PartCache&) {
                Project p;
                p.units = units;
                return std::make_unique<WiringDocument>(title, std::move(p));
            },
            readProject,
            [](doc::DocumentBase& d, const QString& path, QString* error) { return writeProject(d, path, error, false); },
            [](const doc::DocumentBase& d, const QString& path, QString* error) { return writeProject(d, path, error, true); },
            [](doc::DocumentBase& d, const doc::DocumentBase& fresh, const QString& label) {
                static_cast<WiringDocument&>(d).transact(label, [&](Project& p) {
                    p = static_cast<const WiringDocument&>(fresh).project();
                    return true;
                });
                d.setPlainText(fresh.plainText());
            },
            {}, true, true};
}

} // namespace bl::electrical
