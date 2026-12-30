#include "python/ApiBoardShape.h"

#include "board/BoardHousing.h"
#include "doc/BoardShape.h"
#include "python/ApiContext.h"

#include <cmath>
#include <limits>

namespace bl::python {
namespace {

using doc::BoardShape;

struct Input {
    Units units;

    int64_t length(py::handle value) const {
        const auto mm = lengthOf(value, units);
        if (std::abs(mm) >= double(std::numeric_limits<int64_t>::max()) / planar::kPerMm) {
            throw Error("The board length is too large.");
        }
        return planar::fromMm(mm);
    }

    planar::Point point(py::handle value) const {
        const auto v = value.cast<py::sequence>();
        if (v.size() != 2) throw Error("Give a board point as (x, y).");
        return {length(v[0]), length(v[1])};
    }

    BoardShape::Loop loop(py::handle vertices) const {
        BoardShape::Loop result;
        for (auto item : vertices.cast<py::sequence>()) {
            const auto v = item.cast<py::sequence>();
            if (v.size() != 3 && v.size() != 4) throw Error("Give a board edge as (id, x, y[, via]).");
            auto& e = result.emplace_back();
            e.id = py::str(v[0]).cast<std::string>();
            e.start = {length(v[1]), length(v[2])};
            if (v.size() == 4) e.via = point(v[3]);
        }
        for (size_t i = 0; i < result.size(); ++i) result[i].end = result[(i + 1) % result.size()].start;
        return result;
    }

    BoardShape::Placement placement(const py::dict& d) const {
        BoardShape::Placement p;
        if (!d.contains("reference") || !d.contains("at")) throw Error("Give each board part a reference and at.");
        p.reference = d["reference"].cast<std::string>();
        p.at = point(d["at"]);
        if (d.contains("value")) p.value = d["value"].cast<std::string>();
        if (d.contains("body")) p.body = d["body"].cast<std::string>();
        if (d.contains("bottom")) p.bottom = d["bottom"].cast<bool>();
        if (d.contains("angle")) p.angle = degreesOf(d["angle"]);
        if (d.contains("height")) p.height = length(d["height"]);
        if (d.contains("box")) {
            const auto corners = d["box"].cast<py::sequence>();
            if (corners.size() != 2) throw Error("Give the two corners of the footprint box.");
            p.low = point(corners[0]);
            p.high = point(corners[1]);
        }
        if (d.contains("pins")) {
            for (auto pin : d["pins"].cast<py::sequence>()) {
                const auto fields = pin.cast<py::sequence>();
                if (fields.size() != 3) throw Error("Give a pin as (number, signal, (x, y)).");
                p.pins.push_back({py::str(fields[0]).cast<std::string>(), fields[1].cast<std::string>(), point(fields[2])});
            }
        }
        return p;
    }
};

} // namespace

board::Snapshot importBoard(const py::object& path, bool parts, double minimum, bool bottomUp,
                            const py::dict& heights, const py::object& models, double height, bool vias, int plate) {
    try {
        doc::BoardOptions options;
        options.withParts = parts;
        options.minimumHeight = planar::fromMm(finite(minimum, "Minimum height"));
        options.defaultHeight = planar::fromMm(finite(height, "Part height"));
        options.bottomUp = bottomUp;
        options.vias = vias;
        options.plate = plate;
        if (!models.is_none()) options.modelFolder = u8(pathOf(models));
        for (auto entry : heights) {
            options.heights[entry.first.cast<std::string>()] =
                planar::fromMm(finite(entry.second.cast<double>(), "Part height"));
        }
        return board::fromFile(pathOf(path), options);
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
}

py::list boardParts(const doc::PartModel& model, const QUuid& id) {
    using namespace py::literals;
    py::list result;
    for (const auto& f : model.features) {
        if (!f.board || (!id.isNull() && id != f.id)) continue;
        for (const auto& p : f.board->placements) {
            py::list pins;
            for (const auto& pin : p.pins) pins.append(py::make_tuple(pin.number, pin.signal));
            result.append(py::dict("reference"_a = p.reference, "value"_a = p.value, "kind"_a = p.kind,
                                   "at"_a = py::make_tuple(planar::toMm(p.at.x), planar::toMm(p.at.y)),
                                   "angle"_a = p.angle, "bottom"_a = p.bottom, "height"_a = planar::toMm(p.height),
                                   "pins"_a = pins, "model"_a = !p.body.empty(), "guessed"_a = p.guessed));
        }
    }
    return result;
}

std::vector<std::string> boardChanges(const doc::PartModel& model, const QUuid& id,
                                      const std::function<doc::Document&()>& edit) {
    try {
        board::Assemblies open;
        for (auto* d : host().documents()) {
            if (auto* a = qobject_cast<assembly::AssemblyDocument*>(d)) open.push_back(&a->model());
        }
        const auto feature = board::linkedBoard(model, id).id;
        const auto next = board::previewReload(model, feature, open);
        if (edit) {
            const auto file = model.fileId;
            auto& document = edit();
            if (document.fileId() != file) throw Error("The board part changed on disk. Rebuild the assembly first.");
            board::applyBoard(document, next, feature);
        }
        return next->link->messages;
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
}

PyPart boardDocument(const PyAssembly& a, const QUuid& component) {
    auto& assembly = a.assembly();
    const auto* c = assembly.model().component(component);
    if (!c || !c->part || c->assembly) throw Error("Choose a board component.");
    try {
        board::linkedBoard(*c->part);
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
    const auto path = c->file;
    QString error;
    auto* part = qobject_cast<doc::Document*>(host().open(path, &error));
    if (!part) fail(error);
    assembly.watchPart(*part);
    return PyPart{{part}};
}

void defineBoardReload(py::class_<PyFeature>& feature) {
    feature.def("changes", [](const PyFeature& f) {
        f.get();
        return boardChanges(f.part.part().model(), f.id);
    }, "Review a linked board's changes and lost references without changing the part.")
    .def("reload", [](const PyFeature& f) {
        f.get();
        return boardChanges(f.part.part().model(), f.id, [&]() -> doc::Document& { return f.part.part(); });
    }, "Read the board file again as one undoable part edit and return the changes.")
    .def_property_readonly("board_parts", [](const PyFeature& f) {
        f.get();
        return boardParts(f.part.part().model(), f.id);
    }, "Board placements with reference, guessed, value, kind, at, angle, bottom, height, model and (number, net) pins.")
    .def_property_readonly("board_status", [](const PyFeature& f) {
        const auto& entry = f.get();
        return entry.board ? u8(board::sourceStatus(*entry.board)) : std::string{};
    }, "A missing or newer board file, empty if there is no warning.")
    .def_property_readonly("board_messages", [](const PyFeature& f) {
        const auto& board = f.get().board;
        return board && board->link ? board->link->messages : std::vector<std::string>{};
    }, "The most recent board reload's list of changes.")
    .def_property_readonly("board_places", [](const PyFeature& f) {
        py::list out;
        if (auto fit = f.get().boardFit) {
            for (const auto& p : fit->places) {
                py::dict row;
                row["name"] = p.label;
                row["at"] = py::make_tuple(p.at[0], p.at[1], p.at[2]);
                row["missing"] = p.missing;
                out.append(row);
            }
        }
        return out;
    }, "Connector centres or boss tops in housing coordinates (mm), including missing references.");
}

static PyFeature housingFit(const PyPart& part, py::object board, const std::vector<std::string>& places,
                            doc::BoardFit fit, const std::optional<PyFace>& wall, std::optional<PyFeature> replace,
                            std::optional<doc::PlasticParams> sizes = {}) {
    std::vector<doc::ExternalReference::Step> inside;
    auto source = routeComponent(board, inside);
    if (!source || !inside.empty()) throw Error("Choose a board component of the assembly itself.");
    auto& assembly = source->first.assembly();
    doc::Feature f;
    f.type = sizes ? doc::FeatureType::Plastic : doc::FeatureType::Openings;
    if (sizes) f.plastic = *sizes;
    if (replace) {
        if (!(replace->part == part) || !replace->get().boardFit || replace->get().type != f.type)
            throw Error("Choose a matching feature of this housing.");
        f.id = replace->id;
        f.plastic.face = replace->get().plastic.face;
    }
    if (wall) {
        if (!(wall->document == part)) throw Error("Pick a wall of the housing part.");
        f.plastic.face = wall->ref;
    }
    for (const auto& name : places) fit.places.emplace_back().label = name;
    f.boardFit = std::make_shared<doc::BoardFit>(std::move(fit));
    auto& d = part.part();
    assembly.watchPart(d);
    const auto why = board::fitHousing(d, assembly.model(), source->second, {}, f, bool(replace));
    if (!why.isEmpty()) fail(why);
    return {part, f.id};
}

void defineBoardShape(py::class_<PyPart, PyDocument>& cls,
                      PyFeature (*add)(const PyPart&, doc::Feature, const std::string&)) {
    using namespace py::literals;
    cls.def("openings", [](const PyPart& p, py::object source, std::vector<std::string> connectors,
                            const PyFace& wall, py::object clearance, std::string shape, py::object radius,
                            py::object step, py::object chamfer, std::string direction, bool keep,
                            std::optional<PyFeature> replace) {
        doc::BoardFit fit;
        auto units = p.part().units();
        fit.clearance = lengthOf(clearance, units);
        fit.radius = lengthOf(radius, units);
        fit.step = lengthOf(step, units);
        fit.chamfer = lengthOf(chamfer, units);
        fit.keepMissing = keep;
        if (shape == "round") fit.profile = doc::BoardFit::Profile::Round;
        else if (shape == "outline") fit.profile = doc::BoardFit::Profile::Outline;
        else if (shape != "rectangle") throw Error("Choose rectangle, round or outline.");
        if (direction != "auto") {
            auto axis = q(direction).toUpper();
            int sign = axis.startsWith('-') ? -1 : 1;
            if (axis.startsWith('-') || axis.startsWith('+')) axis.remove(0, 1);
            if (axis.size() != 1 || !QStringLiteral("XYZ").contains(axis))
                throw Error("Choose auto or a signed connector axis X, Y or Z.");
            fit.direction = sign * (int(QStringLiteral("XYZ").indexOf(axis)) + 1);
        }
        return housingFit(p, source, connectors, fit, wall, replace);
    }, "board"_a, "connectors"_a, py::kw_only(), "wall"_a, "clearance"_a = 0.3, "shape"_a = "rectangle",
       "radius"_a = 0., "step"_a = 0., "chamfer"_a = 0., "direction"_a = "auto", "keep_missing"_a = true,
       "replace"_a = py::none(),
       "Cut a housing wall for board component references. Pick the outside face. Use rectangle, round "
       "(around the projected profile) or outline. Auto uses the local axis nearest the wall normal. "
       "Give the corner radius for rectangles and an optional equal-width outside step or chamfer. "
       "Pass replace to revise the list. Check feature.message for missing or short connectors.")
    .def("bosses_on", [](const PyPart& p, py::object source, std::vector<std::string> holes, std::optional<PyFace> base,
                           py::object diameter, std::string size, bool keep, std::optional<PyFeature> replace) {
        doc::PlasticParams boss;
        boss.kind = doc::PlasticKind::Boss;
        boss.diameter = lengthOf(diameter, p.part().units());
        boss.size = q(size);
        doc::BoardFit fit;
        fit.keepMissing = keep;
        return housingFit(p, source, holes, fit, base, replace, boss);
    }, "board"_a, "holes"_a = py::tuple(), py::kw_only(), "base"_a = py::none(), "diameter"_a = 8.,
       "size"_a = "M3", "keep_missing"_a = false, "replace"_a = py::none(),
       "Add mounting bosses up to the board underside at named holes (default all fixing holes). "
       "Omit base for the nearest parallel support below the first hole. Check the trial diameter and screw size.");
    cls.def("board_from_file", [add](const PyPart& part, const py::object& path, bool parts, double minimum,
                                    bool bottom, const py::dict& heights, const py::object& models, double height,
                                    bool vias, int plate) {
        doc::Feature f;
        f.type = doc::FeatureType::Board;
        f.board = importBoard(path, parts, minimum, bottom, heights, models, height, vias, plate);
        return add(part, std::move(f), "");
    }, "path"_a, py::kw_only(), "parts"_a=true, "minimum_height"_a=0., "bottom_up"_a=false,
       "heights"_a=py::dict(), "models"_a=py::none(), "height"_a=2., "vias"_a=false,
       "plate"_a=0,
       "Read an open board file or STEP board into a linked feature. For STEP, plate=0 detects the plate or "
       "reports the candidate solid numbers. Pass one to choose it. Check board_parts for guessed references. "
       "Set parts=False for the plate alone. For an open board file give a STEP models folder "
       "and estimated box heights in mm by footprint kind. height is the fallback estimate. "
       "vias=True drills them too.");
    cls.def("board", [add](const PyPart& part, const py::sequence& outline, py::object thickness,
                           const py::sequence& holes, const py::sequence& placements, const py::sequence& cutouts,
                           const py::sequence& areas, const py::dict& models, const std::optional<PyFeature>& replace,
                           const std::string& name) {
        Input input{part.get().units()};
        auto board = std::make_shared<BoardShape>();
        try {
            board->thickness = input.length(thickness);
            board->outline = input.loop(outline);
            for (auto loop : cutouts) board->cutouts.push_back(input.loop(loop));
            for (auto item : holes) {
                const auto v = item.cast<py::sequence>();
                if (v.size() != 4 && v.size() != 5) throw Error("Give a hole as (name, x, y, diameter[, plated]).");
                board->holes.push_back({v[0].cast<std::string>(), {input.length(v[1]), input.length(v[2])},
                                        input.length(v[3]), v.size() == 5 && v[4].cast<bool>()});
            }
            for (auto item : placements) board->placements.push_back(input.placement(item.cast<py::dict>()));
            for (auto item : areas) {
                const auto d = item.cast<py::dict>();
                if (!d.contains("boundary")) throw Error("Give the boundary of each board area.");
                auto& a = board->areas.emplace_back();
                a.boundary = input.loop(d["boundary"]);
                if (d.contains("bottom")) a.bottom = d["bottom"].cast<bool>();
                if (d.contains("height")) a.height = input.length(d["height"]);
            }
            for (const auto& [key, body] : models) {
                const auto id = key.cast<std::string>();
                if (id.empty()) throw Error("Give each board model a name.");
                board->models.emplace(id, body.cast<PyBody>().get().shape);
            }
        } catch (const py::cast_error&) {
            throw Error("Check the board point, hole, placement and model values.");
        }
        if (!replace) {
            doc::Feature f;
            f.type = doc::FeatureType::Board;
            f.board = std::move(board);
            return add(part, std::move(f), name);
        }
        if (!(replace->part == part) || replace->get().type != doc::FeatureType::Board) {
            throw Error("Choose a Board feature from this part.");
        }
        if (!name.empty()) throw Error("Omit the name when replacing board data.");
        const auto id = replace->id;
        part.part().transact(QStringLiteral("Replace board"), [&](doc::PartModel& m) {
            m.feature(id)->board = board;
            return true;
        }, [&](const doc::PartModel& m) {
            const auto* built = m.feature(id);
            if (built->state == doc::FeatureState::Error) fail(built->message);
            if (built->state != doc::FeatureState::Ok && built->state != doc::FeatureState::Warning) {
                throw Error("Unsuppress the board and roll forward before replacing it.");
            }
            return true;
        });
        return *replace;
    }, "outline"_a, "thickness"_a, py::kw_only(), "holes"_a = py::tuple(), "placements"_a = py::tuple(),
       "cutouts"_a = py::tuple(), "areas"_a = py::tuple(), "models"_a = py::dict(), "replace"_a = py::none(),
       "name"_a = "",
       "Make a Board feature in millimetres, or update one with replace=feature. Give the outline and each "
       "cut-out as a closed walk of (edge_id, x, y) starts. Append a point (x, y) on an arc to its start. "
       "Keep edge ids unique across walks. Holes are (name, x, y, diameter[, plated]). Each placement is a "
       "dict with reference, at=(x,y), box=((xmin,ymin),(xmax,ymax)) and height. Optional keys are value, "
       "angle in degrees, bottom, pins=[(number, signal, (x,y))] and body, a key in models mapping names "
       "to local solid bodies in place of boxes. An area has a boundary walk, optional bottom and optional "
       "height for a height limit. Omit height for a keep-out.");
}

} // namespace bl::python
