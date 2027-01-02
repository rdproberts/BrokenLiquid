#include "board/BoardImport.h"
#include "board/StepBoard.h"
#include "board/BoardExchange.h"

#include "board/read/BoardFile.h"
#include "kernel/Import.h"
#include "kernel/ShapeInfo.h"

#include <BRepBuilderAPI_GTransform.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRep_Builder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>

#include <QCryptographicHash>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

#include <algorithm>
#include <cmath>
#include <functional>
#include <mutex>
#include <numbers>

namespace bl::board {
namespace {
using doc::BoardShape;
using planar::Point;
using planar::fromMm;
using planar::toMm;
using std::string;

[[noreturn]] void refuse(const QString& reason) {
    throw std::runtime_error(reason.toStdString());
}

constexpr qint64 kLargest = 128 * 1024 * 1024;

string digest(const QByteArray& data) {
    return QCryptographicHash::hash(data, QCryptographicHash::Sha256).toHex().toStdString();
}

// The trees ask at every refresh: a file is read once for each time it was written. Empty: it cannot be read.
string digestOf(const QFileInfo& info) {
    static std::mutex mutex;
    static std::map<QString, std::pair<qint64, string>> known;
    const std::scoped_lock lock(mutex);
    auto& [modified, sum] = known[info.absoluteFilePath()];
    const auto now = info.lastModified().toMSecsSinceEpoch();
    if (sum.empty() || modified != now) {
        QFile file(info.absoluteFilePath());
        modified = now;
        sum = file.size() <= kLargest && file.open(QIODevice::ReadOnly) ? digest(file.readAll()) : string();
    }
    return sum;
}

// The STEP file for a model named in the board, inside the folder. A name is a path below a library folder that stands
// as a variable, "${MODELS}/Resistor.shapes/R_0805.wrl": libraries keep a STEP file beside each drawn one.
QString modelFile(const QString& folder, const string& name) {
    if (folder.isEmpty()) return {};
    const QDir root(folder);
    if (!root.exists()) return {};
    static const QRegularExpression variable(QStringLiteral(R"(^\$[{(][^})]*[})]/*)"));
    const auto path = QString::fromStdString(name).replace('\\', '/').remove(variable);
    const QFileInfo named(path);
    const auto leaf = named.fileName();
    for (const QString& relative : QStringList{path, QFileInfo(named.path()).fileName() + '/' + leaf, leaf}) {
        const QFileInfo at(root.filePath(relative));
        const auto stem = at.path() + '/' + at.completeBaseName();
        for (const QString& candidate : QStringList{at.filePath(), stem + ".step", stem + ".stp", stem + ".STEP", stem + ".STP"}) {
            const auto file = QFileInfo(candidate).canonicalFilePath();
            if (file.isEmpty()) continue;
            const auto within = QDir(root.canonicalPath()).relativeFilePath(file);
            if (within.startsWith("../") || QDir::isAbsolutePath(within)) continue;
            if (kernel::importFormatFor(file.toStdWString()) == kernel::ImportFormat::Step) return file;
        }
    }
    return {};
}

TopoDS_Shape solidOf(const QString& path, const read::Model& model) {
    const auto loaded = kernel::importStep(path.toStdWString());
    BRep_Builder builder;
    TopoDS_Compound group;
    builder.MakeCompound(group);
    for (const auto& root : loaded.roots) builder.Add(group, root.shape);
    if (!loaded.ok || !TopExp_Explorer(group, TopAbs_SOLID).More()) return {};
    TopoDS_Shape shape = group;
    if (model.scale != std::array{1., 1., 1.}) {
        gp_GTrsf scale;
        for (int i = 0; i < 3; ++i) {
            if (!(model.scale[i] > 0)) refuse(QObject::tr("Check the model scale of %1.").arg(path));
            scale.SetValue(i + 1, i + 1, model.scale[i]);
        }
        shape = BRepBuilderAPI_GTransform(shape, scale, true).Shape();
    }
    // About X, then Y, then Z. A model turns clockwise in this format, unlike a footprint.
    gp_Trsf pose;
    const gp_Ax1 axes[]{gp::OX(), gp::OY(), gp::OZ()};
    for (int i = 0; i < 3; ++i) {
        gp_Trsf rotation;
        rotation.SetRotation(axes[i], -model.rotation[i] * std::numbers::pi / 180.);
        pose.PreMultiply(rotation);
    }
    const auto& t = model.offset;
    pose.SetTranslationPart(gp_Vec(toMm(t[0]), toMm(t[1]), toMm(t[2])));
    return BRepBuilderAPI_Transform(shape, pose, true).Shape();
}

struct Models {
    struct Found {
        string id; // empty: no solid in the file
        int64_t height = 0; // above the board: leads go below it
    };
    const doc::BoardOptions& options;
    std::map<string, Found> found;

    void assign(BoardShape& result, BoardShape::Placement& item, const read::Part& part) {
        for (const auto& model : part.models) {
            const auto file = modelFile(QString::fromStdString(options.modelFolder), model.name);
            if (file.isEmpty()) continue;
            string pose;
            for (auto value : model.offset) pose += ":" + std::to_string(value);
            for (auto value : model.scale) pose += ":" + QString::number(value, 'g', 17).toStdString();
            for (auto value : model.rotation) pose += ":" + QString::number(value, 'g', 17).toStdString();
            const auto key = file.toStdString() + pose;
            if (!found.contains(key)) {
                QFile input(file);
                if (!input.open(QIODevice::ReadOnly)) continue;
                QCryptographicHash hash(QCryptographicHash::Sha256);
                // Without the path: the faces keep their names when the library stands elsewhere.
                hash.addData(QByteArray::fromStdString(pose));
                if (!hash.addData(&input)) continue;
                const auto shape = solidOf(file, model);
                auto& entry = found[key];
                if (!shape.IsNull()) {
                    entry.id = hash.result().toHex().toStdString();
                    result.models.emplace(entry.id, shape);
                    const auto bounds = kernel::shapeBounds(shape);
                    entry.height = fromMm(bounds[5] > 0 ? bounds[5] : bounds[5] - bounds[2]);
                }
            }
            if (found.at(key).id.empty()) continue;
            item.body = found.at(key).id;
            item.height = found.at(key).height;
            return;
        }
    }
};

// A hole for a screw, which is no part: often it is joined to ground, with vias in its ring.
bool isFixing(const read::Part& part) {
    if (part.library.find("MountingHole") != string::npos) return true;
    std::set<string> nets;
    for (const auto& pad : part.pads) {
        if (!pad.hole) return false;
        if (!pad.net.name.empty()) nets.insert(pad.net.name);
    }
    return nets.size() <= 1;
}

// The source has Y down. Turning the board over about X reverses that change.
Point onBoard(Point p, bool turn) { return {p.x, turn ? p.y : -p.y}; }

void drill(BoardShape& out, const read::Part& part, const read::Pad& pad, const string& name, const string& owner) {
    const auto flip = out.link->options.bottomUp;
    const auto at = onBoard(part.place.at + planar::turned(pad.place.at, -part.place.angle), flip);
    const auto size = pad.hole->size;
    if (size.x == size.y) {
        out.holes.push_back({name, at, size.x, pad.type != "np_thru_hole", pad.id, name, owner});
        return;
    }
    const auto r = std::min(size.x, size.y) / 2;
    const auto half = std::abs(size.x - size.y) / 2;
    const auto angle = (flip ? -pad.place.angle : pad.place.angle) + (size.y > size.x ? 90. : 0.);
    const auto pt = [&](int64_t x, int64_t y) { return at + planar::turned({x, y}, angle); };
    const auto key = "slot." + name;
    out.cutouts.push_back({{key + ".1", pt(-half, -r), pt(half, -r), {}},
                           {key + ".2", pt(half, -r), pt(half, r), pt(half + r, 0)},
                           {key + ".3", pt(half, r), pt(-half, r), {}},
                           {key + ".4", pt(-half, r), pt(-half, -r), pt(-half - r, 0)}});
}

void includePad(BoardShape::Placement& item, const read::Part& part, const read::Pad& pad) {
    const auto local = onBoard(pad.place.at, part.bottom);
    if (!pad.number.empty()) item.pins.push_back({pad.number, pad.net.name, local, pad.pinFunction});
    const auto angle = pad.place.angle - part.place.angle;
    for (auto x : {-pad.size.x / 2, pad.size.x / 2}) {
        for (auto y : {-pad.size.y / 2, pad.size.y / 2}) {
            const auto p = local + onBoard(planar::turned(Point{x, y} + pad.offset, -angle), part.bottom);
            item.low = {std::min(p.x, item.low.x), std::min(p.y, item.low.y)};
            item.high = {std::max(p.x, item.high.x), std::max(p.y, item.high.y)};
        }
    }
}
} // namespace

Snapshot fromFile(const QString& path, const doc::BoardOptions& options, Progress progress) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) refuse(QObject::tr("Cannot read %1. %2").arg(path, file.errorString()));
    if (file.size() > kLargest) refuse(QObject::tr("The board file is larger than 128 MiB."));
    const auto bytes = file.readAll();
    if (options.defaultHeight <= 0 || options.minimumHeight < 0 ||
        std::ranges::any_of(options.heights, [](const auto& v) { return v.second <= 0; })) {
        refuse(QObject::tr("Check the part heights and the minimum height."));
    }
    auto result = std::make_shared<BoardShape>();
    const QFileInfo info(file);
    result->link = doc::BoardLink{info.absoluteFilePath().toStdString(), digest(bytes),
                                  info.lastModified().toMSecsSinceEpoch(), options};
    if (isStepBoard(path)) {
        readStepBoard(*result, progress);
        return result;
    }
    if (isIdf(path)) {
        auto& link = *result->link;
        const auto library = options.idfLibrary.empty() ? pairedLibrary(path) : QString::fromStdString(options.idfLibrary);
        QFile pair(library);
        if (!pair.open(QIODevice::ReadOnly) || pair.size() > kLargest)
            refuse(QObject::tr("Choose the matching IDF library. Cannot read %1.").arg(library));
        const auto components = pair.readAll();
        link.options.idfLibrary = QFileInfo(pair).absoluteFilePath().toStdString();
        link.libraryChecksum = digest(components);
        readIdf(*result, {bytes.toStdString(), components.toStdString()}, progress);
        return result;
    }
    const auto source = read::readBoard({bytes.constData(), size_t(bytes.size())});
    if (!source.thickness || *source.thickness <= 0) refuse(QObject::tr("Give the board a thickness in its file."));
    result->thickness = *source.thickness;
    std::set<string> edges, names{"top", "bottom"}; // of holes and parts together
    int index = 0;
    for (const auto& contour : source.outline) {
        if (!contour.cutout && !result->outline.empty()) refuse(QObject::tr("Choose a file with one board outline."));
        auto& loop = contour.cutout ? result->cutouts.emplace_back() : result->outline;
        for (const auto& edge : contour.edges) {
            ++index;
            const auto name = distinctName(edges, edge.id.empty() ? std::to_string(index) : edge.id);
            auto& e = loop.emplace_back();
            e.id = name;
            e.start = onBoard(edge.start, options.bottomUp);
            e.end = onBoard(edge.end, options.bottomUp);
            if (edge.mid) e.via = onBoard(*edge.mid, options.bottomUp);
        }
    }
    if (result->outline.empty()) refuse(QObject::tr("The board file has no closed outline."));
    std::set<size_t> mounting;
    for (const auto& hole : source.mountingHoles) mounting.insert(hole.part);
    Models models{options};
    const int count = int(source.parts.size());
    if (progress) progress(0, count);
    for (int i = 0; i < count; ++i) {
        const auto& part = source.parts[i];
        if (progress) progress(i + 1, count);
        const bool fixing = mounting.contains(i) && isFixing(part);
        BoardShape::Placement item;
        item.reference = part.reference.empty() ? part.library : part.reference;
        item.sourceId = part.id;
        item.kind = part.library;
        item.value = part.value;
        item.at = onBoard(part.place.at, options.bottomUp);
        item.bottom = part.bottom != options.bottomUp;
        item.angle = options.bottomUp ? -part.place.angle : part.place.angle;
        item.height = options.heights.contains(item.kind) ? options.heights.at(item.kind) : options.defaultHeight;
        item.low = {INT64_MAX, INT64_MAX};
        item.high = {INT64_MIN, INT64_MIN};
        std::vector<const read::Pad*> drilled;
        for (const auto& pad : part.pads) {
            if (pad.hole) drilled.push_back(&pad);
            includePad(item, part, pad);
        }
        // The hole for the screw is H1, whatever vias stand round it.
        if (fixing) {
            const auto across = [](const auto* pad) { return std::max(pad->hole->size.x, pad->hole->size.y); };
            std::ranges::stable_sort(drilled, std::greater{}, across);
            if (!options.vias) std::erase_if(drilled, [&, most = across(drilled.front())](const auto* pad) { return across(pad) < most; });
        }
        for (const auto* pad : drilled) {
            const auto base = fixing ? item.reference : item.reference + "." + pad->number;
            drill(*result, part, *pad, distinctName(names, base), fixing ? string() : part.id.empty() ? part.reference : part.id);
        }
        if (fixing || !options.withParts) continue;
        models.assign(*result, item, part);
        if (item.low.x >= item.high.x || item.low.y >= item.high.y) {
            if (item.body.empty()) continue; // a graphic with neither pads nor a model
            item.low = item.high = {};
        }
        if (item.height < options.minimumHeight) continue;
        item.key = distinctName(names, item.reference);
        result->placements.push_back(std::move(item));
    }
    for (const auto& via : source.vias) {
        if (!options.vias || !via.drill || (!via.type.empty() && via.type != "through")) continue;
        const auto name = distinctName(names, via.id.empty() ? "Via" : "Via." + via.id);
        result->holes.push_back({name, onBoard(via.at, options.bottomUp), via.drill, true, via.id, name, "via"});
    }
    return result;
}

QString sourceStatus(const BoardShape& board) {
    if (!board.link) return {};
    if (!board.link->libraryChecksum.empty()) {
        QFileInfo library(QString::fromStdString(board.link->options.idfLibrary));
        if (!library.isFile()) return QObject::tr("IDF library missing. The saved copy is shown.");
        if (digestOf(library) != board.link->libraryChecksum)
            return QObject::tr("IDF library changed. Use Reload Board to review the changes.");
    }
    const auto path = QString::fromStdString(board.link->path);
    const QFileInfo info(path);
    if (!info.isFile()) return QObject::tr("Board file missing. The saved copy is shown.");
    const auto modified = info.lastModified().toMSecsSinceEpoch();
    if (modified == board.link->modified || digestOf(info) == board.link->checksum) return {};
    return modified > board.link->modified ? QObject::tr("Board file newer. Use Reload Board to review the changes.")
                                           : QObject::tr("Board file changed. Use Reload Board to review the changes.");
}

string distinctName(std::set<string>& used, const string& wish) {
    auto base = wish.empty() ? string("Part") : wish;
    for (char& c : base) {
        if (c == '/' || c == '^') c = '_'; // these two divide the names of faces
    }
    auto name = base;
    for (int i = 2; !used.insert(name).second; ++i) name = base + "." + std::to_string(i);
    return name;
}

QStringList messages(const BoardShape& board) {
    QStringList lines;
    if (board.link) {
        for (const auto& message : board.link->messages) lines << QString::fromStdString(message);
    }
    for (const auto& note : board.notes) lines << QString::fromStdString(note);
    return lines;
}
} // namespace bl::board
