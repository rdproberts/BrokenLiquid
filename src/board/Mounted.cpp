#include "board/Mounted.h"

#include "assembly/AssemblyModel.h"
#include "board/DesignFile.h"
#include "board/SolidBoard.h"
#include "doc/Rebuild.h"

#include <TopExp_Explorer.hxx>

namespace bl::board {
namespace {

std::string ownName(const std::string& name) { return name.substr(name.rfind('|') + 1); } // without the components

bool isDesign(const QString& file) { return file.endsWith(QLatin1Char('.') + QLatin1String(kDesignExtension), Qt::CaseInsensitive); }

// The design that the feature of this name reads.
QString linkOf(const doc::PartModel& model, const std::string& name) {
    for (const doc::Feature& f : model.features) {
        if (f.board && f.board->link && name.starts_with(doc::namingKey(f.id) + "/Board/")) {
            return QString::fromStdString(f.board->link->path);
        }
    }
    return {};
}

std::optional<MountedPart> partIn(const QString& file, const std::string& name) {
    std::optional<PinRef> part = partOfFace(kernel::boardRole(ownName(name)));
    if (!part || !isDesign(file)) {
        return std::nullopt;
    }
    part->number.clear(); // that of the pad: which pin it is, the design says
    return MountedPart{file, *part};
}

} // namespace

std::string boardFace(const doc::PartModel& model, const TopoDS_Shape& picked) {
    if (picked.IsNull() || picked.ShapeType() < TopAbs_FACE) {
        return {};
    }
    for (const doc::Body& body : model.bodies) {
        const auto& faces = body.named.faces;
        if (faces.empty() || kernel::boardRole(ownName(faces.front().second)).empty()) {
            continue;
        }
        for (const auto& [face, name] : faces) {
            bool is = face.IsSame(picked);
            for (TopExp_Explorer e(face, picked.ShapeType()); !is && picked.ShapeType() > TopAbs_FACE && e.More(); e.Next()) {
                is = e.Current().IsSame(picked);
            }
            if (is) {
                return name;
            }
        }
    }
    return {};
}

std::optional<MountedPart> mountedPart(const doc::PartModel& model, const TopoDS_Shape& picked) {
    const std::string name = boardFace(model, picked);
    return name.empty() ? std::nullopt : partIn(linkOf(model, name), name);
}

std::optional<MountedPart> mountedPart(const assembly::AssemblyModel& model, const QUuid& component, const TopoDS_Shape& picked) {
    const assembly::Component* c = model.component(component);
    const std::string name = c && c->part ? boardFace(*c->part, picked) : std::string();
    if (name.empty()) {
        return std::nullopt;
    }
    for (std::size_t from = 0, bar; c && (bar = name.find('|', from)) != std::string::npos; from = bar + 1) {
        c = c->assembly ? c->assembly->component(QUuid::fromString(QString::fromStdString(name.substr(from, bar - from)))) : nullptr;
    }
    if (!c) {
        return std::nullopt;
    }
    return partIn(isDesign(c->file) || !c->part ? c->file : linkOf(*c->part, ownName(name)), name);
}

} // namespace bl::board
