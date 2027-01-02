#include "python/ApiBoardPage.h"

// Page marks, copying circuits, and pages as files.

#include "board/CircuitCopy.h"
#include "board/FinishedBoard.h"
#include "board/PageMarks.h"
#include "board/PageOutput.h"

#include <QFileInfo>

#include <algorithm>

namespace bl::python {
namespace {

using namespace py::literals;

struct PyCircuitCopy {
    board::Design design;
};

struct PyPasted {
    std::vector<PyBoardComponent> components;
    std::map<std::string, std::string> renamed;
    std::vector<std::string> notes;
};

int numberOf(const PyBoardPage& page) { return board::pageAt(page.board.board().circuit(), page.get().id); }

std::vector<std::string> write(const drawing::SheetSet& sheets, const py::object& path) {
    const QString to = outputPath(path);
    if (!QStringList{QStringLiteral("pdf"), QStringLiteral("svg"), QStringLiteral("dxf"), QStringLiteral("png")}.contains(QFileInfo(to).suffix().toLower())) {
        throw Error("The file name has to end in .pdf, .svg, .dxf or .png.");
    }
    QString error;
    std::vector<std::string> files;
    for (const QString& file : drawing::exportSheets(sheets, to, &error)) {
        files.push_back(u8(file));
    }
    if (!error.isEmpty()) {
        fail(error);
    }
    return files;
}

QList<int> pagesGiven(const PyBoard& b, const py::object& given) {
    const int count = static_cast<int>(b.board().circuit().pages.size());
    QList<int> pages;
    if (given.is_none()) {
        return pages;
    }
    if (py::isinstance<py::str>(given)) {
        QString error;
        pages = board::pagesFrom(q(given.cast<std::string>()), count, &error);
        if (!error.isEmpty()) {
            fail(error);
        }
        return pages;
    }
    const auto add = [&](const py::handle& one) {
        if (py::isinstance<PyBoardPage>(one)) {
            const auto page = one.cast<PyBoardPage>();
            if (!(page.board == b)) {
                throw Error("That page is of another board.");
            }
            pages << numberOf(page);
            return;
        }
        const int number = one.cast<int>();
        if (number < 1 || number > count) {
            fail(QStringLiteral("There are %1 pages.").arg(count));
        }
        pages << number - 1;
    };
    if (py::isinstance<py::int_>(given) || py::isinstance<PyBoardPage>(given)) {
        add(given);
        return pages;
    }
    for (const py::handle& one : given.cast<py::iterable>()) {
        add(one);
    }
    if (pages.isEmpty()) {
        throw Error("No pages were given. Leave pages away for all of them.");
    }
    return pages;
}

// Some components with the wires, names and supplies between them, or all that is on the page.
PyCircuitCopy copiedFrom(const PyBoardPage& page, const py::object& components) {
    const board::Design& design = page.board.board().design();
    const electrical::Page& on = page.get();
    QSet<QUuid> ids;
    if (components.is_none()) {
        ids = electrical::idsOn(on);
    } else {
        for (const auto& c : components.cast<std::vector<PyBoardComponent>>()) {
            if (!(c.board == page.board)) {
                throw Error("The components to copy are on another board.");
            }
            const qsizetype before = ids.size();
            for (const electrical::PlacedSymbol& s : on.symbols) {
                if (s.part == c.id) {
                    ids.insert(s.id);
                }
            }
            if (ids.size() == before) {
                fail(QStringLiteral("%1 is not on this page, or was given twice.").arg(c.get().reference));
            }
        }
        ids = board::withWires(design, on, ids);
    }
    if (ids.isEmpty()) {
        throw Error("There is nothing to copy.");
    }
    return {board::excerpt(design, page.id, ids)};
}

PyPasted pasteOn(const PyBoardPage& page, const PyCircuitCopy& copied, const py::object& by, int turns, bool mirrored, const std::string& names) {
    page.get();
    if (names != "same" && names != "new") {
        throw Error("names is \"same\" or \"new\".");
    }
    const electrical::Page& from = copied.design.circuit.pages.front();
    electrical::Pose pose = electrical::about(board::middleOf(copied.design, from.id, electrical::idsOn(from)), turns & 3, mirrored);
    pose.at = pose.at + onGrid(by);
    board::BoardDocument& document = page.board.board();
    const board::Design before = document.design();
    board::Pasted pasted;
    document.transact(QStringLiteral("Paste"), [&](board::Design& design) {
        pasted = board::pasteCircuit(design, page.id, copied.design, {pose, names == "new"});
        return !pasted.items.isEmpty();
    });
    PyPasted out;
    const auto isMade = [&](const board::Component& c) { return std::ranges::find(pasted.components, c.id) != pasted.components.end(); };
    for (const board::Component& c : document.circuit().components) {
        if (isMade(c)) {
            out.components.push_back({page.board, c.id});
        }
    }
    for (const auto& [old, now] : pasted.renamed.asKeyValueRange()) {
        out.renamed.emplace(u8(old), u8(now));
    }
    for (const QString& note : board::joinedBy(before, document.design(), copied.design, pasted) + pasted.notes) {
        out.notes.push_back(u8(note));
    }
    return out;
}

py::list marksOf(const PyBoardPage& p) {
    const board::Design& design = p.board.board().design();
    const electrical::Page& page = p.get();
    py::list all;
    for (const board::PageMark& mark : board::SignalPlaces(design).marksOn(numberOf(p))) {
        const auto label = std::ranges::find(page.labels, mark.owner, &electrical::Label::id);
        const auto box = std::ranges::find(page.uses, mark.owner, &electrical::BlockUse::id);
        py::dict one;
        one["name"] = u8(label != page.labels.end() ? label->text : box != page.uses.end() ? box->name : QString());
        one["text"] = u8(mark.text.text);
        one["page"] = mark.to ? py::object(py::int_(mark.to->page + 1)) : py::none();
        one["field"] = mark.to ? u8(mark.to->field) : std::string();
        one["at"] = mark.to && !mark.to->item.isNull() ? py::object(py::make_tuple(planar::toMm(mark.to->at.x), planar::toMm(mark.to->at.y))) : py::none();
        all.append(one);
    }
    return all;
}

} // namespace

void defineOutput(py::module_& m, py::class_<PyBoard, PyDocument>& cls, py::class_<PyBoardPage>& page) {
    py::class_<PyCircuitCopy>(m, "CircuitCopy", "A circuit taken from a page with BoardPage.copied(), complete with symbols, footprints and the pages of its blocks.")
        .def("__repr__", [](const PyCircuitCopy& c) { return "<CircuitCopy, " + std::to_string(c.design.circuit.components.size()) + " components>"; });
    py::class_<PyPasted>(m, "PastedCircuit", "What BoardPage.paste() put down.")
        .def_readonly("components", &PyPasted::components, "The new components, those in blocks that came along among them.")
        .def_readonly("renamed", &PyPasted::renamed, "The signals that have a new name: {\"SDA\": \"SDA_2\"}.")
        .def_readonly("notes", &PyPasted::notes, "In words: nets it joined, and names that something else has in this design.")
        .def("__repr__", [](const PyPasted& p) { return "<PastedCircuit, " + std::to_string(p.components.size()) + " components>"; });

    page.def("copied", &copiedFrom, "components"_a = py::none(),
             "Takes along what is on the page, or these components with the wires, names and supplies between them, to paste() it anywhere: "
             "on this page, on another one or in another board.")
        .def("paste", &pasteOn, "copied"_a, "by"_a, py::kw_only(), "turns"_a = 0, "mirrored"_a = false, "names"_a = "same",
             "Puts down a circuit that was copied(), moved by (x, y) and turned about its middle. Components get the next free references. With "
             "names=\"same\" its signals join those with the same names here. With \"new\" it stands for itself: SDA becomes SDA_2. Supplies are the same "
             "either way. What the board has already is not brought twice.")
        .def_property_readonly("page_marks", &marksOf,
                               "Where signals go on, as the page shows it: a list of dicts with name, text (\"/3.B4\"), page, field and at. page is None where "
                               "the text only says how many more pages have the signal.")
        .def("export", [](const PyBoardPage& p, const py::object& path, bool colour) {
            drawing::SheetSet sheets = board::sheetsFor(p.board.board().design(), p.board.board().title(), {{numberOf(p)}, colour});
            sheets.title = p.get().name;
            write(sheets, path);
        }, "path"_a, py::kw_only(), "colour"_a = false, "Saves the page with its border and title block as a .pdf, .svg, .dxf or .png file.");
    cls.def("export", [](const PyBoard& b, const py::object& path, const std::string& quality, const py::object& tolerance,
                         bool parts, bool copper, bool plated, double minHeight) {
        const QString file = outputPath(path);
        const auto format = kernel::exportFormatFor(file.toStdWString());
        if (!format) throw Error("Use a 3D file name such as .step, .glb, .stl or .3mf.");
        const auto options = exportOptions(quality, tolerance, kernel::isMeshFormat(*format));
        const auto result = board::exportBoard(b.board().design(), file.toStdWString(), *format,
                                               {parts, copper, plated, minHeight}, options);
        if (!result.ok) throw Error(result.error);
        if (!result.warning.empty()) warn(QString::fromStdString(result.warning));
        return exported(file, result, false);
    }, "path"_a, "quality"_a = "", "tolerance"_a = py::none(), py::kw_only(), "parts"_a = true,
       "copper"_a = false, "plated"_a = true, "min_height"_a = 0.0,
       "Writes the finished board to STEP, GLB, STL or 3MF. Returns a dict with path, bodies, shapes and triangles. "
       "parts=False leaves off the components. min_height omits those shorter than this many mm. "
       "copper adds thin solids by net and layer. plated keeps the STEP finish of plated bores.");
    cls.def("export_pages", [](const PyBoard& b, const py::object& path, const py::object& pages, bool colour) {
        return write(board::sheetsFor(b.board().design(), b.board().title(), {pagesGiven(b, pages), colour}), path);
    }, "path"_a, "pages"_a = py::none(), py::kw_only(), "colour"_a = false,
       "Saves pages of the circuit and returns the files: one .pdf with links, bookmarks and texts that can be searched, or an .svg, .dxf or .png for each "
       "page. pages: \"1-3, 5\", a number, a page, or a list of them. All without it.");
}

} // namespace bl::python
