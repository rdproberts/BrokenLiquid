#include "python/Api.h"
#include "python/WriteCheck.h"
#include "core/Paths.h"

#include <nlohmann/json.hpp>

namespace bl::python {
namespace {
using namespace py::literals;
using nlohmann::json;

py::object toPython(const json& j) {
    return py::module_::import("json").attr("loads")(j.dump());
}

json fromPython(const py::object& obj) {
    try {
        auto text = py::module_::import("json").attr("dumps")(obj, "allow_nan"_a = false);
        return json::parse(text.cast<std::string>());
    } catch (const std::exception&) {
        throw Error("Use finite numbers, text, lists and dictionaries for rendering settings.");
    }
}

const doc::Scene& scene(const PyDocument& d) {
    if (auto* part = qobject_cast<doc::Document*>(&d.get())) {
        return part->model().scene;
    }
    if (auto* a = qobject_cast<assembly::AssemblyDocument*>(&d.get())) {
        return a->model().scene;
    }
    throw Error("Choose a part or assembly to render.");
}

void apply(const PyDocument& d, const doc::Scene& value) {
    if (const auto why = doc::validate(value); !why.isEmpty()) {
        fail(why);
    }
    const auto change = [&](auto& m) {
        m.scene = value;
        return true;
    };
    if (auto* part = qobject_cast<doc::Document*>(&d.get())) {
        part->transact(QStringLiteral("Rendering"), change);
    } else if (auto* a = qobject_cast<assembly::AssemblyDocument*>(&d.get())) {
        a->transact(QStringLiteral("Rendering"), change);
    }
}

doc::Appearance finish(const py::object& value) {
    if (py::isinstance<py::str>(value)) {
        const auto library = doc::appearanceLibrary();
        const auto name = q(value.cast<std::string>());
        if (!library.contains(name)) {
            throw Error("Unknown appearance. See appearance_presets().");
        }
        return library.value(name);
    }
    try {
        const auto j = fromPython(value);
        const auto keys = doc::appearanceJson({});
        if (!j.is_object()) {
            throw Error("Choose a preset name or a dictionary of appearance settings.");
        }
        for (const auto& [key, item] : j.items()) {
            if (!keys.contains(key)) {
                throw Error("Unknown appearance setting " + key + ".");
            }
        }
        return doc::appearanceFrom(j);
    } catch (const std::exception& e) {
        throw Error(e.what());
    }
}

std::pair<QUuid, kernel::FaceRef> targetOf(const PyPart& part, const py::object& target) {
    if (target.is_none()) {
        return {};
    }
    if (py::isinstance<PyBody>(target)) {
        const auto body = target.cast<PyBody>();
        if (body.part == part) {
            body.get();
            return {body.id, {}};
        }
    } else if (py::isinstance<PyFace>(target)) {
        const auto face = target.cast<PyFace>();
        const auto* body = part.part().model().body(face.owner);
        if (face.document == part && body &&
            kernel::resolve({&body->named}, face.ref).status != kernel::RefStatus::Missing) {
            return {face.owner, face.ref};
        }
    }
    throw Error("Choose a body or face of this part, or omit target for the whole part.");
}

} // namespace

void defineAppearances(py::class_<PyPart, PyDocument>& part) {
    part.def("set_appearance", [](const PyPart& p, const py::object& value, const py::object& target) {
        const auto [body, face] = targetOf(p, target);
        auto next = scene(p);
        next.paint(body, face, value.is_none() ? std::nullopt : std::optional(finish(value)));
        apply(p, next);
    }, "value"_a, "target"_a = py::none(),
       "Apply a preset name or a dict of color (#rrggbb), metalness, roughness, transparency, refraction "
       "and emission to the part, a body or a face. None clears the override.")
    .def("appearance", [](const PyPart& p, const py::object& target) -> py::object {
        const auto [body, face] = targetOf(p, target);
        const auto* a = scene(p).appearance(body, face);
        return a ? toPython(doc::appearanceJson(*a)) : py::none();
    }, "target"_a = py::none(), "The appearance assigned here, or None if inherited.");
}

void defineRendering(py::module_& m, py::class_<PyDocument>& document) {
    m.def("appearance_presets", [] {
        py::dict result;
        const auto library = doc::appearanceLibrary();
        for (auto it = library.cbegin(); it != library.cend(); ++it) {
            result[py::str(u8(it.key()))] = toPython(doc::appearanceJson(it.value()));
        }
        return result;
    }, "Built-in and user appearances by name.");
    m.def("save_appearance", [](const std::string& name, const py::object& value) {
        WriteCheck::confirm(QObject::tr("Save appearance in %1").arg(
            QString::fromStdWString((paths::configDir() / "appearances.json").wstring())));
        const auto why = doc::saveAppearance(q(name), finish(value));
        if (!why.isEmpty()) {
            fail(why);
        }
    }, "name"_a, "value"_a, "Save a named appearance in the local preset library.");
    document.def_property("scene", [](const PyDocument& d) {
        auto j = doc::sceneJson(scene(d));
        j.erase("finishes");
        return toPython(j);
    }, [](const PyDocument& d, const py::dict& values) {
        auto j = doc::sceneJson(scene(d));
        const auto patch = fromPython(values);
        for (const auto& [key, value] : patch.items()) {
            if (!j.contains(key) || key == "finishes") {
                throw Error("Unknown scene setting " + key + ".");
            }
            j[key] = value;
        }
        try {
            apply(d, doc::sceneFrom(j));
        } catch (const std::exception& e) {
            throw Error(e.what());
        }
    }, "Part or assembly settings. Assign any of environment (engineering, studio, outdoor, dark), ground, "
       "lights (list of dicts with type, color, position, direction, intensity and angle), cameras (name, eye, "
       "target, up, perspective, fov and scale) and camera (active name). Angles in degrees, positions in mm.")
    .def("render", [](const PyDocument& d, const py::object& path, int width, int height, int samples, bool transparent,
                      const std::string& fit) {
        scene(d);
        if (fit != "view" && fit != "model" && fit != "crop") {
            throw Error("fit is \"view\", \"model\" or \"crop\", not '" + fit + "'.");
        }
        const doc::ImageSettings settings{width, height, samples, transparent,
                                          fit == "model" ? doc::ImageFit::Model : fit == "crop" ? doc::ImageFit::Crop : doc::ImageFit::View};
        if (auto why = doc::validate(settings); !why.isEmpty()) {
            fail(why);
        }
        if (auto why = host().renderImage(d.get(), outputPath(path), settings); !why.isEmpty()) {
            fail(why);
        }
    }, "path"_a, "width"_a = 1920, "height"_a = 1080, "samples"_a = 64, "transparent"_a = false,
       py::kw_only(), "fit"_a = "view",
       "Trace the current part or assembly view to PNG. Requires an open 3D window with ray tracing. An image of another shape "
       "than the window has all that the window shows (fit=\"view\"), the whole model from that side (\"model\"), or the "
       "window's height and what goes beside it (\"crop\").");
}

} // namespace bl::python
