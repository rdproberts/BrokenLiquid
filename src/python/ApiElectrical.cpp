#include "python/Api.h"
#include "python/ApiCuts.h"

#include "assembly/AssemblyRebuild.h"
#include "board/read/WiringFiles.h"
#include "electrical/WiringDocument.h"
#include "electrical/Harness.h"
#include "electrical/ConnectionTable.h"
#include "electrical/Reports.h"
#include "electrical/WiringDiagram.h"
#include "drawing/Output.h"

#include <QFile>
#include <QSaveFile>

#include <algorithm>

namespace bl::python {
namespace {
using namespace electrical;
using namespace py::literals;

struct PyElectrical : PyDocument {
    WiringDocument& wiring() const { return static_cast<WiringDocument&>(get()); }
    const Project& project() const { return wiring().project(); }

    void edit(const QString& label, const std::function<void(Project&)>& change) const {
        try {
            wiring().transact(label, [&](Project& p) {
                change(p);
                return true;
            });
        } catch (const std::runtime_error& e) {
            throw Error(e.what());
        }
    }
};

std::string key(const QUuid& id) {
    return id.isNull() ? std::string{} : u8(id.toString(QUuid::WithoutBraces));
}

QUuid uuid(const std::string& text) {
    const auto id = QUuid::fromString(q(text));
    if (id.isNull()) throw Error("Use an item id from this wiring project.");
    return id;
}

std::vector<std::string> keys(const QList<QUuid>& ids) {
    std::vector<std::string> result;
    for (const auto& id : ids) result.push_back(key(id));
    return result;
}

std::vector<std::string> strings(const QStringList& list) {
    std::vector<std::string> out;
    for (const auto& s : list) out.push_back(u8(s));
    return out;
}

FileLink linkTo(const py::object& value) {
    if (value.is_none()) return {};
    const auto* d = py::isinstance<PyAssembly>(value) ? &value.cast<const PyAssembly&>().get() : nullptr;
    const auto file = d ? d->filePath() : pathOf(value);
    const auto id = file.endsWith(QLatin1String(".blasm"), Qt::CaseInsensitive) ? assembly::partFileId(file) : QUuid{};
    if (id.isNull() || (d && d->fileId() != id)) throw Error("Save the assembly as a .blasm file before linking it.");
    return {id, file};
}

assembly::AssemblyDocument& linked(const PyElectrical& d) {
    const auto link = d.project().assembly;
    for (auto* other : host().documents())
        if (auto* a = qobject_cast<assembly::AssemblyDocument*>(other); a && a->fileId() == link.id) return *a;
    if (link.id.isNull() || !d.wiring().assemblyProblem().isEmpty())
        throw Error("Link this project to a saved assembly first.");
    QString why;
    auto* a = qobject_cast<assembly::AssemblyDocument*>(host().open(link.path, &why));
    if (!a || a->fileId() != link.id) throw Error("Open the linked assembly first.");
    return *a;
}

void linkProject(const PyElectrical& d, const FileLink& link) {
    d.edit(QStringLiteral("Link Assembly"), [&](Project& p) { p.assembly = link; });
}

} // namespace

void defineElectrical(py::module_& m) {
    py::class_<PyElectrical, PyDocument> cls(m, "Electrical", "A wiring project. Lists are snapshots with stable string ids.");
    registerWrapper(kElectricalType, [](doc::DocumentBase* d) { return py::cast(PyElectrical{{d}}); });
    m.def("new_electrical", [](const py::object& assembly) {
        const auto link = linkTo(assembly);
        QString why;
        auto* d = host().create(kElectricalType, std::nullopt, &why);
        if (!d) fail(why);
        const PyElectrical result{{d}};
        if (!link.id.isNull()) linkProject(result, link);
        return result;
    }, "assembly"_a = py::none(), "A new wiring project, optionally linked to a saved assembly or its file path.");

    cls.def("wiring_diagram", [](const PyElectrical& d, const py::object& output, bool review, bool reset) {
        try {
            Project p = d.project();
            if (reset) p.diagram.reset();
            auto diagram = wiringDiagram(p);
            if (review) {
                p.diagram = diagram.layout;
                for (auto& at : *p.diagram) at.fresh = false;
                diagram = wiringDiagram(p);
            }
            py::list files, items;
            if (!output.is_none()) {
                QString why;
                const auto written = exportDiagram(diagram, pathOf(output), &why);
                if (written.isEmpty()) fail(why);
                for (const auto& file : written) files.append(u8(file));
            }
            if (!review && !reset)
                d.wiring().keepDiagram(); // looking changes nothing
            else if (!d.project().diagram || *d.project().diagram != diagram.layout)
                d.edit(QStringLiteral("Wiring diagram"), [&](Project& next) { next.diagram = diagram.layout; });
            for (const auto& part : diagram.parts) {
                const auto& at = part.place;
                const char* kind = part.kind == DiagramKind::Device ? "device" : part.kind == DiagramKind::Pin ? "pin"
                                 : part.kind == DiagramKind::Wire ? "wire" : "splice";
                items.append(py::dict("id"_a=key(part.id), "device"_a=key(part.device), "name"_a=u8(part.name),
                    "kind"_a=kind, "page"_a=at.page+1, "side"_a=at.column ? "right" : "left",
                    "row"_a=at.row+1, "new"_a=at.fresh));
            }
            return py::dict("pages"_a=diagram.pages.size(), "items"_a=items, "files"_a=files);
        } catch (const std::runtime_error& e) {
            throw Error(e.what());
        }
    }, "path"_a=py::none(), py::kw_only(), "review"_a=false, "reset"_a=false,
       "Lay out the project, keeping previous positions by id. Returns pages (count), items and files. "
       "Pages and rows start at 1. Pin rows are relative to their box. Give a PDF, SVG or DXF path to export. "
       "review clears new marks and reset starts a fresh layout.")
    .def("move_in_diagram", [](const PyElectrical& d, const std::string& id, const std::string& side,
                              int row, int page) {
        const auto item = uuid(id);
        d.edit(QStringLiteral("Move in wiring diagram"), [&](Project& p) {
            auto diagram = wiringDiagram(p);
            const auto at = diagram.layout.value(item);
            const int column = side.empty() ? at.column : side == "left" ? 0 : side == "right" ? 1 : -1;
            const auto why = moveInDiagram(p, diagram, item, page ? page-1 : at.page, column, row ? row-1 : at.row);
            if (!why.isEmpty()) fail(why);
        });
    }, "id"_a, py::kw_only(), "side"_a="", "row"_a=0, "page"_a=0,
       "Move a box or wire by diagram item id or choose a pin side (left or right). "
       "Page and row start at 1. Zero leaves that position alone.")
    .def_property_readonly("report_names", [](const PyElectrical& d) {
        std::vector<std::string> names;
        for (const auto& name : presets() + d.project().reports.keys()) names.push_back(u8(name));
        return names;
    }, "The preset and saved report names.")
        .def("save_report", [](const PyElectrical& d, const std::string& name, const std::string& source,
                              py::object columns, py::object order, py::object groupBy, py::object sums,
                              const std::string& filter, int pageRows) {
            d.edit(QStringLiteral("Save wiring report"), [&](Project& p) {
                auto spec = reportSpec(p, q(source));
                const auto set = [](QStringList& keys, const py::object& values) {
                    if (values.is_none()) return;
                    keys.clear();
                    for (const auto& value : values.cast<std::vector<std::string>>()) keys << q(value);
                };
                set(spec.columns, columns);
                set(spec.order, order);
                set(spec.groups, groupBy);
                set(spec.sums, sums);
                spec.filter = q(filter);
                spec.pageRows = pageRows;
                saveReport(p, q(name), spec);
            });
        }, "name"_a, "source"_a, py::kw_only(), "columns"_a=py::none(), "order"_a=py::none(),
           "group_by"_a=py::none(), "sums"_a=py::none(), "filter"_a="", "page_rows"_a=30,
           "Save a named report based on a preset. Lists use column headings. Prefix an order key with - for descending. "
           "Filter by text or Column=value. Rows of one group become one, with sums and their Count. Sums without grouping give one total. "
           "Choose 1 to 30 rows per sheet.")
        .def("delete_report", [](const PyElectrical& d, const std::string& name) {
            d.edit(QStringLiteral("Delete wiring report"), [&](Project& p) {
                if (!p.reports.remove(q(name))) throw Error("Choose a saved report.");
            });
        }, "name"_a, "Remove a saved report. Presets cannot be removed.")
        .def("report", [](const PyElectrical& d, const std::string& name, py::object csv, py::object pdf) {
            const auto& p = d.project();
            try {
                const auto spec = reportSpec(p, q(name));
                const auto rows = reportRows(p, spec, cutLengths(p, host().cache(), host().documents()));
                const auto path = [&](const py::object& arg) {
                    const auto out = pathOf(arg);
                    if (QFileInfo(out) == QFileInfo(d.get().filePath())) throw Error("Choose a separate report file.");
                    return out;
                };
                if (!pdf.is_none()) {
                    QString error;
                    const auto sheets = reportSheets(rows, q(name), p.units, spec.pageRows);
                    const auto out = path(pdf);
                    if (!out.endsWith(".pdf", Qt::CaseInsensitive)) throw Error("Choose a PDF file.");
                    if (drawing::exportSheets(sheets, q(name), out, &error).empty()) fail(error);
                }
                if (!csv.is_none()) writeReport(rows, path(csv));
                std::vector<std::vector<std::string>> result;
                for (const auto& row : rows) {
                    auto& line = result.emplace_back();
                    for (const auto& cell : row) line.push_back(u8(cell));
                }
                return result;
            } catch (const std::exception& e) { throw Error(e.what()); }
        }, "name"_a, py::kw_only(), "csv"_a=py::none(), "pdf"_a=py::none(),
           "Return the current rows, headings first. Optionally write CSV or paged PDF. Use 'wire lengths' for totals by type. "
           "Missing or out-of-date harness cuts and unknown masses leave blanks.");

    cls.def_property_readonly("assembly_path", [](const PyElectrical& d) { return u8(d.project().assembly.path); },
                              "The linked assembly path, empty for a standalone project.")
        .def_property_readonly("assembly_problem", [](const PyElectrical& d) { return u8(d.wiring().assemblyProblem()); },
                               "Why the assembly could not be found, empty if all is well.")
        .def("link_assembly", [](const PyElectrical& d, const py::object& assembly) { linkProject(d, linkTo(assembly)); },
             "assembly"_a, "Link a saved assembly or its path. Pass None to unlink.")
        .def("bind_device", [](const PyElectrical& d, const std::string& device, const std::string& component) {
            try { bindDevice(d.wiring(), q(device), linked(d).model(), q(component)); }
            catch (const std::exception& e) { throw Error(e.what()); }
        }, "device"_a, "component"_a="", "Match a device tag to an assembly component name or slash-separated path. "
           "Omit the component to use a unique name or part number match.")
        .def("bind_devices", [](const PyElectrical& d) {
            try {
                std::vector<std::string> left;
                for (const auto& tag : bindDevices(d.wiring(), linked(d).model())) left.push_back(u8(tag));
                return left;
            } catch (const std::exception& e) { throw Error(e.what()); }
        }, "Match every device without a component whose name or part number fits just one. Returns the tags still without.")
        .def("harness", [](const PyElectrical& d, const std::string& name, const std::vector<std::string>& wires,
                           const py::object& path, double diameter) {
            auto& a = linked(d);
            QStringList numbers;
            for (const auto& w : wires) numbers << q(w);
            if (path.is_none() && (q(name).contains('/') || q(name).contains('\\')))
                throw Error("Give a harness name and a separate path.");
            const auto file = path.is_none() ? QFileInfo(a.filePath()).absolutePath() + "/" + q(name) + ".blpart" : pathOf(path);
            try {
                const auto saved = makeHarness(d.wiring(), a, q(name), numbers, file, diameter);
                QString why;
                auto* part = qobject_cast<doc::Document*>(host().open(saved, &why));
                if (!part) fail(why);
                a.watchPart(*part);
                return PyPart{{part}};
            } catch (const std::exception& e) { throw Error(e.what()); }
        }, "name"_a, "wires"_a=std::vector<std::string>{}, "path"_a=py::none(), "diameter"_a=0.,
           "Make a fixed harness part beside the assembly or at a new .blpart path. Return the open part. "
           "Use the table group of this name, adding any wire numbers given. Supply an outside diameter in mm for untyped wires.")
        .def_property_readonly("unrouted", [](const PyElectrical& d) {
            std::vector<std::string> numbers;
            if (d.project().assembly.id.isNull()) {
                for (const auto& w : d.project().wires) numbers.push_back(u8(w.number));
            } else {
                for (const auto& n : harnessView(d.project(), linked(d).model()).unrouted) numbers.push_back(u8(n));
            }
            return numbers;
        }, "Wire numbers without a route in the linked assembly, including unmatched ends.")
        .def("harness_current", [](const PyElectrical& d, const PyPart& part) {
            return !harnessStale(d.project(), part.part().model());
        }, "part"_a, "Whether the part holds this project's current harness data.")
        .def("update_harness", [](const PyElectrical& d, const PyPart& part) {
            try { refreshHarness(d.project(), linked(d), part.part()); }
            catch (const std::exception& e) { throw Error(e.what()); }
        }, "part"_a, "Refresh the open harness from the table as one undoable part edit. Save the part to keep the change.")
        .def_property_readonly("devices", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& item : d.project().devices) {
                rows.append(py::dict("id"_a=key(item.id), "tag"_a=u8(item.tag), "part_number"_a=u8(item.partNumber),
                                     "board"_a=u8(item.board.path)));
            }
            return rows;
        }, "Devices as dictionaries of id, tag, part_number and board, the file of a circuit board or empty.")
        .def_property_readonly("pins", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& device : d.project().devices) {
                for (const auto& pin : device.pins) {
                    rows.append(py::dict("id"_a=key(pin.id), "device"_a=key(device.id), "number"_a=u8(pin.number),
                                         "name"_a=u8(pin.name), "kind"_a=keyOf(pin.kind), "signal"_a=u8(pin.signal)));
                }
            }
            return rows;
        }, "Pins as dictionaries of id, device id, number, name, kind and signal, which only those of a circuit board have.")
        .def("connect", [](const PyElectrical& d, const std::string& from, const std::string& to,
                           py::object number, const std::string& colour, const std::string& type, py::object size,
                           const std::string& signal, const std::string& cable, const std::string& core,
                           const std::string& harness, const std::string& note) {
            table::Row row;
            row.create = true;
            auto& c = row.cells;
            table::splitEnd(c, table::From, q(from));
            table::splitEnd(c, table::To, q(to));
            c[table::Number] = q(py::str(number).cast<std::string>());
            c[table::Type] = q(type);
            c[table::Colour] = q(colour);
            c[table::Size] = q(py::str(size).cast<std::string>());
            c[table::Signal] = q(signal);
            c[table::CableTag] = q(cable);
            c[table::CoreMark] = q(core);
            c[table::Loom] = q(harness);
            c[table::Note] = q(note);
            QUuid id;
            d.edit(QStringLiteral("Connect pins"), [&](Project& p) {
                auto change = table::preview(p, {row});
                change.requireValid();
                id = change.ids.front();
                p = std::move(change.project);
            });
            return key(id);
        }, "start"_a, "end"_a, py::kw_only(), "wire"_a="", "colour"_a="", "type"_a="", "size"_a="",
           "signal"_a="", "cable"_a="", "core"_a="", "harness"_a="", "note"_a="",
           "Connect 'J1.3' to 'M1.U', creating devices and pins as needed. wire is the new wire number. "
           "Use @S1 for a splice or an empty string for an open end. Return the wire id.")
        .def("delete_wires", [](const PyElectrical& d, const std::vector<std::string>& numbers) {
            QSet<QUuid> ids;
            for (const auto& number : numbers) {
                const auto& wires = d.project().wires;
                const auto it = std::ranges::find_if(wires, [&](const Wire& w) {
                    return w.number.compare(q(number), Qt::CaseInsensitive) == 0;
                });
                if (it == wires.end()) throw Error("There is no wire " + number + ".");
                ids.insert(it->id);
            }
            d.edit(QStringLiteral("Delete wires"), [&](Project& p) { p = deleteWires(p, ids); });
        }, "numbers"_a, "Delete wires by number, out of their cable and harness too. Their numbers are not given again.")
        .def("import_wiring", [](const PyElectrical& d, const py::object& path, const py::object& devices,
                                 const py::object& nets, bool preview) {
            try {
                const auto file = board::read::openWiring(pathOf(path));
                const auto selection = [](const py::object& names) -> std::optional<QStringList> {
                    if (names.is_none()) return {};
                    if (py::isinstance<py::str>(names)) throw Error("Use a list of names.");
                    QStringList values;
                    for (const auto& item : names.cast<std::vector<std::string>>()) values << q(item);
                    return values;
                };
                auto change = electrical::exchange::preview(d.project(), file, {selection(devices), selection(nets)});
                const auto names = [](const QStringList& values) {
                    py::list list;
                    for (const auto& name : values) list.append(u8(name));
                    return list;
                };
                auto result = py::dict("format"_a=u8(file.format), "devices"_a=names(file.devices.keys()),
                                       "nets"_a=names(file.nets.keys()), "items"_a=names(change.items),
                                       "added"_a=names(change.table.added), "changed"_a=names(change.table.changed),
                                       "unchanged"_a=names(change.table.same), "notes"_a=names(change.notes));
                if (!preview && change.different()) {
                    d.edit(QStringLiteral("Import Wiring"), [&](Project& p) { p = std::move(change.table.project); });
                }
                return result;
            } catch (const std::exception& e) { throw Error(e.what()); }
        }, "path"_a, py::kw_only(), "devices"_a=py::none(), "nets"_a=py::none(), "preview"_a=false,
           "Read a netlist, line harness or harness YAML by content. Returns the format, available devices and nets, "
           "changes and notes. For netlists, select devices and nets by name (default all). Three or more selected "
           "pins on one net meet at a splice. preview=True leaves the project alone.")
        .def("export_wiring", [](const PyElectrical& d, const py::object& path, const std::string& format) {
            try { board::read::writeWiring(d.project(), pathOf(path), q(format)); }
            catch (const std::exception& e) { throw Error(e.what()); }
        }, "path"_a, "format"_a="", "Write harness, yaml, export, signals or blocks. By default the extension chooses "
           "the format (.harness, .yaml, .net, .signals, .blocks). Netlists keep connectivity only.")
        .def("import_connections", [](const PyElectrical& d, const std::string& path, bool preview) {
            QFile file(q(path));
            if (!file.open(QIODevice::ReadOnly)) fail(file.errorString());
            try {
                auto change = table::preview(d.project(), table::read(file.readAll()).mapped());
                change.requireValid();
                if (!preview && change.different()) {
                    d.edit(QStringLiteral("Import connections"), [&](Project& p) { p = std::move(change.project); });
                }
                const auto names = [](const QStringList& values) {
                    py::list list;
                    for (const auto& name : values) list.append(u8(name));
                    return list;
                };
                return py::dict("added"_a=names(change.added), "changed"_a=names(change.changed),
                                "unchanged"_a=names(change.same), "devices"_a=names(change.devices),
                                "pins"_a=names(change.pins));
            } catch (const std::runtime_error& e) {
                throw Error(e.what());
            }
        }, "path"_a, py::kw_only(), "preview"_a=false,
           "Import a connection CSV in one undo step, matching by wire number or by both ends. "
           "Return added, changed and unchanged wire numbers, new devices and new pins of known devices. preview=True leaves the project alone.")
        .def("export_connections", [](const PyElectrical& d, const std::string& path) {
            const auto bytes = table::csvOf(d.project());
            QSaveFile output(q(path));
            if (!output.open(QIODevice::WriteOnly) || output.write(bytes) != bytes.size() || !output.commit())
                fail(output.errorString());
        }, "path"_a, "Write the connection table as UTF-8 CSV, including explicit signal names and cable core marks.")
        .def_property_readonly("wires", [](const PyElectrical& d) {
            py::list rows;
            const auto cells = table::rowsOf(d.project());
            int i = 0;
            for (const auto& w : d.project().wires) {
                const auto& c = cells[i++];
                rows.append(py::dict("id"_a=key(w.id), "number"_a=u8(w.number), "from"_a=key(w.from),
                       "to"_a=key(w.to), "type"_a=u8(w.type), "note"_a=u8(w.note),
                       "from_device"_a=u8(c[table::From]), "from_pin"_a=u8(c[table::FromPin]),
                       "to_device"_a=u8(c[table::To]), "to_pin"_a=u8(c[table::ToPin]),
                       "colour"_a=u8(c[table::Colour]), "size"_a=u8(c[table::Size]), "signal"_a=u8(c[table::Signal]),
                       "cable"_a=u8(c[table::CableTag]), "core"_a=u8(w.core), "harness"_a=u8(c[table::Loom])));
            }
            return rows;
        }, "Connection table rows with stable wire and terminal ids. Empty from or to means an open end.")
        .def_property_readonly("splices", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& s : d.project().splices) rows.append(py::dict("id"_a=key(s.id), "tag"_a=u8(s.tag)));
            return rows;
        }, "Splices as dictionaries of id and tag.")
        .def_property_readonly("cables", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& c : d.project().cables) {
                rows.append(py::dict("id"_a=key(c.id), "tag"_a=u8(c.tag), "type"_a=u8(c.type), "cores"_a=keys(c.cores)));
            }
            return rows;
        }, "Cables with tag, type and the ids of their wires in core order.")
        .def_property_readonly("harnesses", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& h : d.project().harnesses) {
                rows.append(py::dict("id"_a=key(h.id), "name"_a=u8(h.name), "wires"_a=keys(h.wires), "part"_a=u8(h.part.path)));
            }
            return rows;
        }, "Harnesses with name and the ids of their wires.")
        .def_property_readonly("signals", [](const PyElectrical& d) {
            py::list rows;
            for (const auto& s : d.wiring().connections().groups) {
                rows.append(py::dict("id"_a=key(s.id), "name"_a=u8(s.name), "pins"_a=keys(s.pins),
                                     "wires"_a=keys(s.wires), "splices"_a=keys(s.splices)));
            }
            return rows;
        }, "Connected groups with name and lists of pin, wire and splice ids, worked out from the wiring.")
        .def("add_device", [](const PyElectrical& d, const std::string& tag, const std::string& part) {
            Device device;
            device.tag = q(tag);
            device.partNumber = q(part);
            d.edit(QStringLiteral("Add Device"), [&](Project& p) { p = addDevice(std::move(p), device); });
            return key(device.id);
        }, "tag"_a="", "part_number"_a="", "Add a device and return its id. An empty tag takes the next free D number.")
        .def("add_board", [](const PyElectrical& d, const py::object& board, const std::string& tag) {
            const auto file = py::isinstance<PyDocument>(board) ? board.cast<const PyDocument&>().get().filePath() : pathOf(board);
            if (file.isEmpty()) throw Error("Save the board before adding it.");
            d.edit(QStringLiteral("Add Board"), [&](Project& p) { p = addBoard(std::move(p), file, q(tag)); });
            return key(d.project().devices.back().id);
        }, "board"_a, "tag"_a="",
           "Add a circuit board (.blpcb), or a part that holds one, as one device and return its id. Its pins are those of the board's "
           "connectors, such as J1.3, with their signals. An empty tag takes the next free A number. Connect them as 'A1.J1.3'.")
        .def_property_readonly("board_changes", [](const PyElectrical& d) {
            d.wiring().lookAtBoards();
            py::list rows;
            constexpr const char* kinds[]{"gone", "signal", "number", "name", "new"};
            for (const auto& c : d.wiring().boardChanges()) {
                rows.append(py::dict("kind"_a=kinds[int(c.kind)], "device"_a=key(c.device), "pin"_a=key(c.pin), "number"_a=u8(c.number),
                                     "before"_a=u8(c.before), "now"_a=u8(c.now), "wires"_a=strings(c.wires), "text"_a=u8(textOf(d.project(), c))));
            }
            return rows;
        }, "What is different on the boards of this project from the pins it knows: dictionaries of kind (gone, signal, number, name or "
           "new), device and pin ids, number, before, now, the numbers of the wires on the pin, and text.")
        .def_property_readonly("board_problems", [](const PyElectrical& d) {
            d.wiring().lookAtBoards();
            py::dict rows;
            for (const auto& [device, why] : d.wiring().boardProblems().asKeyValueRange()) rows[py::str(key(device))] = u8(why);
            return rows;
        }, "Why a board cannot be read, by device id. Its last known pins are kept.")
        .def("update_boards", [](const PyElectrical& d, const std::vector<std::string>& devices) {
            QSet<QUuid> ids;
            for (const auto& device : devices) ids.insert(uuid(device));
            try { return d.wiring().updateBoards(ids); }
            catch (const std::exception& e) { throw Error(e.what()); }
        }, "devices"_a=std::vector<std::string>{}, "Take over how the boards are now, of these devices or of all. Pins that are gone stay while "
           "they have wires. Returns whether anything was different.")
        .def("add_pin", [](const PyElectrical& d, const std::string& device, const std::string& number,
                           const std::string& name, const std::string& kind) {
            DevicePin pin;
            pin.number = q(number);
            pin.name = q(name);
            const auto k = pinKind(kind);
            if (!k) throw Error("Unknown pin kind. Use a kind such as 'passive', 'input' or 'ground'.");
            pin.kind = *k;
            d.edit(QStringLiteral("Add Pin"), [&](Project& p) {
                const auto it = std::ranges::find(p.devices, uuid(device), &Device::id);
                if (it == p.devices.end()) throw Error("That device is not in this project.");
                it->pins.append(pin);
            });
            return key(pin.id);
        }, "device"_a, "number"_a, "name"_a="", "kind"_a="unspecified", "Add a pin to a device by id and return the pin id.")
        .def("add_wire", [](const PyElectrical& d, const std::string& start, const std::string& end,
                            const std::string& number, const std::string& note) {
            Wire w;
            if (!start.empty()) w.from = uuid(start);
            if (!end.empty()) w.to = uuid(end);
            w.number = q(number);
            w.note = q(note);
            d.edit(QStringLiteral("Add Wire"), [&](Project& p) { p = addWire(std::move(p), w); });
            return key(w.id);
        }, "start"_a, "end"_a, "number"_a="", "note"_a="",
           "Join two pin or splice ids and return the wire id. An empty string leaves that end open.")
        .def("name_signal", [](const PyElectrical& d, const std::string& anchor, const std::string& name) {
            d.edit(QStringLiteral("Name Signal"), [&](Project& p) { p = nameSignal(std::move(p), uuid(anchor), q(name)); });
        }, "anchor"_a, "name"_a, "Name a signal at a pin or splice id. An empty name clears the label.")
        .def("add_splice", [](const PyElectrical& d, const std::string& tag) {
            Splice s;
            s.tag = q(tag);
            d.edit(QStringLiteral("Add Splice"), [&](Project& p) { p.splices.append(s); });
            return key(s.id);
        }, "tag"_a, "Add a splice and return its terminal id.")
        .def("add_cable", [](const PyElectrical& d, const std::string& tag, const std::vector<std::string>& cores) {
            Cable c;
            c.tag = q(tag);
            for (const auto& id : cores) c.cores.append(uuid(id));
            d.edit(QStringLiteral("Add Cable"), [&](Project& p) { p.cables.append(c); });
            return key(c.id);
        }, "tag"_a, "cores"_a, "Group wire ids in core order and return the cable id.")
        .def("set_cut_defaults", [](const PyElectrical& d, const py::kwargs& args) {
            auto options = cutOptions(d.project().cuts, args, d.get().units());
            d.edit(QStringLiteral("Cut defaults"), [&](Project& p) { p.cuts = options; });
        }, "Set project defaults for start and end insertion lengths, slack percent, step and moving. None clears a field.")
        .def("apply_cut_defaults", [](const PyElectrical& d, const PyPart& harness) {
            auto options = defaultsOf(harness);
            options.project = d.project().id;
            options.snapshot = d.project().cuts;
            useCuts(harness, options);
        }, "harness"_a, "Apply or refresh this project's cut settings in a harness part. Local overrides are kept.")
        .def("cuts_current", [](const PyElectrical& d, const PyPart& harness) {
            const auto options = defaultsOf(harness);
            return options.project == d.project().id && options.snapshot == d.project().cuts;
        }, "harness"_a, "Whether the harness has this project's latest cut settings.")
        .def("add_harness", [](const PyElectrical& d, const std::string& name, const std::vector<std::string>& wires) {
            Harness h;
            h.name = q(name);
            for (const auto& id : wires) h.wires.append(uuid(id));
            d.edit(QStringLiteral("Add Harness"), [&](Project& p) { p.harnesses.append(h); });
            return key(h.id);
        }, "name"_a, "wires"_a, "Group wire ids in a harness and return its id.");
}

} // namespace bl::python
