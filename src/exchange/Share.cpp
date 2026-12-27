#include "exchange/Share.h"

#include "assembly/AssemblyModel.h"
#include "doc/PartModel.h"

#include <NCollection_IndexedMap.hxx>
#include <TopExp.hxx>
#include <TopTools_ShapeMapHasher.hxx>

#include <QFileInfo>
#include <QObject>
#include <QSaveFile>

#include <algorithm>
#include <map>

namespace bl::exchange {
namespace {

web::Finish material(const doc::Appearance& look) {
    return {{look.color.redF(), look.color.greenF(), look.color.blueF()},
            float(look.metalness), float(look.roughness), float(look.transparency)};
}

web::Body definition(const doc::Body& b, const doc::PartModel& part) {
    web::Body out;
    out.shape = b.shape;
    const auto* base = part.scene.appearance(b.id);
    if (!base && !b.color) {
        base = part.scene.appearance();
    }
    doc::Appearance fallback;
    fallback.color = b.color.value_or(part.color.value_or(fallback.color));
    out.material = material(base ? *base : fallback);
    NCollection_IndexedMap<TopoDS_Shape, TopTools_ShapeMapHasher> faces;
    std::map<int, web::Finish> paints;
    const auto paint = [&](const kernel::FaceRef& ref, const doc::Appearance& appearance) {
        const auto resolved = kernel::resolve({&b.named}, ref);
        if (resolved.face.IsNull()) {
            return;
        }
        if (faces.IsEmpty()) {
            TopExp::MapShapes(b.shape, TopAbs_FACE, faces);
        }
        if (const int index = faces.FindIndex(resolved.face)) {
            paints[index] = material(appearance);
        }
    };
    for (const auto& [ref, color] : b.faceColors) {
        paint(ref, doc::Appearance{color});
    }
    for (const auto& finish : part.scene.finishes) {
        if (finish.body == b.id && !finish.face.isNull()) {
            paint(finish.face, finish.look);
        }
    }
    out.faces.assign(paints.begin(), paints.end());
    return out;
}

struct Builder {
    web::Model model;
    std::map<const doc::Body*, int> definitions;

    void append(const doc::PartModel& part, int parent) {
        for (const auto& b : part.bodies) {
            if (!b.visible || b.shape.IsNull()) {
                continue;
            }
            auto [it, added] = definitions.try_emplace(&b, static_cast<int>(model.bodies.size()));
            if (added) {
                model.bodies.push_back(definition(b, part));
            }
            model.nodes.push_back({b.name.toStdString(), parent, it->second, {}});
        }
    }

    // `exploded`: as the assembly shared shows itself; the ones in it are put together.
    void append(const assembly::AssemblyModel& a, int parent, bool exploded = true) {
        for (const auto& c : a.components) {
            if (c.hidden || c.suppressed || !c.part) {
                continue;
            }
            const int index = static_cast<int>(model.nodes.size());
            model.nodes.push_back({c.name.toStdString(), parent, -1, exploded ? c.shown() : c.placement.trsf(), c.transparent});
            if (exploded && c.apart) {
                append(*c.apart->assembly, index, true);
            } else if (c.assembly) {
                append(*c.assembly, index, false);
            } else {
                append(*c.part, index);
            }
            if (static_cast<int>(model.nodes.size()) == index + 1) {
                model.nodes.pop_back(); // every child hidden
            }
        }
    }
};

template <typename Document> web::Model makeSnapshot(const Document& document) {
    Builder builder;
    builder.model.units = document.units;
    builder.append(document, -1);
    return std::move(builder.model);
}

template <typename Document> QString write(const Document& document, const QString& path, Shared* shared) {
    if (QFileInfo(path).suffix().compare(QLatin1String("blview"), Qt::CaseInsensitive) != 0) {
        return QObject::tr("Choose a file name ending in .blview.");
    }
    try {
        const auto model = makeSnapshot(document);
        if (model.bodies.empty()) {
            return QObject::tr("Show a body before sharing the model.");
        }
        if (shared) {
            shared->shapes = model.bodies.size();
            shared->bodies = static_cast<std::size_t>(std::count_if(model.nodes.begin(), model.nodes.end(), [](const auto& n) { return n.body >= 0; }));
        }
        const auto bytes = web::encode(model);
        QSaveFile file(path);
        const auto size = static_cast<qint64>(bytes.size());
        if (!file.open(QIODevice::WriteOnly) || file.write(bytes.data(), size) != size || !file.commit()) {
            return file.errorString();
        }
        return {};
    } catch (const std::exception&) {
        return QObject::tr("Could not save this view. Check the bodies and try a smaller model.");
    }
}

} // namespace

web::Model snapshot(const doc::PartModel& p) { return makeSnapshot(p); }
web::Model snapshot(const assembly::AssemblyModel& a) { return makeSnapshot(a); }
QString share(const doc::PartModel& p, const QString& path, Shared* shared) { return write(p, path, shared); }
QString share(const assembly::AssemblyModel& a, const QString& path, Shared* shared) { return write(a, path, shared); }

} // namespace bl::exchange
