#include "board/FinishedBoard.h"

#include "board/Filling.h"
#include "board/SolidBoard.h"
#include "board/SolidPrint.h"
#include "board/Taken.h"
#include "doc/PartExchange.h"
#include "planar/Pieces.h"

#include <BRepBuilderAPI_MakeFace.hxx>
#include <BRepBuilderAPI_MakePolygon.hxx>
#include <BRepBuilderAPI_Transform.hxx>
#include <BRepGProp.hxx>
#include <BRepPrimAPI_MakePrism.hxx>
#include <BRep_Builder.hxx>
#include <GProp_GProps.hxx>
#include <TopoDS.hxx>
#include <TopoDS_Compound.hxx>
#include <TopoDS_Wire.hxx>
#include <gp_Pln.hxx>

#include <QObject>

#include <algorithm>
#include <array>
#include <cmath>
#include <map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace bl::board {
namespace {

using kernel::ExportBody;
using kernel::ExportPart;
using kernel::StepGroup;
using planar::Area;
using planar::toMm;

[[noreturn]] void fail(const QString& message) {
    throw std::runtime_error(message.toStdString());
}

// Each corner becomes a face of its own, and round ends and the gaps of copper areas have more of them than
// a solid needs. Those within a hundredth of a millimetre of the line between their neighbours go.
planar::Ring fewerCorners(const planar::Ring& ring) {
    constexpr double off = 10'000.0; // nm
    const size_t n = ring.size();
    const auto at = [&](size_t i) { return ring[i % n]; };
    const auto apart = [](Point a, Point b) { return std::hypot(double(a.x - b.x), double(a.y - b.y)); };
    size_t farthest = 0;
    for (size_t i = 1; i < n; ++i) {
        if (apart(ring[0], ring[i]) > apart(ring[0], ring[farthest])) {
            farthest = i;
        }
    }
    std::vector<char> kept(n);
    kept[0] = kept[farthest] = 1;
    std::vector<std::pair<size_t, size_t>> spans{{0, farthest}, {farthest, n}};
    while (!spans.empty()) {
        const auto [first, last] = spans.back();
        spans.pop_back();
        const Point a = at(first), b = at(last);
        const double length = apart(a, b), x = double(b.x - a.x), y = double(b.y - a.y);
        size_t worst = first;
        double most = off;
        for (size_t i = first + 1; i < last; ++i) {
            const double px = double(at(i).x - a.x), py = double(at(i).y - a.y);
            const double t = length > 0 ? std::clamp((px * x + py * y) / (length * length), 0.0, 1.0) : 0.0;
            if (const double d = std::hypot(px - t * x, py - t * y); d > most) {
                most = d;
                worst = i;
            }
        }
        if (worst != first) {
            kept[worst] = 1;
            spans.emplace_back(first, worst);
            spans.emplace_back(worst, last);
        }
    }
    planar::Ring out;
    for (size_t i = 0; i < n; ++i) {
        if (kept[i]) {
            out.push_back(ring[i]);
        }
    }
    return out.size() < 3 ? ring : out;
}

TopoDS_Shape foil(const Area& whole, double z, double thickness) {
    std::vector<planar::Ring> rings;
    for (const planar::Ring& ring : whole.rings()) {
        rings.push_back(fewerCorners(ring));
    }
    planar::Pieces pieces(Area::clean(rings));
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    const auto wire = [&](int n) {
        BRepBuilderAPI_MakePolygon polygon;
        for (const Point& p : pieces.area().rings()[n]) {
            polygon.Add(gp_Pnt(toMm(p.x), toMm(p.y), z));
        }
        polygon.Close();
        return polygon.Wire();
    };
    const gp_Pln plane(gp_Pnt(0, 0, z), gp_Dir(0, 0, 1));
    for (const auto& piece : pieces.all()) {
        // Material is on the left, including round the openings.
        BRepBuilderAPI_MakeFace face(plane, wire(piece.rings.front()), false);
        for (size_t i = 1; i < piece.rings.size(); ++i) {
            face.Add(wire(piece.rings[i]));
        }
        builder.Add(all, BRepPrimAPI_MakePrism(face.Face(), gp_Vec(0, 0, thickness)).Shape());
    }
    return all;
}

std::vector<ExportBody> copperOf(Design design) {
    if (!design.layout.areas.isEmpty()) {
        fillAll(design);
    }
    LayoutScene layout;
    layout.follow(design);
    for (const CopperArea& area : design.layout.areas) {
        if (auto filling = design.fillings.value(area.id)) {
            layout.setCopper(area.id, filling->copper);
        }
    }
    const Scene& scene = layout.scene();
    const Stack& stack = design.layout.stack;
    std::map<std::pair<int, QUuid>, std::vector<Area>> byNet;
    std::vector<Area> holes;
    for (const int n : scene.meeting(scene.bounds())) {
        const Shape& item = scene.shape(n);
        if (item.layer == sceneLayer(Extra::Holes)) {
            holes.push_back(printArea(item.figure));
        } else if (const auto layer = boardLayer(item.layer)) {
            const int i = copperIndex(stack, *layer);
            if (i >= 0) {
                if (Area patch = printArea(item.figure); !patch.empty()) {
                    byNet[{i, item.group}].push_back(std::move(patch));
                }
            }
        }
    }
    const auto layers = copperLayers(stack);
    const auto names = netNames(design);
    const Area board = boardOf(design);
    const Area drills = Area::join(holes);
    std::vector<ExportBody> out;
    for (auto& [key, patches] : byNet) {
        const auto& [index, net] = key;
        Area area = Area::join(patches).intersect(board).subtract(drills);
        if (area.empty()) {
            continue;
        }
        Length z = stack.thickness() - stack.topMask - stack.copper[index];
        for (int i = 0; i < index; ++i) {
            z -= stack.copper[i] + stack.between[i].thickness;
        }
        if (layers[index].bottom) {
            z = stack.bottomMask;
        }
        QString name = names.value(net);
        if (name.isEmpty()) {
            name = net.isNull() ? QObject::tr("Unconnected") : net.toString(QUuid::WithoutBraces);
        }
        ExportBody body;
        body.name = keyOf(layers[index]) + " " + name.toStdString();
        body.shape = foil(area, toMm(z), toMm(stack.copper[index]));
        body.color = {kFinishedCopper.redF(), kFinishedCopper.greenF(), kFinishedCopper.blueF()};
        out.push_back(std::move(body));
    }
    return out;
}

// The one that covers most of it: a mesh has one colour for each body.
std::array<double, 3> mainColor(const ExportBody& body) {
    const auto areaOf = [](const TopoDS_Shape& shape) {
        GProp_GProps properties;
        BRepGProp::SurfaceProperties(shape, properties);
        return properties.Mass();
    };
    std::map<std::array<double, 3>, double> areas{{body.color, areaOf(body.shape)}};
    for (const auto& [face, color] : body.faces) {
        const double area = areaOf(face);
        areas[color] += area;
        areas[body.color] -= area;
    }
    return std::ranges::max_element(areas, {}, [](const auto& entry) { return entry.second; })->first;
}

StepGroup addBoard(const Design& design, const doc::PartModel& model, const FinishOptions& options, bool mesh,
                   std::vector<ExportPart>& parts) {
    if (!std::isfinite(options.minHeight) || options.minHeight < 0) {
        fail(QObject::tr("Set a minimum part height of zero or more."));
    }
    const auto& source = *model.feature(solidFeature())->board; // its sketches may stand before it
    if (source.withoutPlate) {
        fail(QObject::tr("Close the outline and check the plate in the 3D view before exporting."));
    }
    StepGroup group;
    const auto add = [&](ExportBody body) {
        group.uses.push_back({false, parts.size(), body.name, {}});
        parts.push_back({body.name, {std::move(body)}});
    };
    // Copper lies on the laminate, where it can be seen, and not in a plate of the whole thickness.
    Length low = 0, high = source.thickness;
    if (options.copper) {
        const auto& stack = design.layout.stack;
        const auto layers = copperLayers(stack);
        for (size_t i = 0; i < layers.size(); ++i) {
            if (layers[i].bottom) {
                low = stack.bottomMask + stack.copper[qsizetype(i)];
            } else if (i == 0) {
                high -= stack.topMask + stack.copper[0];
            }
        }
    }
    const auto drilled = !design.layout.vias.isEmpty() || !options.plated || options.copper
                             ? drilledPlate(design, source, options.plated, high - low)
                             : nullptr;
    const auto& plate = drilled ? *drilled : model;
    const auto found = std::ranges::find(plate.bodies, solidPlate(), &doc::Body::id);
    if (found == plate.bodies.end() || found->shape.IsNull()) {
        fail(QObject::tr("The plate could not be drilled. Check the board holes and vias."));
    }
    auto base = doc::exportBodyOf(*found, plate, mesh);
    if (mesh && source.finish) {
        // A mesh has one colour per body. The large faces show the solder mask.
        const auto& mask = source.finish->top;
        base.color = {mask.redF(), mask.greenF(), mask.blueF()};
    }
    if (low > 0) {
        // Built into the geometry: a face is found again by its colour only in a shape that is not moved.
        gp_Trsf lift;
        lift.SetTranslation({0, 0, toMm(low)});
        BRepBuilderAPI_Transform lifted(base.shape, lift, true);
        for (auto& face : base.faces) {
            face.first = TopoDS::Face(lifted.ModifiedShape(face.first));
        }
        base.shape = lifted.Shape();
    }
    add(std::move(base));
    if (options.parts) {
        QHash<QUuid, Length> heights;
        for (const auto& p : source.placements) {
            heights.insert(doc::boardPartId(solidFeature(), p.identity()), p.height);
        }
        // One definition per package and colour, with the reference on each use.
        std::map<std::pair<const TopoDS_TShape*, std::array<double, 3>>, size_t> known;
        for (const auto& body : model.bodies) {
            if (!body.visible || body.shape.IsNull() || !heights.contains(body.id) ||
                toMm(heights[body.id]) < options.minHeight) {
                continue;
            }
            auto item = doc::exportBodyOf(body, model, false);
            const auto [entry, fresh] =
                known.try_emplace(std::make_pair(body.shape.TShape().get(), item.color), parts.size());
            const auto location = body.shape.Location();
            group.uses.push_back({false, entry->second, item.name, location.Transformation()});
            if (fresh) {
                item.shape.Location(TopLoc_Location());
                for (auto& face : item.faces) {
                    face.first.Move(location.Inverted());
                }
                if (mesh) {
                    item.color = mainColor(item);
                    item.faces.clear();
                    item.shape = kernel::detachedCopy(item.shape);
                }
                parts.push_back({item.name, {std::move(item)}});
            }
        }
    }
    if (options.copper) {
        for (auto& body : copperOf(design)) {
            add(std::move(body));
        }
    }
    return group;
}

} // namespace

assembly::AssemblyExport finishedBoard(const Design& design, bool mesh, const FinishOptions& options) {
    assembly::AssemblyExport out;
    try {
        auto group = addBoard(design, *solidOf(design), options, mesh, out.parts);
        for (const auto& use : group.uses) {
            out.instances.push_back({use.index, use.name, use.at});
        }
        out.groups.push_back(std::move(group));
    } catch (const Standard_Failure& f) {
        fail(QObject::tr("Could not make the board solids. Check the holes and copper. %1")
                 .arg(QString::fromUtf8(f.what())));
    }
    return out;
}

assembly::AssemblyExport finishedAssembly(const assembly::AssemblyModel& model, bool mesh, bool exploded,
                                          const FinishOptions& options) {
    return assembly::exportOf(
        model, mesh, exploded,
        [&](const doc::PartModel& part, std::vector<ExportPart>& parts) -> std::optional<StepGroup> {
            if (auto* design = designOf(part)) {
                return addBoard(*design, part, options, mesh, parts);
            }
            return {};
        });
}

kernel::ExportResult exportBoard(const Design& design, const std::filesystem::path& path,
                                 kernel::ExportFormat format, const FinishOptions& finish,
                                 const kernel::ExportOptions& options) {
    try {
        auto out = finishedBoard(design, kernel::isMeshFormat(format), finish);
        return kernel::exportAssembly(QObject::tr("Board").toStdString(), out.parts, out.instances, path,
                                      format, options, out.groups);
    } catch (const std::exception& e) {
        kernel::ExportResult result;
        result.error = e.what();
        return result;
    }
}

} // namespace bl::board
