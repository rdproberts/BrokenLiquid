#include "python/Api.h"

#include "doc/BoardShape.h"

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

void defineBoardShape(py::class_<PyPart, PyDocument>& cls,
                      PyFeature (*add)(const PyPart&, doc::Feature, const std::string&)) {
    using namespace py::literals;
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
