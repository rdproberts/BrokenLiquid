#include "doc/PartExchange.h"

#include "kernel/StepAssembly.h"

#include "doc/Rebuild.h"
#include "doc/PointFile.h"
#include "sketch/Dxf.h"
#include "sketch/Solver.h"
#include "sketch/Svg.h"

#include <BRep_Builder.hxx>
#include <TopExp_Explorer.hxx>
#include <TopoDS_Compound.hxx>

#include <QCoreApplication>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <cmath>
#include <iterator>
#include <string_view>
#include <unordered_map>

namespace bl::doc {

QString importPatterns() { return QStringLiteral("*.step *.stp *.iges *.igs *.brep *.brp *.stl *.obj *.3mf"); }

bool isImportFile(const QString& path) { return kernel::importFormatFor(path.toStdWString()).has_value(); }

bool isOutlineFile(const QString& path) {
    const QString suffix = QFileInfo(path).suffix();
    return suffix.compare(QLatin1String("dxf"), Qt::CaseInsensitive) == 0 || suffix.compare(QLatin1String("svg"), Qt::CaseInsensitive) == 0;
}

int addOutlineFile(sketch::Sketch& sketch, const QString& path, QString* error, QString* notes) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        *error = QCoreApplication::translate("bl::doc", "%1 cannot be opened: %2").arg(path, file.errorString());
        return -1;
    }
    const QByteArray data = file.readAll();
    const std::string_view text(data.constData(), static_cast<std::size_t>(data.size()));
    std::string why;
    int curves = 0;
    bool unitSaid = true;
    sketch::LeftOut left;
    if (QFileInfo(path).suffix().compare(QLatin1String("svg"), Qt::CaseInsensitive) == 0) {
        const sketch::SvgImport r = sketch::addSvg(sketch, text);
        why = r.error;
        curves = r.curves();
        left = r.leftOut;
    } else {
        const sketch::DxfImport r = sketch::addDxf(sketch, text);
        why = r.error;
        curves = r.curves();
        left = r.leftOut;
        unitSaid = r.unitSaid;
    }
    if (!why.empty()) {
        *error = QString::fromStdString(why);
        return -1;
    }
    if (notes) {
        QStringList said;
        if (!left.empty()) {
            said.append(QCoreApplication::translate("bl::doc", "Left out, not being curves: %1.").arg(QString::fromStdString(left.text())));
        }
        if (!unitSaid) {
            said.append(QCoreApplication::translate("bl::doc", "The file does not say its unit: it is read as millimetres."));
        }
        *notes = said.join(QLatin1Char(' '));
    }
    return curves;
}

std::optional<PartModel> partOfOutline(const QString& path, const Units& units, QString* error, int* curves, QString* notes) {
    SketchFeature s;
    const int added = addOutlineFile(s.sketch, path, error, notes);
    if (added < 0) {
        return std::nullopt;
    }
    s.plane = *resolvePlane(PlaneRef{}, BuildState{}); // the Front plane
    s.planeName = QStringLiteral("Front Plane");
    s.name = QStringLiteral("Sketch1");
    s.status = sketch::solve(s.sketch).status;
    PartModel model;
    model.units = units;
    model.sketchCount = 1;
    Feature entry;
    entry.id = s.id;
    entry.type = FeatureType::Sketch;
    model.features.push_back(entry);
    model.sketches.push_back(std::move(s));
    if (curves) {
        *curves = added;
    }
    return model;
}

int addImported(PartModel& model, const kernel::ImportResult& result, const QString& path) {
    const QString stem = QFileInfo(path).completeBaseName();
    const auto before = model.features.size();
    const auto finish = [&] {
        int added = int(model.features.size() - before);
        if (added && !before) loadPoints(model, path);
        return added;
    };
    // An assembly: a body for each component, by its name. A great many stay together, as features of their own
    // would only be in the way.
    constexpr size_t kMostComponents = 500;
    if (const kernel::StepAssembly step = kernel::assemblyOf(result);
        step.structured && step.instances.size() > 1 && step.instances.size() <= kMostComponents) {
        for (const kernel::StepInstance& i : step.instances) {
            const kernel::StepPart& part = step.parts[i.part];
            const TopLoc_Location at(i.at);
            kernel::ShapeColors colors = part.colors;
            for (auto& [face, color] : colors.faces) {
                face.Move(at);
            }
            const QString name = QString::fromStdString(i.name.empty() ? part.name : i.name).trimmed();
            addImport(model, part.shape.Moved(at), name.isEmpty() ? stem : name, path, std::move(colors));
        }
        return finish();
    }
    int index = 0;
    for (const kernel::ImportedRoot& root : result.roots) {
        ++index;
        // Exporters often write their own name as the product name; the file name is more useful then.
        QString name = QString::fromStdString(root.name).trimmed();
        if (name.isEmpty() || name.startsWith(QLatin1String("Open CASCADE STEP translator"))) {
            name = result.roots.size() == 1 ? stem : QStringLiteral("%1-%2").arg(stem).arg(index);
        }
        // A product can group loose sheets with solids. Keep them separate
        // for booleans and mesh exports while preserving connected shells.
        if (TopExp_Explorer(root.shape, TopAbs_SOLID).More() &&
            TopExp_Explorer(root.shape, TopAbs_FACE, TopAbs_SOLID).More()) {
            BRep_Builder builder;
            TopoDS_Compound solids, sheets;
            builder.MakeCompound(solids);
            builder.MakeCompound(sheets);
            for (TopExp_Explorer it(root.shape, TopAbs_SOLID); it.More(); it.Next()) {
                builder.Add(solids, it.Current());
            }
            for (TopExp_Explorer it(root.shape, TopAbs_SHELL, TopAbs_SOLID); it.More(); it.Next()) {
                builder.Add(sheets, it.Current());
            }
            for (TopExp_Explorer it(root.shape, TopAbs_FACE, TopAbs_SHELL); it.More(); it.Next()) {
                builder.Add(sheets, it.Current());
            }
            addImport(model, solids, name, path, root.colors);
            addImport(model, sheets, name + QCoreApplication::translate("bl::doc", " (surfaces)"), path, root.colors);
        } else {
            addImport(model, root.shape, name, path, root.colors);
        }
    }
    return finish();
}

std::array<double, 3> exportColor(const Body& body, const PartModel& part) {
    const QColor fallback(0xB8, 0xC2, 0xCE); // OcctViewer's default shading colour
    const Appearance* look = part.scene.appearance(body.id);
    if (!look && !body.color) {
        look = part.scene.appearance();
    }
    const QColor color = look ? look->color : body.color ? *body.color : part.color.value_or(fallback);
    return {color.redF(), color.greenF(), color.blueF()};
}

std::vector<std::pair<TopoDS_Face, QColor>> coloredFaces(const Body& body) {
    std::vector<std::pair<TopoDS_Face, QColor>> out;
    if (body.faceColors.empty()) {
        return out;
    }
    // A name that sits on several faces means all of them: what the face was split into.
    std::unordered_multimap<std::string_view, const TopoDS_Face*> byName;
    for (const auto& [face, name] : body.named.faces) {
        byName.emplace(name, &face);
    }
    for (const auto& [ref, color] : body.faceColors) {
        const auto [first, last] = byName.equal_range(ref.name);
        if (!ref.name.empty() && first != last) {
            // Unless it was one of them that was coloured.
            const auto isThat = [&ref](const auto& named) {
                const kernel::FaceSignature s = kernel::signatureOf(*named.second);
                return s.centroid.Distance(ref.signature.centroid) < 1e-6 && std::abs(s.area - ref.signature.area) < 1e-6 * s.area;
            };
            const auto that = std::next(first) != last && ref.signature.surface >= 0 ? std::find_if(first, last, isThat) : last;
            if (that != last) {
                out.emplace_back(*that->second, color);
                continue;
            }
            for (auto it = first; it != last; ++it) {
                out.emplace_back(*it->second, color);
            }
            continue;
        }
        const kernel::Resolved r = kernel::resolve({&body.named}, ref);
        if (r.status != kernel::RefStatus::Missing && !r.face.IsNull()) {
            out.emplace_back(r.face, color);
        }
    }
    return out;
}

kernel::ExportBody exportBodyOf(const Body& body, const PartModel& part, bool mesh) {
    kernel::ExportBody out;
    out.name = body.name.toStdString();
    out.color = exportColor(body, part);
    if (mesh) {
        // Meshing writes triangles into the shape; a copy keeps the one on screen untouched.
        out.shape = kernel::detachedCopy(body.shape);
    } else {
        out.shape = body.shape;
        for (const auto& [face, color] : coloredFaces(body)) {
            out.faces.emplace_back(face, std::array<double, 3>{color.redF(), color.greenF(), color.blueF()});
        }
        for (const Finish& finish : part.scene.finishes) { // over the plain colours, as in the window
            if (finish.body != body.id || finish.face.isNull()) {
                continue;
            }
            const kernel::Resolved r = kernel::resolve({&body.named}, finish.face);
            if (!r.face.IsNull()) {
                const QColor& c = finish.look.color;
                std::erase_if(out.faces, [&r](const auto& painted) { return painted.first.IsSame(r.face); });
                out.faces.emplace_back(r.face, std::array<double, 3>{c.redF(), c.greenF(), c.blueF()});
            }
        }
    }
    return out;
}

std::vector<kernel::ExportBody> exportBodiesOf(const PartModel& model, bool mesh) {
    std::vector<kernel::ExportBody> bodies;
    for (const Body& body : model.bodies) {
        if (body.visible && !body.shape.IsNull() && (!mesh || !body.isSurface())) {
            bodies.push_back(exportBodyOf(body, model, mesh));
        }
    }
    return bodies;
}

} // namespace bl::doc
