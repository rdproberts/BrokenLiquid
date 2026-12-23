#include "python/Api.h"

#include "doc/SheetRules.h"
#include "drawing/Output.h"

#include <QSaveFile>

#include <numbers>

namespace bl::python {
namespace {

using Kind = doc::SheetKind;
using namespace py::literals;

template <typename Type>
Type choice(const std::string& value, std::initializer_list<const char*> names) {
    int i = 0;
    std::string allowed;
    for (const auto* name : names) {
        if (value == name) {
            return static_cast<Type>(i);
        }
        allowed += (allowed.empty() ? "" : ", ") + std::string(name);
        ++i;
    }
    throw Error("Choose one of " + allowed + ".");
}

kernel::SheetRules rule(const PyPart& part, py::object thickness, py::object radius, double k,
                        const std::string& relief, py::object width, py::object depth) {
    const auto u = part.get().units();
    kernel::SheetRules r;
    r.thickness = lengthOf(thickness, u);
    r.radius = lengthOf(radius, u);
    r.kFactor = k;
    r.relief = choice<kernel::SheetRelief>(relief, {"rectangle", "round", "tear"});
    r.reliefWidth = width.is_none() ? r.thickness : lengthOf(width, u);
    r.reliefDepth = depth.is_none() ? r.thickness + r.radius : lengthOf(depth, u);
    return r;
}

doc::Feature sheet(const PyPart& part, Kind kind, const PySketch* sketch = nullptr) {
    doc::Feature f;
    f.type = doc::FeatureType::SheetMetal;
    f.sheet.kind = kind;
    if (sketch) {
        if (!(part == sketch->part)) {
            throw Error("Choose a sketch from this part.");
        }
        f.sheet.sketch = sketch->get().id;
    }
    return f;
}

void pickEdges(const PyPart& part, doc::SheetParams& p, const py::object& edges) {
    const auto picks = py::isinstance<PyEdge>(edges) ? std::vector{edges.cast<PyEdge>()}
                                                     : edges.cast<std::vector<PyEdge>>();
    for (const auto& edge : picks) {
        if (!(part == edge.document)) {
            throw Error("Choose edges from this part.");
        }
        p.edges.push_back(edge.ref());
    }
}

void fixedFace(const PyPart& part, doc::SheetParams& p, const py::object& face) {
    if (!face.is_none()) {
        if (!py::isinstance<PyFace>(face) || !(part == face.cast<PyFace>().document)) {
            throw Error("Choose a fixed face of this part.");
        }
        p.fixed = face.cast<PyFace>().ref;
    }
}

const kernel::FlatPattern& flatOf(const PyPart& part) {
    const auto& flat = part.part().model().flat;
    if (!flat) {
        throw Error("Make a flat pattern first.");
    }
    return *flat;
}

std::vector<doc::SheetPreset> presets() {
    try {
        return doc::sheetPresets();
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
}

} // namespace

void defineSheetMetal(py::class_<PyPart, PyDocument>& cls,
                      PyFeature (*add)(const PyPart&, doc::Feature, const std::string&)) {
    using namespace py::literals;
    cls.def("base_flange",
        [add](const PyPart& part, const PySketch& profile, py::object thickness, const py::object& radius,
              const std::optional<double>& k, const std::string& material, py::object depth, const std::string& side,
              const std::string& relief, py::object width, py::object reliefDepth, const std::string& name) {
            auto f = sheet(part, Kind::Base, &profile);
            auto& p = f.sheet;
            const auto u = part.get().units();
            p.rules = rule(part, thickness, radius.is_none() ? py::object(py::float_(1.0)) : radius, k.value_or(0.42),
                           relief.empty() ? "rectangle" : relief, width, reliefDepth);
            if (!material.empty()) {
                bool found = false;
                for (const auto& preset : presets()) {
                    if (preset.material.compare(q(material), Qt::CaseInsensitive) == 0 &&
                        std::abs(preset.rules.thickness - p.rules.thickness) < 1e-7) {
                        // What is given goes before the preset.
                        const kernel::SheetRules given = p.rules;
                        p.rules = preset.rules;
                        p.rules.radius = radius.is_none() ? p.rules.radius : given.radius;
                        p.rules.kFactor = k.value_or(p.rules.kFactor);
                        p.rules.relief = relief.empty() ? p.rules.relief : given.relief;
                        p.rules.reliefWidth = width.is_none() ? p.rules.reliefWidth : lengthOf(width, u);
                        p.rules.reliefDepth = reliefDepth.is_none() ? p.rules.reliefDepth : lengthOf(reliefDepth, u);
                        found = true;
                    }
                }
                if (!found) {
                    throw Error("Choose a material and thickness from sheet_rules().");
                }
            }
            p.depth = lengthOf(depth, part.get().units());
            const int placement = choice<int>(side, {"outside", "inside", "centre"});
            p.reverse = placement == 1;
            p.centred = placement == 2;
            return add(part, f, name);
        }, "sketch"_a, "thickness"_a = 1., "radius"_a = py::none(), py::kw_only(), "k_factor"_a = py::none(),
        "material"_a = "", "depth"_a = 20., "side"_a = "outside", "relief"_a = "",
        "relief_width"_a = py::none(), "relief_depth"_a = py::none(), "name"_a = "",
        "Create the sheet from a closed outline or extrude an open profile by depth. Side is outside, "
        "inside or centre. A material and thickness select a preset from sheet_rules(); a radius, K-factor or relief "
        "given with them goes before it. Without a preset the radius is 1 mm, the K-factor 0.42 and the relief a rectangle.")
    .def("edge_flange",
        [add](const PyPart& part, const py::object& edges, py::object length, py::object angle,
              const std::string& position, py::object radius, bool reverse, py::object start,
              py::object end, py::object gap, const std::string& name) {
            auto f = sheet(part, Kind::Edge);
            auto& p = f.sheet;
            const auto u = part.get().units();
            pickEdges(part, p, edges);
            p.length = lengthOf(length, u);
            p.angle = degreesOf(angle);
            p.position = choice<kernel::FlangePosition>(position, {"inside", "outside", "bend_outside"});
            p.radius = lengthOf(radius, u);
            p.reverse = reverse;
            p.start = lengthOf(start, u);
            p.end = lengthOf(end, u);
            p.gap = lengthOf(gap, u);
            return add(part, f, name);
        }, "edges"_a, "length"_a, "angle"_a = 90., py::kw_only(), "position"_a = "bend_outside",
        "radius"_a = 0., "reverse"_a = false, "start"_a = 0., "end"_a = 0., "gap"_a = .5, "name"_a = "",
        "Bend one or more edges and add a straight length. Use inside, outside or bend_outside. "
        "Zero radius follows the base rules. Start and end offsets leave reliefs.")
    .def("mitre_flange",
        [add](const PyPart& part, const PySketch& profile, const py::object& edges, py::object gap,
              py::object radius, bool reverse, const std::string& name) {
            auto f = sheet(part, Kind::Mitre, &profile);
            pickEdges(part, f.sheet, edges);
            f.sheet.gap = lengthOf(gap, part.get().units());
            f.sheet.radius = lengthOf(radius, part.get().units());
            f.sheet.reverse = reverse;
            return add(part, f, name);
        }, "profile"_a, "edges"_a, py::kw_only(), "gap"_a = .5, "radius"_a = 0., "reverse"_a = false,
        "name"_a = "", "Carry straight sketch legs along adjoining edges, mitring the corners. "
        "Sketch X points out from the edge, Y towards the selected skin.")
    .def("tab", [add](const PyPart& part, const PySketch& sk, bool reverse, const std::string& name) {
        auto f = sheet(part, Kind::Tab, &sk);
        f.sheet.reverse = reverse;
        return add(part, f, name);
    }, "sketch"_a, py::kw_only(), "reverse"_a = false, "name"_a = "",
       "Join a closed outline to the sheet, one thickness along the sketch normal or its reverse.")
    .def("sketched_bend",
        [add](const PyPart& part, const PySketch& line, py::object angle, bool other, bool reverse,
              py::object radius, const std::string& name) {
            auto f = sheet(part, Kind::Bend, &line);
            f.sheet.angle = degreesOf(angle);
            f.sheet.fixedOther = other;
            f.sheet.reverse = reverse;
            f.sheet.radius = lengthOf(radius, part.get().units());
            return add(part, f, name);
        }, "line"_a, "angle"_a, py::kw_only(), "fixed_other"_a = false, "reverse"_a = false, "radius"_a = 0.,
        "name"_a = "", "Bend across a straight sketch line. Set fixed_other to keep the opposite side fixed.")
    .def("jog",
        [add](const PyPart& part, const PySketch& line, py::object height, py::object angle,
              bool other, bool reverse, py::object radius, const std::string& name) {
            auto f = sheet(part, Kind::Jog, &line);
            f.sheet.angle = degreesOf(angle);
            f.sheet.height = lengthOf(height, part.get().units());
            f.sheet.fixedOther = other;
            f.sheet.reverse = reverse;
            f.sheet.radius = lengthOf(radius, part.get().units());
            return add(part, f, name);
        }, "line"_a, "height"_a, "angle"_a = 90., py::kw_only(), "fixed_other"_a = false, "reverse"_a = false,
        "radius"_a = 0., "name"_a = "", "Offset the sheet by height with two opposite bends along a sketch line.")
    .def("hem",
        [add](const PyPart& part, const py::object& edges, py::object length, const std::string& kind,
              py::object angle, py::object radius, bool reverse, py::object gap, const std::string& name) {
            auto f = sheet(part, Kind::Hem);
            auto& p = f.sheet;
            const auto u = part.get().units();
            pickEdges(part, p, edges);
            p.hem = choice<kernel::HemType>(kind, {"closed", "open", "teardrop", "rolled"});
            if (!angle.is_none() && p.hem != kernel::HemType::Rolled) {
                throw Error("Only a rolled hem has an angle.");
            }
            if (!radius.is_none() && p.hem == kernel::HemType::Closed) {
                throw Error("A closed hem lies flat on the sheet: it has no radius.");
            }
            if (!gap.is_none() && (p.hem == kernel::HemType::Closed || p.hem == kernel::HemType::Rolled)) {
                throw Error("A gap is for an open hem or the tip of a teardrop.");
            }
            if (!gap.is_none() && !radius.is_none() && p.hem == kernel::HemType::Open) {
                throw Error("The gap of an open hem is twice its radius: give one of the two.");
            }
            p.length = lengthOf(length, u);
            p.gap = gap.is_none() ? .5 : lengthOf(gap, u);
            p.angle = angle.is_none() ? 270. : degreesOf(angle);
            p.radius = radius.is_none() ? 0. : lengthOf(radius, u);
            if (p.hem == kernel::HemType::Open && !gap.is_none()) {
                if (!(p.gap > 0)) {
                    throw Error("Give the open hem a gap above zero, or make a closed one.");
                }
                p.radius = .5 * p.gap;
                p.gap = .5;
            }
            p.reverse = reverse;
            return add(part, f, name);
        }, "edges"_a, "length"_a = 6., py::kw_only(), "kind"_a = "open", "angle"_a = py::none(),
        "radius"_a = py::none(), "reverse"_a = false, "gap"_a = py::none(), "name"_a = "",
        "Turn back free edges. An open hem leaves a gap between the two layers (twice the bend radius), a closed "
        "one lies flat, a teardrop leaves a gap at its tip (0.5 mm) and a rolled one turns by an angle (270 degrees).")
    .def("sheet_corner",
        [add](const PyPart& part, const py::object& edges, const std::string& kind, py::object gap,
              const std::string& name) {
            auto f = sheet(part, Kind::Corner);
            pickEdges(part, f.sheet, edges);
            f.sheet.corner = choice<kernel::CornerType>(kind, {"open", "butt_first", "butt_second", "overlap"});
            f.sheet.gap = lengthOf(gap, part.get().units());
            return add(part, f, name);
        }, "edges"_a, "kind"_a = "open", "gap"_a = .5, py::kw_only(), "name"_a = "",
        "Trim or extend two free wall ends for an open, butt_first, butt_second or overlap corner.")
    .def("flat_pattern", [add](const PyPart& part, const py::object& fixed, const py::object& grain,
                               const std::string& name) {
        auto f = sheet(part, Kind::Flat);
        fixedFace(part, f.sheet, fixed);
        f.sheet.grain = degreesOf(grain);
        return add(part, f, name);
    }, "fixed"_a = py::none(), py::kw_only(), "grain"_a = 0., "name"_a = "",
       "Develop a blank without changing the folded body. Hold a planar face or the largest flat face. "
       "Grain is in degrees from the blank's X direction.")
    .def("unfold", [add](const PyPart& part, const std::vector<int>& bends, const py::object& fixed,
                         const std::string& name) {
        auto f = sheet(part, Kind::Unfold);
        fixedFace(part, f.sheet, fixed);
        const auto& list = part.part().model().bends;
        for (int index : bends) {
            if (index < 1 || index > int(list.size())) {
                throw Error("Choose bend numbers from sheet_bends(), starting at 1.");
            }
            f.sheet.bends.push_back(list[static_cast<size_t>(index - 1)].inner);
        }
        return add(part, f, name);
    }, "bends"_a = std::vector<int>{}, py::kw_only(), "fixed"_a = py::none(), "name"_a = "",
       "Open numbered bends to work on the sheet. The default opens all bends.")
    .def("fold", [add](const PyPart& part, const std::string& name) {
        return add(part, sheet(part, Kind::Fold), name);
    }, py::kw_only(), "name"_a = "", "Restore the open bends, carrying cuts back around them.")
    .def("convert_sheet", [add](const PyPart& part, const py::object& fixed, const py::object& rips,
                                const py::object& thickness, const py::object& radius, double k,
                                const py::object& gap, const std::string& name) {
        auto f = sheet(part, Kind::Convert);
        fixedFace(part, f.sheet, fixed);
        if (!rips.is_none()) {
            pickEdges(part, f.sheet, rips);
        }
        f.sheet.rules = rule(part, thickness, radius, k, "rectangle", py::none(), py::none());
        f.sheet.gap = lengthOf(gap, part.get().units());
        return add(part, f, name);
    }, "fixed"_a, "rips"_a = py::none(), py::kw_only(), "thickness"_a = 1., "radius"_a = 1.,
       "k_factor"_a = .42, "gap"_a = .5, "name"_a = "",
       "Convert a uniform thin solid. Pick a flat base and the square wall corners to rip.")
    .def("export_flat", [](const PyPart& part, const py::object& path) {
        const auto bytes = drawing::dxfOf(flatOf(part));
        QSaveFile file(outputPath(path));
        if (bytes.isEmpty() || !file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() ||
            !file.commit()) {
            throw Error("The flat DXF could not be written. Check the sheet and destination.");
        }
    }, "path"_a, "Write a full-size DXF in mm on OUTLINE, BEND_UP, BEND_DOWN and GRAIN layers.")
    .def("bend_table", [](const PyPart& part) {
        py::list rows;
        int index = 0;
        for (const auto& line : flatOf(part).lines) {
            const auto& b = line.bend;
            rows.append(py::dict("number"_a = ++index, "direction"_a = (line.up ? "up" : "down"),
                                 "angle"_a = b.angle * 180 / std::numbers::pi, "radius"_a = b.radius,
                                 "k_factor"_a = b.kFactor, "allowance"_a = b.allowance(),
                                 "start"_a = tupleOf(line.a.XYZ()), "end"_a = tupleOf(line.b.XYZ())));
        }
        return rows;
    }, "Rows of the flat pattern's bend table in degrees and mm, with model-space bend lines.")
    .def("sheet_bends", [](const PyPart& part) {
        py::list result;
        for (const auto& b : part.part().model().bends) {
            result.append(py::dict("inner"_a = b.inner.name, "outer"_a = b.outer.name,
                "origin"_a = tupleOf(b.axis.Location().XYZ()), "axis"_a = tupleOf(b.axis.Direction().XYZ()),
                "start"_a = tupleOf(b.start.XYZ()), "angle"_a = b.angle * 180 / std::numbers::pi,
                "radius"_a = b.radius, "thickness"_a = b.thickness, "k_factor"_a = b.kFactor,
                "allowance"_a = b.allowance()));
        }
        return result;
    }, "Current bend face names, axes, angles in degrees, dimensions in mm and K-factors.")
    .def("sheet_rules", [](const PyPart&) {
        py::list result;
        for (const auto& preset : presets()) {
            const auto& r = preset.rules;
            const char* relief[] = {"rectangle", "round", "tear"};
            result.append(py::dict("material"_a = u8(preset.material), "thickness"_a = r.thickness,
                "radius"_a = r.radius, "k_factor"_a = r.kFactor, "relief"_a = relief[static_cast<int>(r.relief)],
                "relief_width"_a = r.reliefWidth, "relief_depth"_a = r.reliefDepth, "user"_a = preset.user));
        }
        return result;
    }, "Built-in and user rules by material and thickness; user is True for those add_sheet_rule() added.")
    .def("add_sheet_rule",
        [](const PyPart& part, const std::string& material, py::object thickness, py::object radius,
           double k, const std::string& relief, py::object width, py::object depth, bool replace) {
            const auto r = rule(part, thickness, radius, k, relief, width, depth);
            try {
                doc::saveSheetPreset({q(material), r}, replace);
            } catch (const std::exception& e) {
                throw Error(e.what());
            }
        }, "material"_a, "thickness"_a, "radius"_a, "k_factor"_a, py::kw_only(),
        "relief"_a = "rectangle", "relief_width"_a = py::none(), "relief_depth"_a = py::none(), "replace"_a = false,
        "Save a local material rule with rectangle, round or tear relief for future parts. replace=True changes the one "
        "there is for that material and thickness.")
    .def("remove_sheet_rule", [](const PyPart& part, const std::string& material, const py::object& thickness) {
        bool gone = false;
        try {
            gone = doc::removeSheetPreset(q(material), lengthOf(thickness, part.get().units()));
        } catch (const std::exception& e) {
            throw Error(e.what());
        }
        if (!gone) {
            throw Error("There is no user rule for that material and thickness. Built-in rules stay.");
        }
    }, "material"_a, "thickness"_a, "Remove a rule add_sheet_rule() saved. Parts made with it keep their sizes.");
}

} // namespace bl::python
