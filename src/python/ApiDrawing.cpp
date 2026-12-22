#include "python/Api.h"

#include "drawing/AutoDimension.h"
#include "drawing/AutoDrawing.h"
#include "drawing/DrawingRebuild.h"
#include "drawing/Output.h"

#include <QDate>
#include <QDir>
#include <QFileInfo>

#include <algorithm>

namespace bl::python {
namespace {

using namespace py::literals;

struct PyView {
    PyDrawing drawing;
    QUuid id;

    const drawing::View& get() const {
        const drawing::Sheet* s = drawing.drawing().model().sheetOf(id);
        const drawing::View* v = s ? s->view(id) : nullptr;
        if (!v) {
            throw Error("The view has been deleted.");
        }
        return *v;
    }
};

void warn(const QString& what) {
    if (PyErr_WarnEx(PyExc_UserWarning, u8(what).c_str(), 2) < 0) {
        throw py::error_already_set(); // warnings are errors in this run
    }
}

drawing::DraftingStandard standardFrom(const std::string& name) {
    const QString text = q(name).trimmed().toLower();
    if (text == QLatin1String("iso")) {
        return drawing::DraftingStandard::Iso;
    }
    if (text == QLatin1String("ansi") || text == QLatin1String("asme")) {
        return drawing::DraftingStandard::Ansi;
    }
    throw Error("The standard is \"ISO\" or \"ANSI\", not '" + name + "'.");
}

drawing::Paper paperFrom(const std::string& name) {
    const QString wanted = q(name).simplified();
    for (const drawing::PaperSize& p : drawing::paperSizes()) {
        if (wanted.compare(QLatin1String(p.name), Qt::CaseInsensitive) == 0) {
            return p.paper;
        }
    }
    throw Error("There is no paper '" + name + "': \"A4\" to \"A0\", \"ANSI A\" to \"ANSI E\".");
}

drawing::Orientation orientationFrom(const std::string& name) {
    for (int i = 0; i < drawing::kOrientations; ++i) {
        const auto o = static_cast<drawing::Orientation>(i);
        if (q(name).compare(QLatin1String(drawing::orientationName(o)), Qt::CaseInsensitive) == 0) {
            return o;
        }
    }
    throw Error("There is no view '" + name + "': \"Front\", \"Back\", \"Left\", \"Right\", \"Top\", \"Bottom\" or \"Isometric\".");
}

std::optional<double> scaleOf(const py::object& value) {
    if (value.is_none()) {
        return std::nullopt;
    }
    const std::optional<double> scale =
        py::isinstance<py::str>(value) ? drawing::scaleFrom(q(value.cast<std::string>())) : std::optional(value.cast<double>());
    if (!scale || !(*scale > 0.0)) {
        throw Error("A scale is a number or like \"1:2\".");
    }
    if (*scale < 1e-5 || *scale > 1e5) {
        throw Error("A scale is between 1:100000 and 100000:1.");
    }
    return scale;
}

// The file a drawing can show: of a saved document, or a file name.
QString modelFile(const py::object& source) {
    if (!py::isinstance<PyDocument>(source)) {
        const QString path = pathOf(source);
        if (!QFileInfo::exists(path)) {
            PyErr_SetString(PyExc_FileNotFoundError, u8(path).c_str());
            throw py::error_already_set();
        }
        return path;
    }
    const doc::DocumentBase& d = source.cast<PyDocument&>().get();
    if (d.type() == doc::DocumentType::Drawing) {
        throw Error("A drawing shows parts and assemblies, not drawings.");
    }
    if (d.filePath().isEmpty() || d.isModified()) {
        fail(QStringLiteral("Save %1 first: a drawing shows files.").arg(d.title()));
    }
    return QFileInfo(d.filePath()).absoluteFilePath();
}

// `accept` looks at the result: an error it raises leaves everything as it was, with nothing to redo.
void change(const PyDrawing& d, const QString& what, const std::function<void(drawing::DrawingModel&)>& edit,
            const std::function<void(const drawing::DrawingModel&)>& accept = {}) {
    d.drawing().transact(
        what,
        [&edit](drawing::DrawingModel& m) {
            edit(m);
            return true;
        },
        [&accept](const drawing::DrawingModel& m) {
            if (accept) {
                accept(m);
            }
            return true;
        });
}

// A place on the sheet from a script.
drawing::P2 onSheet(const std::pair<double, double>& at) {
    return {finite(at.first, "A position"), finite(at.second, "A position")};
}

// The sheet scripts work on: the one shown.
drawing::Sheet& current(const PyDrawing& d, drawing::DrawingModel& m) {
    return m.sheets[static_cast<size_t>(d.drawing().sheetIndex())];
}

PyDrawing autoDrawing(const PyDrawing& d, const py::object& source, const py::object& sheet, const py::object& front, bool section,
                      bool isometric, bool dimensions, bool notes) {
    const QString file = modelFile(source);
    drawing::AutoDrawingOptions options;
    options.section = section;
    options.isometric = isometric;
    options.dimensions = dimensions;
    options.notes = notes;
    if (!sheet.is_none()) {
        options.paper = paperFrom(sheet.cast<std::string>());
    }
    if (!front.is_none()) {
        options.front = orientationFrom(front.cast<std::string>());
    }
    if (!d.drawing().sheet().views.empty()) {
        throw Error("The sheet has views already: add_sheet() makes an empty one.");
    }
    QString error;
    const bool done = d.drawing().transact(QStringLiteral("Auto Drawing"), [&](drawing::DrawingModel& m) {
        drawing::Sheet& s = current(d, m);
        if (!options.paper && s.format) {
            options.paper = s.paper; // its border is made for that size
        }
        return drawing::autoDrawing(m, s, file, d.drawing().cache(), options, &error);
    });
    if (!done) {
        fail(error.isEmpty() ? QStringLiteral("The drawing could not be made.") : error);
    }
    return d;
}

PyDrawing newDrawing(const std::string& standard, const py::object& sheet) {
    QString error;
    doc::DocumentBase* base = host().create(doc::DocumentType::Drawing, std::nullopt, &error);
    if (!base) {
        fail(error);
    }
    const PyDrawing d{{base}};
    change(d, QStringLiteral("New Drawing"), [&](drawing::DrawingModel& m) {
        m.standard = standardFrom(standard);
        m.firstAngle = m.standard == drawing::DraftingStandard::Iso;
        if (m.standard == drawing::DraftingStandard::Ansi) {
            m.units.system = UnitSystem::Inch;
            m.units.decimals = 3;
            m.sheets.front().paper = drawing::Paper::AnsiB;
        }
        if (!sheet.is_none()) {
            m.sheets.front().paper = paperFrom(sheet.cast<std::string>());
        }
        if (std::none_of(m.properties.begin(), m.properties.end(), [](const auto& p) { return p.name == QLatin1String("Date"); })) {
            m.properties.push_back({QStringLiteral("Date"), QDate::currentDate().toString(Qt::ISODate)});
        }
    });
    return d;
}

PyView addView(const PyDrawing& d, const py::object& source, const std::string& orientation, const py::object& at,
               const py::object& scale, int turns, bool hidden, const py::object& exploded,
               bool flat, bool table) {
    drawing::View v;
    v.file = modelFile(source);
    if (!exploded.is_none() && !(py::isinstance<py::bool_>(exploded) && !exploded.cast<bool>())) {
        // An exploded view of the assembly: by name, or True for the one it shows (or its first).
        const assembly::PartCache::Entry& entry = d.drawing().cache().get(v.file);
        if (!entry.assembly || entry.assembly->explodedViews.empty()) {
            fail(QStringLiteral("%1 has no exploded views.").arg(QFileInfo(v.file).fileName()));
        }
        const assembly::AssemblyModel& a = *entry.assembly;
        if (py::isinstance<py::bool_>(exploded)) {
            v.exploded = a.exploded.isNull() ? a.explodedViews.front().id : a.exploded;
        } else {
            const QString name = q(py::str(py::isinstance<py::str>(exploded) ? exploded : exploded.attr("name")).cast<std::string>());
            for (const assembly::ExplodedView& e : a.explodedViews) {
                if (e.name == name) {
                    v.exploded = e.id;
                }
            }
            if (v.exploded.isNull()) {
                fail(QStringLiteral("%1 has no exploded view '%2'.").arg(QFileInfo(v.file).fileName(), name));
            }
        }
    }
    v.flatPattern = flat || table;
    v.bendTable = table;
    v.orientation = orientationFrom(orientation);
    v.scale = scaleOf(scale);
    v.turns = ((turns % 4) + 4) % 4;
    v.hiddenLines = hidden;
    const drawing::Sheet& s = d.drawing().sheet();
    v.at = {s.width() / 2.0, s.height() / 2.0};
    if (!at.is_none()) {
        v.at = onSheet(at.cast<std::pair<double, double>>());
    }
    QUuid id;
    change(
        d, QStringLiteral("Model View"), [&](drawing::DrawingModel& m) { id = drawing::addView(m, current(d, m), v); },
        [&](const drawing::DrawingModel& m) {
            const drawing::View& made = *m.sheetOf(id)->view(id);
            if (made.state == drawing::ViewState::Failed || made.state == drawing::ViewState::Missing) {
                fail(made.message);
            }
        });
    return PyView{d, id};
}

std::vector<std::string> exportTo(const PyDrawing& d, const py::object& path) {
    const QString to = outputPath(path);
    const QString extension = QFileInfo(to).suffix().toLower();
    if (extension != QLatin1String("pdf") && extension != QLatin1String("dxf") && extension != QLatin1String("svg") &&
        extension != QLatin1String("png")) {
        throw Error("The file name has to end in .pdf, .dxf, .svg or .png.");
    }
    QString error;
    const drawing::DrawingDocument& doc = d.drawing();
    const QStringList written = drawing::exportSheets(doc.model(), doc.title(), to, &error);
    if (!error.isEmpty()) {
        fail(error);
    }
    for (const drawing::Sheet& s : doc.model().sheets) {
        for (const drawing::View& v : s.views) {
            if (v.state != drawing::ViewState::Ok && !v.message.isEmpty()) {
                warn(QStringLiteral("%1, %2: %3").arg(s.name, v.name, v.message));
            }
        }
        const auto lost = std::count_if(s.annotations.begin(), s.annotations.end(), [](const drawing::Annotation& n) {
            return n.state == drawing::AnnotationState::Dangling;
        });
        if (lost > 0) {
            warn(QStringLiteral("%1: %2 annotation(s) lost what they were attached to; they say what they last did, in red.").arg(s.name).arg(lost));
        }
    }
    std::vector<std::string> files;
    for (const QString& f : written) {
        files.push_back(u8(QDir::toNativeSeparators(f)));
    }
    return files;
}

} // namespace

void defineDrawing(py::module_& m) {
    py::class_<PyView>(m, "View", "A view on a sheet.")
        .def_property(
            "configuration", [](const PyView& v) { return u8(v.get().configuration); },
            [](const PyView& v, const std::string& name) {
                const auto& item = v.get();
                if (item.kind != drawing::ViewKind::Model) {
                    throw Error("Choose the configuration on the parent view.");
                }
                const auto& entry = v.drawing.drawing().cache().get(item.file, q(name));
                if (!entry.part) {
                    fail(entry.error);
                }
                change(v.drawing, QStringLiteral("Configuration"), [&](drawing::DrawingModel& m) {
                    m.sheetOf(v.id)->view(v.id)->configuration = q(name);
                });
            },
            "Part configuration name. An empty string follows the part's active configuration.")
        .def_property_readonly("name", [](const PyView& v) { return u8(v.get().name); })
        .def_property_readonly("scale", [](const PyView& v) { return v.get().drawnScale; }, "0.5 is 1:2.")
        .def_property(
            "position", [](const PyView& v) { return py::make_tuple(v.get().at.x, v.get().at.y); },
            [](const PyView& v, const std::pair<double, double>& at) {
                v.get();
                const auto to = onSheet(at);
                change(v.drawing, QStringLiteral("Move View"), [&](drawing::DrawingModel& m) { m.sheetOf(v.id)->view(v.id)->at = to; });
            },
            "Where the model's origin is: mm from the sheet's lower left corner.")
        .def_property_readonly("message", [](const PyView& v) { return u8(v.get().message); }, "What is wrong, if something is.")
        .def_property_readonly(
            "exploded",
            [](const PyView& v) {
                const drawing::View& view = v.get();
                const assembly::ExplodedView* e = view.assembly ? view.assembly->explodedView(view.exploded) : nullptr;
                return e ? py::object(py::str(u8(e->name))) : py::object(py::none());
            },
            "The name of the exploded view of the assembly it shows, or None.")
        .def_property_readonly("explode_lines", [](const PyView& v) { return v.get().explodeLines.size(); },
                               "How many explode lines it draws.")
        .def("delete",
             [](const PyView& v) {
                 v.get();
                 change(v.drawing, QStringLiteral("Delete"), [&](drawing::DrawingModel& m) { drawing::removeItems(m, {v.id}); });
             })
        .def("__eq__", [](const PyView& a, const PyView& b) { return a.id == b.id; })
        .def("__hash__", [](const PyView& v) { return qHash(v.id); })
        .def("__repr__", [](const PyView& v) {
            return reprOf("View", [&] { return "<View " + u8(v.get().name) + ">"; });
        });

    py::class_<PyDrawing, PyDocument>(m, "Drawing", "A drawing document. Places are mm from the sheet's lower left corner.")
        .def("auto", &autoDrawing, "source"_a, py::kw_only(), "sheet"_a = py::none(), "front"_a = py::none(), "section"_a = true,
             "isometric"_a = true, "dimensions"_a = true, "notes"_a = true,
             "Fills the empty sheet with a finished drawing of a saved part or assembly.")
        .def(
            "three_views",
            [](const PyDrawing& d, const py::object& source) {
                const QString file = modelFile(source);
                QString error;
                if (!d.drawing().transact(QStringLiteral("Three Views"), [&](drawing::DrawingModel& m) {
                        return drawing::threeViews(m, current(d, m), file, d.drawing().cache(), &error);
                    })) {
                    fail(error.isEmpty() ? QStringLiteral("The views could not be made.") : error);
                }
            },
            "source"_a, "Front, top and side view at a scale that fits.")
        .def("view", &addView, "source"_a, "orientation"_a = "Front", "at"_a = py::none(), py::kw_only(), "scale"_a = py::none(),
             "turns"_a = 0, "hidden_lines"_a = true, "exploded"_a = py::none(),
             "flat_pattern"_a = false, "bend_table"_a = false,
             "Use flat_pattern=True for a sheet with bend notes or bend_table=True to include its table. "
             "A view of a saved part or assembly. `scale`: 0.5 or \"1:2\"; the sheet's without. `exploded`: an "
             "assembly's exploded view (its name, or True for the one it shows), drawn with its explode lines.")
        .def(
            "dimension",
            [](const PyDrawing& d) {
                size_t count = 0;
                change(d, QStringLiteral("Auto Dimension"),
                       [&](drawing::DrawingModel& m) { count = drawing::autoDimension(m, current(d, m)).size(); });
                return count;
            },
            "Adds the dimensions, centre marks and notes that are missing. Returns how many.")
        .def_property_readonly(
            "missing_dimensions",
            [](const PyDrawing& d) {
                std::vector<std::string> all;
                for (const QString& text : drawing::checkDimensions(d.drawing().model(), d.drawing().sheet()).missing) {
                    all.push_back(u8(text));
                }
                return all;
            },
            "What the sheet does not say about its part yet.")
        .def(
            "note",
            [](const PyDrawing& d, const std::string& text, const std::pair<double, double>& at, double height) {
                onSheet(at);
                if (!(height >= 0.0 && height <= 1000.0)) {
                    throw Error("The height of a note is 0 (the standard's) to 1000 mm.");
                }
                change(d, QStringLiteral("Note"), [&](drawing::DrawingModel& m) {
                    drawing::Annotation a;
                    a.type = drawing::AnnotationType::Note;
                    a.text = q(text);
                    a.place = {at.first, at.second};
                    a.textHeight = height;
                    current(d, m).annotations.push_back(a);
                });
            },
            "text"_a, "at"_a, "height"_a = 0.0, "Writes a text on the sheet; height 0: the standard's.")
        .def(
            "bom",
            [](const PyDrawing& d, const PyView& view, bool partsOnly) {
                view.get();
                bool done = false;
                change(d, QStringLiteral("Bill of Materials"), [&](drawing::DrawingModel& m) {
                    done = !drawing::addBom(m, *m.sheetOf(view.id), view.id,
                                            partsOnly ? assembly::BomKind::PartsOnly : assembly::BomKind::TopLevel)
                                .isNull();
                });
                if (!done) {
                    throw Error("Choose a view of an assembly or a frame.");
                }
            },
            "view"_a, "parts_only"_a = false, "Add an assembly bill of materials or a structural cut list for a part view.")
        .def(
            "balloons",
            [](const PyDrawing& d, const PyView& view) {
                view.get();
                size_t count = 0;
                change(d, QStringLiteral("Auto Balloons"),
                       [&](drawing::DrawingModel& m) { count = drawing::autoBalloons(m, *m.sheetOf(view.id), view.id).size(); });
                return count;
            },
            "view"_a, "Adds a balloon for each item the view shows that has none. Returns how many.")
        .def_property_readonly("views",
                               [](const PyDrawing& d) {
                                   std::vector<PyView> all;
                                   for (const drawing::View& v : d.drawing().sheet().views) {
                                       all.push_back({d, v.id});
                                   }
                                   return all;
                               },
                               "The views on the sheet shown.")
        .def_property_readonly("sheets",
                               [](const PyDrawing& d) {
                                   std::vector<std::string> all;
                                   for (const drawing::Sheet& s : d.drawing().model().sheets) {
                                       all.push_back(u8(s.name));
                                   }
                                   return all;
                               },
                               "The names of the sheets.")
        .def_property(
            "sheet", [](const PyDrawing& d) { return u8(d.drawing().sheet().name); },
            [](const PyDrawing& d, const std::string& name) {
                const std::vector<drawing::Sheet>& all = d.drawing().model().sheets;
                const auto at = std::find_if(all.begin(), all.end(), [&](const drawing::Sheet& s) { return s.name == q(name); });
                if (at == all.end()) {
                    throw py::key_error("there is no sheet '" + name + "'");
                }
                d.drawing().setSheetIndex(static_cast<int>(at - all.begin()));
            },
            "The sheet shown, which everything else works on.")
        .def(
            "add_sheet",
            [](const PyDrawing& d, const std::string& name, const py::object& paper) {
                for (const drawing::Sheet& s : d.drawing().model().sheets) {
                    if (!name.empty() && s.name.compare(q(name), Qt::CaseInsensitive) == 0) {
                        fail(QStringLiteral("There is a sheet called %1 already.").arg(s.name));
                    }
                }
                change(d, QStringLiteral("Add Sheet"), [&](drawing::DrawingModel& m) {
                    drawing::Sheet s;
                    const int number = ++m.sheetCount;
                    s.name = name.empty() ? QStringLiteral("Sheet%1").arg(number) : q(name);
                    s.paper = paper.is_none() ? m.sheets.front().paper : paperFrom(paper.cast<std::string>());
                    s.portrait = paper.is_none() && m.sheets.front().portrait;
                    if (s.paper == m.sheets.front().paper && s.portrait == m.sheets.front().portrait) {
                        s.format = m.sheets.front().format;
                    }
                    m.sheets.push_back(s);
                });
                d.drawing().setSheetIndex(static_cast<int>(d.drawing().model().sheets.size()) - 1);
            },
            "name"_a = "", "paper"_a = py::none(), "Adds an empty sheet and shows it.")
        .def_property(
            "scale", [](const PyDrawing& d) { return d.drawing().sheet().scale; },
            [](const PyDrawing& d, const py::object& value) {
                const std::optional<double> scale = scaleOf(value);
                if (!scale) {
                    throw Error("A scale is a number or like \"1:2\".");
                }
                change(d, QStringLiteral("Sheet Scale"), [&](drawing::DrawingModel& m) { current(d, m).scale = *scale; });
            },
            "Of the sheet shown: 0.5 or \"1:2\".")
        .def_property(
            "properties", [](const PyDrawing& d) { return propertiesOf(d.drawing().model().properties); },
            [](const PyDrawing& d, const py::dict& values) {
                const std::vector<doc::CustomProperty> all = propertiesFrom(values);
                change(d, QStringLiteral("Properties"), [&](drawing::DrawingModel& model) { model.properties = all; });
            },
            "The title block's: {\"Title\": ..., \"DrawnBy\": ...}. Set a whole new one to change them.")
        .def("export", &exportTo, "path"_a,
             "Writes every sheet: one .pdf, or a .dxf, .svg or .png for each. Returns the files written.");

    m.def("new_drawing", &newDrawing, "standard"_a = "ISO", "sheet"_a = py::none(),
          "A new drawing with an empty sheet. `standard`: \"ISO\" or \"ANSI\"; `sheet`: \"A3\", \"ANSI B\" ...");
    m.def(
        "auto_drawing",
        [](const py::object& source, const std::string& standard, const py::object& sheet) {
            modelFile(source); // before there is a drawing for nothing
            const PyDrawing d = newDrawing(standard, sheet);
            try {
                return autoDrawing(d, source, sheet, py::none(), true, true, true, true);
            } catch (...) {
                host().close(d.get());
                throw;
            }
        },
        "source"_a, "standard"_a = "ISO", "sheet"_a = py::none(), "A finished drawing of a saved part or assembly.");
}

} // namespace bl::python
