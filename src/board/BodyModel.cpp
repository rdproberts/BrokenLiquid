#include "board/BodyModel.h"

#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"

#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QTemporaryDir>

#include <stdexcept>

namespace bl::board {
namespace {

[[noreturn]] void refuse(const QString& why) { throw std::runtime_error(why.toStdString()); }

kernel::Rgb rgb(const QColor& c) { return {c.redF(), c.greenF(), c.blueF()}; }

std::vector<ModelPiece> bodiesOf(const QString& path, std::vector<doc::BuiltConnection>* connections) {
    doc::LoadedPart loaded = doc::loadPart(path);
    if (!loaded.ok) {
        refuse(loaded.error);
    }
    doc::rebuild(loaded.model);
    if (connections) *connections = loaded.model.connections;
    std::vector<ModelPiece> pieces;
    for (const doc::Body& body : loaded.model.bodies) {
        if (body.shape.IsNull() || !body.visible) {
            continue;
        }
        ModelPiece& piece = pieces.emplace_back();
        piece.shape = body.shape;
        if (const std::optional<QColor> color = body.color ? body.color : loaded.model.color) {
            piece.colors.all = rgb(*color);
        }
        for (const auto& [face, color] : doc::coloredFaces(body)) {
            piece.colors.faces.emplace_back(face, rgb(color));
        }
    }
    return pieces;
}

} // namespace

std::vector<ModelPiece> modelPieces(const QString& name, const QByteArray& content,
                                    std::vector<doc::BuiltConnection>* connections) {
    const QString suffix = QFileInfo(name).suffix().toLower();
    QTemporaryDir folder; // what reads models reads files
    const QString path = folder.filePath(QStringLiteral("model.") + suffix); // the name itself may be anything
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(content) != content.size()) {
        refuse(QObject::tr("The model %1 could not be written to a temporary folder. %2").arg(name, file.errorString()));
    }
    file.close();
    std::vector<ModelPiece> pieces;
    if (suffix == QLatin1String(doc::kPartExtension)) {
        pieces = bodiesOf(path, connections);
    } else if (kernel::importFormatFor(path.toStdWString())) {
        const kernel::ImportResult result = kernel::importFile(path.toStdWString());
        if (!result.ok) {
            refuse(QObject::tr("The model %1 could not be read. %2").arg(name, QString::fromStdString(result.error)));
        }
        for (const kernel::ImportedRoot& root : result.roots) {
            if (!root.shape.IsNull()) {
                pieces.push_back({root.shape, root.colors});
            }
        }
    } else {
        refuse(QObject::tr("The model %1 is of a kind that cannot be read.").arg(name));
    }
    if (pieces.empty()) {
        refuse(QObject::tr("The model %1 has no shapes.").arg(name));
    }
    return pieces;
}

} // namespace bl::board
