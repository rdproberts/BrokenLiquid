#include "assembly/SubAssembly.h"

#include "assembly/AssemblyFile.h"

#include <TopLoc_Location.hxx>
#include <TopoDS.hxx>

#include <QFileInfo>

namespace bl::assembly {
namespace {

// The body where `at` puts it, its face names starting with `prefix`.
doc::Body placed(const doc::Body& body, const TopLoc_Location& at, const std::string& prefix) {
    doc::Body out;
    out.shape = body.shape.Moved(at);
    out.named.shape = body.named.shape.IsNull() ? body.named.shape : body.named.shape.Moved(at);
    out.named.faces.reserve(body.named.faces.size());
    for (const auto& [face, name] : body.named.faces) {
        out.named.add(TopoDS::Face(face.Moved(at)), prefix + name);
    }
    for (const auto& [ref, color] : body.faceColors) {
        if (ref.signature.surface < 0) { // found by name alone (an imported face)
            out.faceColors.emplace_back(kernel::FaceRef{prefix + ref.name, {}}, color);
            continue;
        }
        const kernel::Resolved r = kernel::resolve({&body.named}, ref);
        if (r.status != kernel::RefStatus::Missing && !r.face.IsNull()) {
            out.faceColors.emplace_back(kernel::referenceTo(out.named, TopoDS::Face(r.face.Moved(at))), color);
        }
    }
    return out;
}

} // namespace

bool isAssemblyFile(const QString& path) {
    return QFileInfo(path).suffix().compare(QLatin1String(kAssemblyExtension), Qt::CaseInsensitive) == 0;
}

doc::PartModel asPart(const AssemblyModel& model, bool shown) {
    doc::PartModel out;
    out.fileId = model.fileId;
    out.units = model.units;
    out.properties = model.properties;
    for (const Component& c : model.components) {
        if (c.suppressed || !c.part) {
            continue;
        }
        const TopLoc_Location at(shown ? c.shown() : c.placement.trsf());
        const std::string prefix = c.id.toString(QUuid::WithoutBraces).toStdString() + "|";
        for (const doc::Body& b : c.part->bodies) {
            if (b.shape.IsNull()) {
                continue;
            }
            doc::Body body = placed(b, at, prefix);
            body.id = QUuid::createUuidV5(c.id, b.id.toString());
            body.name = c.part->bodies.size() > 1 ? c.name + QLatin1Char('/') + b.name : c.name;
            body.visible = b.visible && !c.hidden;
            body.color = b.color ? b.color : c.part->color;
            out.bodies.push_back(std::move(body));
        }
        if (!c.hidden) {
            for (doc::BuiltThread thread : c.part->threads) { // drawings show them
                thread.axis.Transform(at.Transformation());
                out.threads.push_back(std::move(thread));
            }
        }
    }
    return out;
}

} // namespace bl::assembly
