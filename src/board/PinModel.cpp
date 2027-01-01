#include "board/ModelFootprint.h"
#include "doc/PartExchange.h"
#include "doc/PartFile.h"
#include "doc/Rebuild.h"
#include "kernel/Import.h"
#include "kernel/Naming.h"

#include <BRepAdaptor_Surface.hxx>
#include <BRepGProp.hxx>
#include <GProp_GProps.hxx>
#include <QFile>
#include <QFileInfo>
#include <QObject>
#include <QSet>
#include <QTemporaryDir>
#include <TopExp_Explorer.hxx>
#include <TopoDS.hxx>
#include <algorithm>
#include <gp_Pln.hxx>
#include <stdexcept>

namespace bl::board {
namespace {

[[noreturn]] void stop(const QString& reason) {
    throw std::runtime_error(reason.toStdString());
}

QByteArray read(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        stop(file.errorString());
    return file.readAll();
}

void copyWithPoints(PinModel& model, const doc::PartModel& part) {
    // A self-contained copy brings along points stored beside the source.
    QTemporaryDir folder;
    if (!folder.isValid())
        stop(folder.errorString());
    model.file = QFileInfo(model.source).completeBaseName() + ".blpart";
    auto path = folder.filePath("body.blpart");
    QString why;
    if (!doc::savePart(part, path, &why, {}, false, false))
        stop(why);
    model.bytes = read(path);
}

// Takes out flat faces that are no contacts: a housing with pins standing on it, and sides of pins,
// beyond which the housing has a far larger face.
void dropHousing(PinModel& model) {
    struct Face {
        gp_Dir out;
        double beyond, area; // how far out it lies along its direction
    };
    std::vector<Face> faces;
    for (const auto& shape : model.shapes)
        for (TopExp_Explorer it(shape, TopAbs_FACE); it.More(); it.Next()) {
            const auto& face = TopoDS::Face(it.Current());
            BRepAdaptor_Surface surface(face);
            if (surface.GetType() != GeomAbs_Plane)
                continue;
            const auto out = kernel::planeOfFace(face)->Axis().Direction();
            GProp_GProps properties;
            BRepGProp::SurfaceProperties(face, properties);
            faces.push_back({out, surface.Plane().Location().XYZ().Dot(out.XYZ()), properties.Mass()});
        }
    std::ranges::sort(faces, std::greater{}, &Face::area);
    const auto isHousing = [&](const doc::PinEnd& e) {
        const double at = e.at.XYZ().Dot(e.out.XYZ()), area = e.size * e.length;
        if (e.flat())
            for (const auto& face : faces) {
                if (face.area < 2 * area)
                    break;
                // A round peg goes further than the leads beside it, and may be larger.
                if (face.out.Dot(e.out) > 0.999999 && face.beyond > at + 0.01 &&
                    std::ranges::none_of(model.ends, [&](const doc::PinEnd& other) {
                        return other.round && other.out.Dot(e.out) > 0.999999 &&
                               std::abs(other.at.XYZ().Dot(other.out.XYZ()) - face.beyond) < 0.01;
                    }))
                    return true;
            }
        const auto across = gp_Vec(e.out).Crossed(gp_Vec(e.along));
        return std::ranges::any_of(model.ends, [&](const doc::PinEnd& other) {
            const gp_Vec d(e.at, other.at);
            if (other.out.Dot(e.out) < 0.999999 || d.Dot(e.out) < 0.01)
                return false;
            return e.round ? (d - gp_Vec(e.out) * d.Dot(e.out)).Magnitude() < e.size / 2
                           : std::abs(d.Dot(e.along)) < e.length / 2 && std::abs(d.Dot(across)) < e.size / 2;
        });
    };
    std::vector<doc::PinEnd> kept;
    for (const auto& end : model.ends)
        if (!isHousing(end))
            kept.push_back(end);
    model.ends = std::move(kept);
}

} // namespace

PinModel pinModelOf(const doc::PartModel& part) {
    PinModel result;
    doc::BuildState state;
    for (const auto& body : part.bodies) {
        if (!body.visible || body.shape.IsNull())
            continue;
        result.shapes.push_back(body.shape);
        state.bodies.emplace_back().shape.shape = body.shape;
    }
    result.ends = doc::pinEnds(state);
    std::erase_if(result.ends, [](const auto& e) { return e.hole; });
    dropHousing(result);
    if (result.ends.empty())
        stop(QObject::tr(
            "No round or rectangular pin faces were found. Choose a solid with planar pin ends."));
    const auto find = [&](gp_Pnt at, gp_Dir out) {
        auto it = std::ranges::find_if(result.ends, [&](const auto& e) {
            return e.at.Distance(at) < 0.01 && e.out.Dot(out) > 0.999999;
        });
        return it == result.ends.end() ? -1 : int(it - result.ends.begin());
    };
    auto offer = [&](PinBank bank) {
        if (bank.ends.size() < 2 || bank.ends.contains(-1))
            return;
        for (const auto& other : result.banks)
            if (other.ends == bank.ends)
                return;
        if (bank.numbers.empty())
            for (int i = 1; i <= bank.ends.size(); ++i)
                bank.numbers << QString::number(i);
        result.banks.append(std::move(bank));
    };
    for (const auto& point : part.connections) {
        if (point.kind != doc::ConnectionKind::Pins)
            continue;
        PinBank bank{QObject::tr("Connection (%1 pins)").arg(point.pins.size())};
        for (const auto& pin : point.pins) {
            bank.ends << find(pin.at, point.axes.Direction());
            bank.numbers << pin.number;
        }
        offer(std::move(bank));
    }
    for (const auto& group : doc::findPins(state)) {
        if (group.hole)
            continue;
        PinBank bank{QObject::tr("%1 × %2, pitch %3 mm").arg(group.rows).arg(group.columns).arg(group.pitch)};
        for (const auto& end : group.ends)
            bank.ends << find(end.at, group.out);
        offer(std::move(bank));
    }
    // The row finder deliberately excludes long rectangles. Offer coplanar
    // contacts of the same section as a separate choice for bent leads.
    QSet<int> used;
    for (int i = 0; i < int(result.ends.size()); ++i) {
        const auto& first = result.ends[i];
        if (!first.flat() || used.contains(i))
            continue;
        PinBank bank;
        for (int j = i; j < int(result.ends.size()); ++j) {
            const auto& other = result.ends[j];
            if (first.sameAs(other) && first.out.Dot(other.out) > 0.999999 &&
                std::abs(gp_Vec(first.at, other.at).Dot(first.out)) < 0.01) {
                used.insert(j);
                bank.ends << j;
            }
        }
        bank.title =
            QObject::tr("%1 flat ends, %2 × %3 mm").arg(bank.ends.size()).arg(first.size).arg(first.length);
        offer(std::move(bank));
    }
    return result;
}

PinModel readPinModel(const QString& path) {
    const QFileInfo info(path);
    if (!info.isFile())
        stop(QObject::tr("Choose a saved part or STEP file. The file %1 is missing.").arg(path));
    doc::PartModel part;
    const auto type = info.suffix().toLower();
    if (type == "blpart") {
        auto loaded = doc::loadPart(path);
        if (!loaded.ok)
            stop(loaded.error);
        part = std::move(loaded.model);
    } else if (type == "step" || type == "stp") {
        const auto data = kernel::importFile(path.toStdWString());
        if (!data.ok)
            stop(QString::fromStdString(data.error));
        doc::addImported(part, data, path);
    } else
        stop(QObject::tr("Choose a BrokenLiquid part or STEP file."));
    doc::rebuild(part);
    auto model = pinModelOf(part);
    model.source = info.absoluteFilePath();
    model.file = info.fileName();
    if (!part.connections.empty() &&
        (type != "blpart" || std::ranges::any_of(part.features, [](const auto& f) {
             return f.type == doc::FeatureType::Connection && !f.connection.beside.isEmpty();
         })))
        copyWithPoints(model, part);
    else
        model.bytes = read(path);
    return model;
}

} // namespace bl::board
