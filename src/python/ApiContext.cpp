#include "python/ApiContext.h"

#include "assembly/Context.h"
#include "board/AssemblyForm.h"

#include <QFileInfo>

namespace bl::python {
namespace {

using namespace py::literals;
using Link = doc::ExternalReference;

struct Edit {
    PyAssembly assembly;
    QUuid owner;
    PyPart part;
    bool finished = false;

    const assembly::Component& component() const {
        const auto* c = assembly.assembly().model().component(owner);
        if (finished || !c || !c->part || c->fileId != part.part().model().fileId) {
            throw Error("This edit has ended. Start Edit Part again.");
        }
        return *c;
    }

    void add(Link& link, bool extrude = false, bool cut = false, bool reverse = false) const {
        const auto& c = component();
        part.part().transact(QStringLiteral("External Reference"), [&](doc::PartModel& m) {
            if (extrude) {
                auto& f = m.features.emplace_back();
                f.type = doc::FeatureType::Extrude;
                f.extrude.sketch = link.feature;
                f.extrude.cut = cut;
                f.extrude.reverse = reverse;
                f.name = cut ? QStringLiteral("ExtrudeCut%1").arg(++m.cutCount)
                             : QStringLiteral("Extrude%1").arg(++m.extrudeCount);
                link.feature = f.id;
            }
            const auto why = assembly::addReference(assembly.assembly().model(), c, m, link);
            if (!why.isEmpty()) {
                fail(why);
            }
            return true;
        }, [&](const doc::PartModel& m) {
            const auto* f = m.feature(link.feature);
            if (!f || f->state == doc::FeatureState::Error) {
                fail(f ? f->message : QStringLiteral("The referenced feature is missing."));
            }
            return true;
        });
    }
};

Link projection(const Edit& e, const py::object& what, const py::object& offset) {
    const bool whole = py::isinstance<PyFace>(what);
    const auto edges = whole ? std::vector<PyEdge>{} : what.cast<std::vector<PyEdge>>();
    if (edges.empty() && !whole) {
        throw Error("Choose a sketch in the edited part and one or more edges, or a face, from another component.");
    }
    Link r;
    r.kind = Link::Kind::Projection;
    if (whole) {
        const auto face = what.cast<PyFace>();
        if (face.document != e.assembly) {
            throw Error("Pick a face of a component of this assembly.");
        }
        r.source = face.owner;
        r.face = face.ref;
    } else {
        r.source = edges.front().owner;
    }
    for (const auto& edge : edges) {
        if (edge.document != e.assembly || edge.owner != r.source) {
            throw Error("Pick edges from one component of this assembly.");
        }
        r.edges.push_back(edge.ref());
    }
    r.offset = lengthOf(offset, e.part.part().units());
    return r;
}

Edit editPart(const PyAssembly& a, const QUuid& id, bool outline = false) {
    auto& document = a.assembly();
    const auto* c = document.model().component(id);
    if (!c || !c->part || c->assembly || c->isCopy()) {
        throw Error("Choose a part component to edit.");
    }
    if (outline != bool(assembly::partReaderFor(c->file))) {
        throw Error(outline ? "Choose a circuit board component." : "This component is a circuit board. Use edit_board().");
    }
    const auto path = c->file;
    QString error;
    auto* opened = host().open(path, &error);
    auto* card = qobject_cast<board::BoardDocument*>(opened);
    auto* part = card ? &board::assemblyForm(*card) : qobject_cast<doc::Document*>(opened);
    if (!part) fail(error);
    for (auto* d : host().documents()) {
        board::watchEditor(document, d);
    }
    return {a, id, PyPart{{part}}};
}

void alter(const PyPart& part, const std::string& id, bool freeze, bool remove, bool all = false) {
    const auto key = QUuid::fromString(q(id));
    if (!all && key.isNull()) {
        throw Error("Use an id from external_references.");
    }
    part.part().transact(remove ? QStringLiteral("Break Reference") : QStringLiteral("Freeze Reference"),
        [&](doc::PartModel& m) {
            const assembly::AssemblyModel* context = nullptr;
            for (auto* d : host().documents()) {
                auto* a = qobject_cast<assembly::AssemblyDocument*>(d);
                if (a && a->usesFile(part.part().filePath())) {
                    context = &a->model();
                    break;
                }
            }
            const auto error = assembly::changeReference(m, key, freeze, remove, context);
            if (!error.isEmpty()) {
                fail(error);
            }
            return true;
        });
}

} // namespace

void definePartReferences(py::class_<PyPart, PyDocument>& cls) {
    cls.def_property_readonly("external_references", [](const PyPart& p) {
        py::list result;
        const auto& part = p.part().model();
        for (const auto& ref : part.external) {
            const auto* f = part.feature(ref.feature);
            py::dict item;
            item["id"] = u8(ref.id.toString(QUuid::WithoutBraces));
            item["feature"] = f ? u8(part.featureName(*f)) : std::string();
            item["component"] = u8(ref.component);
            py::list path;
            path.append(u8(ref.source.toString(QUuid::WithoutBraces)));
            for (const auto& step : ref.inside) {
                path.append(u8(step.component.toString(QUuid::WithoutBraces)));
            }
            item["path"] = path;
            item["geometry"] = u8(qobject_cast<board::FormDocument*>(&p.part()) ? board::follows(ref, part) : assembly::geometryName(ref));
            item["assembly"] = u8(ref.assembly.toString(QUuid::WithoutBraces));
            py::list curves;
            for (int id : ref.curves) {
                if (id) curves.append(id);
            }
            item["curves"] = curves;
            item["offset"] = ref.offset;
            item["state"] = u8(assembly::referenceState(ref));
            item["frozen"] = ref.frozen;
            result.append(item);
        }
        return result;
    }, "Links with id, feature, component, path of occurrence ids, assembly id, geometry, curve ids (curves), offset in mm, state and frozen.")
    .def("freeze_reference", [](const PyPart& p, const std::string& id, bool freeze) {
        alter(p, id, freeze, false);
    }, "id"_a, "freeze"_a = true, "Hold one link at its last geometry. Pass False to update again.")
    .def("freeze_all_references", [](const PyPart& p, bool freeze) {
        alter(p, {}, freeze, false, true);
    }, "freeze"_a = true, "Freeze all links or pass False to resume updates.")
    .def("break_reference", [](const PyPart& p, const std::string& id) {
        alter(p, id, false, true);
    }, "id"_a, "Keep the geometry and remove its link to the assembly.");
}

void defineContext(py::module_& m, py::class_<PyAssembly, PyDocument>& cls,
                   QUuid (*componentId)(const PyAssembly&, const py::object&), Support support) {
    py::class_<Edit> edit(m, "PartEdit", "A part being edited in assembly coordinates.");
    cls.def("edit_part", [componentId](const PyAssembly& a, const py::object& c) {
        return editPart(a, componentId(a, c));
    }, "component"_a, "Edit a component in place. The returned PartEdit holds the part and its assembly.")
    .def("edit_board", [componentId](const PyAssembly& a, const py::object& c) {
        return editPart(a, componentId(a, c), true);
    }, "component"_a, "Edit a board outline in this assembly. The PartEdit holds its form. Save the board to keep changes.")
    .def("new_part", [support](const PyAssembly& a, const py::object& path, const py::object& on) {
        QUuid id;
        const auto why = assembly::newContextPart(a.assembly(), outputPath(path), support(a, on), id);
        if (!why.isEmpty()) {
            fail(why);
        }
        return editPart(a, id);
    }, "path"_a, "on"_a, "Save and insert a new part with a sketch on a component face or plane. Return a PartEdit.");

    edit
        .def_readonly("part", &Edit::part, "The part document. Save it to keep changes on disk.")
        .def("sketch", [support](const Edit& e, const py::object& on) {
            auto ref = support(e.assembly, on);
            e.add(ref);
            return PySketch{e.part, ref.feature};
        }, "on"_a, "Follow a component face, plane, reference point or coordinate system with a sketch.")
        .def("project_outline", [](const Edit& e, const py::object& what, const py::object& offset, bool replace) {
            e.component();
            auto* form = qobject_cast<board::FormDocument*>(&e.part.part());
            if (!form) throw Error("Use edit_board() on a board component.");
            Link link = projection(e, what, offset);
            const auto why = board::projectOutline(form->board(), e.assembly.assembly().model(), e.owner, link, replace);
            if (!why.isEmpty()) fail(why);
            return PySketch{e.part, link.feature};
        }, "edges"_a, "offset"_a = 0, py::kw_only(), "replace"_a = false,
           "Link outline curves to a housing face or list of edges. Offset in mm. replace=True starts a new outline. "
           "Returns the sketch. Use part.external_references to freeze or break individual links.")
        .def("project", [](const Edit& e, const PySketch& sketch, const py::object& what, const py::object& offset) {
            if (sketch.part != e.part) throw Error("Choose a sketch in the edited part.");
            Link r = projection(e, what, offset);
            r.feature = sketch.id;
            if (auto* form = qobject_cast<board::FormDocument*>(&e.part.part())) {
                e.component();
                if (r.feature != form->board().design().form.outline) throw Error("Choose the outline sketch.");
                const auto why = board::projectOutline(form->board(), e.assembly.assembly().model(), e.owner, r, false);
                if (!why.isEmpty()) fail(why);
            } else {
                e.add(r);
            }
            std::vector<PyEntity> result;
            for (int id : r.curves) {
                result.push_back({sketch, id});
            }
            return result;
        }, "sketch"_a, "edges"_a, "offset"_a = 0, "Project component edges into a sketch, optionally offset in mm. Given a face instead of edges, all its edges, as they "
           "are from then on: a hole made in it later comes along, one that goes leaves the sketch.")
        .def("extrude", [support](const Edit& e, const PySketch& sketch, const PyFace& face, bool cut, bool reverse) {
            if (sketch.part != e.part) {
                throw Error("Choose a sketch in the edited part.");
            }
            auto r = support(e.assembly, py::cast(face));
            r.kind = Link::Kind::Limit;
            r.feature = sketch.id;
            e.add(r, true, cut, reverse);
            return PyFeature{e.part, r.feature};
        }, "sketch"_a, "up_to"_a, "cut"_a = false, "reverse"_a = false,
           "Extrude to a face on another component. Follow the face when it moves.")
        .def("finish", [](Edit& e) {
            e.component();
            e.assembly.assembly().reloadParts();
            e.finished = true;
            host().activate(e.assembly.assembly());
            return e.assembly;
        }, "Finish editing and refresh the assembly, which is the active document again. The part stays open; save it to keep "
           "its changes.");
}

} // namespace bl::python
