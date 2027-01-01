#include "python/Api.h"

#include "board/Library.h"
#include "board/LibraryReview.h"
#include "board/ModelFootprint.h"
#include "board/read/Parts.h"

#include <nlohmann/json.hpp>

#include <algorithm>

// The library of components for circuits: found, made, saved and placed.
namespace bl::python {
namespace {

using namespace py::literals;
using board::Libraries;
using board::Library;
using board::LibraryPart;
using board::WholePart;

// A component by itself: a copy of what the library has, or one a script makes. It changes nothing until it is saved.
struct PyLibraryPart {
    WholePart whole;
    std::string foundValue; // "10k", when it was searched for and the component is a family
    std::vector<std::string> omitted;
};

struct PyLibrary {
    QUuid id;

    const Libraries::Entry& entry() const {
        const Libraries::Entry* e = Libraries::global().entry(id);
        if (!e || !e->library) {
            throw Error("The library is not in the list any more.");
        }
        return *e;
    }
    const Library& get() const { return *entry().library; }
};

// What the library code says, as brokenliquid.Error.
template <class F> auto said(const F& f) {
    try {
        return f();
    } catch (const Error&) {
        throw;
    } catch (const py::error_already_set&) {
        throw;
    } catch (const std::exception& e) {
        fail(QString::fromUtf8(e.what()));
    }
}

nlohmann::json jsonOf(const py::handle& value) {
    return nlohmann::json::parse(py::module_::import("json").attr("dumps")(value, "allow_nan"_a = false).cast<std::string>());
}

Libraries& libraries() { // up to date: a script may just have written into one
    Libraries& all = Libraries::global();
    all.refresh();
    all.wait();
    return all;
}

PyLibraryPart partOf(const board::FoundPart& found) { return {found.library->whole(*found.part), u8(found.value)}; }

QStringList textsOf(const py::handle& value, const char* what) {
    if (py::isinstance<py::str>(value)) {
        fail(QStringLiteral("%1 is a list of texts.").arg(QLatin1String(what)));
    }
    QStringList out;
    for (const std::string& s : value.cast<std::vector<std::string>>()) {
        out << q(s);
    }
    return out;
}

void setFields(LibraryPart& part, const py::dict& fields) {
    part.fields.clear();
    for (const auto& [name, value] : fields) {
        part.fields.append({q(name.cast<std::string>()), q(py::str(value).cast<std::string>())});
    }
}
void setNumbers(LibraryPart& part, const std::vector<std::pair<std::string, std::string>>& numbers) {
    part.numbers.clear();
    for (const auto& [maker, number] : numbers) {
        part.numbers.append({q(maker), q(number)});
    }
}
void setFamily(LibraryPart& part, const std::string& key) {
    const auto family = electrical::quantityFrom(key);
    if (!family) {
        fail(QStringLiteral("family is \"\", \"resistance\", \"capacitance\", \"inductance\", \"frequency\", \"voltage\", \"current\" or \"power\", not \"%1\".").arg(q(key)));
    }
    part.family = *family;
}
void setSymbol(WholePart& whole, const py::handle& symbol) {
    said([&] {
        if (py::isinstance<py::str>(symbol)) {
            const QString name = q(symbol.cast<std::string>());
            const electrical::Symbol* standard = electrical::standardSymbols().find(name);
            if (!standard && !(whole.symbol && whole.symbol->name == name)) {
                fail(QStringLiteral("There is no symbol called %1: standard_symbols() lists them.").arg(name));
            }
            if (standard) {
                whole.symbol = std::make_shared<const electrical::Symbol>(*standard);
            }
        } else {
            whole.symbol = std::make_shared<const electrical::Symbol>(symbolGiven(symbol));
        }
        whole.part.symbol = whole.symbol->name;
    });
}

PyLibraryPart make(const std::string& name, const py::object& symbol, const std::string& description, const std::string& value,
                   const std::string& family, const py::object& words, const py::dict& fields,
                   const std::vector<std::pair<std::string, std::string>>& numbers, const std::string& dataSheet) {
    PyLibraryPart part;
    LibraryPart& own = part.whole.part;
    own.name = q(name).trimmed();
    if (own.name.isEmpty()) {
        throw Error("A component needs a name.");
    }
    own.description = q(description);
    own.value = q(value);
    own.words = textsOf(words, "words");
    own.dataSheet = q(dataSheet);
    setFamily(own, family);
    setFields(own, fields);
    setNumbers(own, numbers);
    if (!symbol.is_none()) {
        setSymbol(part.whole, symbol);
    }
    return part;
}

std::string addFootprint(PyLibraryPart& to, const py::object& footprint, const py::object& package, const std::string& density, const py::dict& pins,
                         const py::object& alone, const std::string& model) {
    return said([&] {
        board::FootprintChoice choice;
        board::Footprint made;
        if (py::isinstance<board::FootprintEdit>(footprint)) {
            if (!package.is_none() || !model.empty())
                throw Error("Give either the mounted footprint or separate body data.");
            const auto& work = footprint.cast<const board::FootprintEdit&>().work();
            auto copy = to.whole;
            board::addModel(copy, work);
            auto& options = copy.part.footprints;
            auto it = std::ranges::find(options, work.drawing.name, &board::FootprintChoice::footprint);
            if (!pins.empty()) {
                it->pins.clear();
                for (const auto& [pin, pads] : pins)
                    it->pins.append({q(py::str(pin).cast<std::string>()), textsOf(pads, "The pads of a pin")});
            }
            it->alone = textsOf(alone, "alone");
            to.whole = std::move(copy);
            return u8(work.drawing.name);
        }
        if (!package.is_none()) {
            if (py::isinstance<py::str>(package)) {
                const auto packages = board::starterPackages();
                const auto found = packages.constFind(q(package.cast<std::string>()));
                if (found == packages.cend()) {
                    fail(QStringLiteral("Unknown package. Choose a name from starter_packages() or give its dimensions."));
                }
                choice.package = *found;
            } else {
                choice.package = board::packageFrom(jsonOf(package));
            }
        }
        if (!footprint.is_none()) {
            nlohmann::json j = jsonOf(footprint);
            if (j.is_object() && !j.contains("schema")) {
                j["schema"] = board::kFootprintSchema;
            }
            made = board::footprintFrom(j);
        } else if (choice.package) {
            const std::array<const char*, 3> names{"compact", "normal", "generous"};
            const auto at = std::ranges::find(names, density);
            if (at == names.end()) {
                fail(QStringLiteral("density is \"compact\", \"normal\" or \"generous\"."));
            }
            if (py::isinstance<py::str>(package) && density == "normal") {
                made = *board::starterFootprint(*choice.package);
            } else {
                made = board::footprintOf(*choice.package, static_cast<board::Density>(at - names.begin()));
            }
        } else {
            fail(QStringLiteral("Give the dimensions of its package, or a footprint."));
        }
        if (made.name.isEmpty()) {
            fail(QStringLiteral("The footprint needs a name."));
        }
        for (const auto& [pin, pads] : pins) {
            choice.pins.append({q(py::str(pin).cast<std::string>()), textsOf(pads, "The pads of a pin")});
        }
        choice.alone = textsOf(alone, "alone");
        if (!model.empty()) {
            const QString path = pathOf(py::str(model));
            QFile file(path);
            if (!file.open(QIODevice::ReadOnly)) {
                fail(QStringLiteral("%1: %2").arg(path, file.errorString()));
            }
            choice.model = QFileInfo(path).fileName();
            to.whole.models.insert(choice.model, file.readAll());
        }
        choice.footprint = made.name;
        LibraryPart& part = to.whole.part;
        part.footprints.removeIf([&](const board::FootprintChoice& c) { return c.footprint == made.name; });
        part.footprints.append(std::move(choice));
        to.whole.footprints.insert(made.name, std::make_shared<const board::Footprint>(made));
        return u8(made.name);
    });
}

template <class C> void defineText(C& c, const char* name, QString LibraryPart::*text, const char* help) {
    c.def_property(name, [text](const PyLibraryPart& p) { return u8(p.whole.part.*text); },
                   [text](PyLibraryPart& p, const std::string& s) { p.whole.part.*text = q(s); }, help);
}

} // namespace

electrical::Symbol symbolGiven(const py::handle& dict) {
    return said([&] {
        nlohmann::json j = jsonOf(dict);
        if (j.is_object() && !j.contains("schema")) {
            j["schema"] = electrical::kSymbolSchema;
        }
        return electrical::symbolFrom(j);
    });
}

// For page.place(): what a script gave as the component, if it is one of a library.
const WholePart* libraryPart(const py::handle& given, std::string* value) {
    if (!py::isinstance<PyLibraryPart>(given)) {
        return nullptr;
    }
    const auto& part = given.cast<const PyLibraryPart&>();
    *value = part.foundValue;
    return &part.whole;
}

static py::list issues(const board::LibraryIssues& list) {
    py::list result;
    for (const auto& issue : list)
        result.append(py::dict("part"_a = u8(issue.part), "area"_a = u8(issue.area),
                               "item"_a = u8(issue.item), "reason"_a = u8(issue.reason)));
    return result;
}

void defineLibraryReview(py::class_<PyBoard, PyDocument>& cls) {
    cls.def("library_check", [](const PyBoard& b) {
        return said([&] { return issues(board::checkCopies(b.board().design())); });
    }, "Checks the copies in this design. Each finding gives part, area, item and reason.");
    cls.def("library_changes", [](const PyBoard& b) {
        return said([&] {
            py::list result;
            const board::LibraryReview review(b.board().design(), libraries());
            for (const auto& change : review.changes()) {
                py::list refs, details;
                for (const auto& ref : change.references) refs.append(u8(ref));
                for (const auto& d : change.differences)
                    details.append(py::dict("area"_a = u8(d.area), "item"_a = u8(d.item),
                                            "before"_a = u8(d.before), "after"_a = u8(d.after)));
                result.append(py::dict("name"_a = u8(change.name), "references"_a = refs,
                                       "differences"_a = details, "problem"_a = u8(change.problem)));
            }
            return result;
        });
    }, "Lists what is different in the libraries now: name, references, problem and differences, each with area, item, "
       "before and after. The areas wire, pad and track say what an update would do: pins that leave their wire, and "
       "pads that move and track ends that miss them once the layout follows. With a problem it cannot be updated.");
    cls.def("update_from_library", [](const PyBoard& b, const py::object& only) {
        return said([&] {
            std::optional<QSet<QString>> names;
            if (!only.is_none()) {
                const auto list = textsOf(only, "only");
                names.emplace(list.begin(), list.end());
            }
            auto& doc = b.board();
            return board::LibraryReview(doc.design(), libraries()).apply(doc, names);
        });
    }, "only"_a = py::none(), "Updates saved components by name in one undo step. None takes all available "
       "changes. Returns the count. Placed footprints stay as they are until update_from_schematic().");
    cls.def("save_to_library", [](const PyBoard& b, const std::string& name, const py::object& library, bool replace) {
        return said([&] {
            const QUuid id = library.is_none() ? QUuid() : library.cast<PyLibrary>().id;
            return board::publishCopy(b.board().design(), q(name), libraries(), id, replace);
        });
    }, "name"_a, "library"_a = py::none(), py::kw_only(), "replace"_a = false,
       "Copies a saved component to a library (None for your own). Returns False if unchanged. "
       "Replacing different content requires replace=True.");
}

void defineLibrary(py::module_& m) {
    m.def("starter_packages", [] {
        std::vector<std::string> names;
        for (const auto& key : board::starterPackages().keys()) names.push_back(u8(key));
        return names;
    }, "Names of built-in packages for LibraryPart.add_footprint(package=...). Check dimensions and pin order against your device.");
    py::class_<PyLibraryPart> part(m, "LibraryPart",
                                   "A component as a library has it: a symbol, footprints with their 3D bodies, and which pin is which pad. "
                                   "It is a copy: changing it changes no library until it is saved.");
    py::class_<PyLibrary> library(m, "Library", "A folder of components: small JSON files that can be shared, or kept in version control.");
    part.def("check", [](const PyLibraryPart& p) {
        return said([&] { return issues(board::checkPart(p.whole)); });
    }, "Checks the component and its drawings. Each finding gives part, area, item and reason.");
    library.def("check", [](const PyLibrary& l) {
        return said([&] {
            libraries();
            return issues(board::checkLibrary(l.get()));
        });
    }, "Checks the library on disk. Each finding gives part, area, item and reason.");
    part.def(py::init(&make), "name"_a, py::kw_only(), "symbol"_a = py::none(), "description"_a = "", "value"_a = "", "family"_a = "",
             "words"_a = py::list(), "fields"_a = py::dict(), "numbers"_a = std::vector<std::pair<std::string, std::string>>(), "data_sheet"_a = "",
             "symbol: a name from standard_symbols(), or a dictionary like a symbol file. family: \"resistance\", \"capacitance\" and so on "
             "for a component that stands for all values of its kind; the value is then given when it is placed. words: to find it by. "
             "fields: what else is known of it, such as {\"Tolerance\": \"1%\"}. numbers: a list of (maker, part number).");
    defineText(part, "name", &LibraryPart::name, "Unique in its library.");
    defineText(part, "description", &LibraryPart::description, "One line for people.");
    defineText(part, "value", &LibraryPart::value, "What a placed one gets as its value.");
    defineText(part, "data_sheet", &LibraryPart::dataSheet, "A web address.");
    defineText(part, "part_file", &LibraryPart::partFile, "Path of the mechanical part. A relative path starts in the library folder.");
    part.def_property("electrical", [](const PyLibraryPart& p) {
        const auto& part = p.whole.part;
        doc::ElectricalData data{part.electrical};
        if (!part.numbers.empty()) {
            data.maker = part.numbers.front().maker;
            data.number = part.numbers.front().number;
        }
        data.description = part.description;
        return py::module_::import("json").attr("loads")(doc::electricalJson(data).dump());
    }, [](PyLibraryPart& p, const py::dict& input) {
        said([&] {
            const auto data = doc::electricalFrom(jsonOf(input));
            auto& item = p.whole.part;
            item.electrical = data.spec;
            if (input.contains("description")) item.description = data.description;
            if (input.contains("number") || input.contains("maker")) {
                if (item.numbers.empty()) item.numbers.append(board::MakerNumber{});
                if (input.contains("number")) item.numbers.front().number = data.number;
                if (input.contains("maker")) item.numbers.front().maker = data.maker;
            }
        });
    }, "Catalogue data as in part.electrical. The preferred maker and number and the description are shared with the circuit entry. Pins stay on the mechanical part.");
    defineText(part, "built", &LibraryPart::built, "Who has built a board with it, and when. \"\": nobody that we know of.");
    part.def_property("family", [](const PyLibraryPart& p) { return std::string(electrical::keyOf(p.whole.part.family)); },
                      [](PyLibraryPart& p, const std::string& key) { setFamily(p.whole.part, key); })
        .def_property("symbol", [](const PyLibraryPart& p) { return u8(p.whole.part.symbol); },
                      [](PyLibraryPart& p, const py::object& s) { setSymbol(p.whole, s); }, "The name of its symbol. Takes a dictionary like a symbol file as well.")
        .def_property("words", [](const PyLibraryPart& p) {
            std::vector<std::string> all;
            for (const QString& w : p.whole.part.words) {
                all.push_back(u8(w));
            }
            return all;
        }, [](PyLibraryPart& p, const py::object& words) { p.whole.part.words = textsOf(words, "words"); }, "To find it by, besides its name and what else it says.")
        .def_property("fields", [](const PyLibraryPart& p) {
            py::dict all;
            for (const board::Field& f : p.whole.part.fields) {
                all[py::str(u8(f.name))] = u8(f.value);
            }
            return all;
        }, [](PyLibraryPart& p, const py::dict& fields) { setFields(p.whole.part, fields); }, "What else is known of it, by name. A copy: set it again to change it.")
        .def_property("numbers", [](const PyLibraryPart& p) {
            std::vector<std::pair<std::string, std::string>> all;
            for (const board::MakerNumber& n : p.whole.part.numbers) {
                all.emplace_back(u8(n.maker), u8(n.number));
            }
            return all;
        }, [](PyLibraryPart& p, const std::vector<std::pair<std::string, std::string>>& numbers) { setNumbers(p.whole.part, numbers); },
           "A list of (maker, part number), the preferred one first.")
        .def_property_readonly("footprints", [](const PyLibraryPart& p) {
            std::vector<std::string> all;
            for (const board::FootprintChoice& c : p.whole.part.footprints) {
                all.push_back(u8(c.footprint));
            }
            return all;
        }, "The names of its footprints. The first is the usual one.")
        .def("add_footprint", &addFootprint, "footprint"_a = py::none(), py::kw_only(), "package"_a = py::none(), "density"_a = "normal",
             "pins"_a = py::dict(), "alone"_a = py::list(), "model"_a = "",
             "Adds a footprint, in place of one with its name, and returns the name. package: a name from starter_packages(), such as 'SOIC-8', "
             "or the dimensions from the data sheet, in mm, such "
             "as {\"name\": \"0603\", \"kind\": \"chip\", \"span\": [1.5, 1.7], \"foot\": [0.1, 0.5], \"leadWidth\": [0.7, 0.9], \"height\": [0.35, 0.55]}; "
             "the footprint and the 3D body are worked out from them. kind: chip, moulded, small-outline, quad, no-lead-two, no-lead-four, "
             "ball-grid, dual-in-line, header, upright or lying. density: how much room for solder: \"compact\", \"normal\" or \"generous\". "
             "Or footprint: a dictionary like a footprint file. pins: which pads a pin has where its number is not that of the pad, such as "
             "{\"3\": [\"3\", \"5\"]}; alone: pads that belong to no pin; model: a file with the 3D body. "
             "Pass a mounted Footprint directly to include its saved model copy.")
        .def_readonly("omitted", &PyLibraryPart::omitted, "What could not be brought in when reading files.")
        .def_property_readonly("library_checks", [](const PyLibraryPart& p) {
            return said([&] {
                std::vector<std::string> all;
                for (const auto& fault : board::read::Imported{p.whole, {}}.problems()) all.push_back(u8(fault));
                return all;
            });
        }, "The checks of the component, its symbol and its footprints together.")
        .def_property_readonly("problems", [](const PyLibraryPart& p) {
            std::vector<std::string> all;
            for (const QString& fault : board::faultsOf(p.whole)) {
                all.push_back(u8(fault));
            }
            return all;
        }, "What is missing, or does not fit together, in words. Empty: it can be used as it is.")
        .def("save", [](const PyLibraryPart& p, const py::object& library) {
            return said([&] {
                const QUuid id = library.is_none() ? QUuid() : library.cast<PyLibrary>().id;
                return PyLibrary{libraries().save(p.whole, id)};
            });
        }, "library"_a = py::none(), "Saves it in a library, in place of one with its name, and returns the library. None: your own.")
        .def("__repr__", [](const PyLibraryPart& p) { return "<LibraryPart " + u8(p.whole.part.name) + ">"; });

    library.def_property_readonly("name", [](const PyLibrary& l) { return u8(l.get().name()); })
        .def_property_readonly("folder", [](const PyLibrary& l) { return u8(l.get().folder()); })
        .def_property_readonly("read_only", [](const PyLibrary& l) { return l.get().readOnly(); }, "The one that comes with the program cannot be changed.")
        .def_property_readonly("problems", [](const PyLibrary& l) {
            std::vector<std::string> all;
            if (!l.get().problem().isEmpty()) {
                all.push_back(u8(l.get().problem()));
            }
            for (const QString& fault : l.get().faults()) {
                all.push_back(u8(fault));
            }
            return all;
        }, "Why it cannot be read, or which files in it cannot be used.")
        .def_property_readonly("parts", [](const PyLibrary& l) {
            std::vector<std::string> all;
            for (const auto& p : l.get().parts()) {
                all.push_back(u8(p->name));
            }
            return all;
        }, "The names of its components.")
        .def("part", [](const PyLibrary& l, const std::string& name) {
            libraries();
            const auto found = l.get().find(q(name));
            if (!found) {
                fail(QStringLiteral("There is no component called %1 in this library.").arg(q(name)));
            }
            return PyLibraryPart{l.get().whole(*found), {}};
        }, "name"_a, "A copy of a component.")
        .def("delete", [](const PyLibrary& l, const std::string& name) {
            said([&] { libraries().remove(board::PartKey{l.id, q(name)}); });
        }, "name"_a, "Deletes a component's file. Its symbol and footprints stay, for others that use them.")
        .def("remove", [](const PyLibrary& l) {
            l.entry();
            Libraries::global().remove(l.id);
        }, "Takes the library off the list. The folder stays as it is.")
        .def("__eq__", [](const PyLibrary& a, const PyLibrary& b) { return a.id == b.id; }, py::is_operator())
        .def("__hash__", [](const PyLibrary& l) { return qHash(l.id); })
        .def("__repr__", [](const PyLibrary& l) { return reprOf("Library", [&] { return "<Library '" + u8(l.get().name()) + "'>"; }); });

    m.def("import_parts", [](const py::object& files) {
        return said([&] {
            QStringList paths;
            if (py::isinstance<py::list>(files) || py::isinstance<py::tuple>(files)) {
                for (const auto& file : files) paths << pathOf(file);
            } else paths << pathOf(files);
            std::vector<PyLibraryPart> all;
            for (auto& p : board::read::importParts(paths)) {
                auto& part = all.emplace_back();
                part.whole = std::move(p.whole);
                for (const auto& note : p.omitted) part.omitted.push_back(u8(note));
            }
            return all;
        });
    }, "files"_a, "Read symbols, footprints and accompanying STEP files from one path, a list of paths or a ZIP. "
       "Returns unsaved LibraryPart objects. Check omitted and library_checks before saving. Files keep their owners' terms.");
    m.def("libraries", [] {
        std::vector<PyLibrary> all;
        for (const Libraries::Entry& e : libraries().entries()) {
            if (!e.id.isNull()) { // your own has none until something is saved in it
                all.push_back({e.id});
            }
        }
        return all;
    }, "The libraries of components: the program's own, yours, and those that were added.");
    m.def("add_library", [](const py::object& folder, const std::string& name) {
        return said([&] { return PyLibrary{libraries().add(pathOf(folder), q(name))}; });
    }, "folder"_a, "name"_a = "", "Adds a folder of components to the list, and returns it. A folder that is none yet becomes an empty one with this name. "
                                  "It is found again when it is moved nearby.");
    m.def("find_parts", [](const std::string& text, int most) {
        std::vector<PyLibraryPart> all;
        for (const board::FoundPart& found : libraries().search(q(text))) {
            if (static_cast<int>(all.size()) >= most) {
                break;
            }
            all.push_back(partOf(found));
        }
        return all;
    }, "text"_a, "most"_a = 20, "Components in which every word is found, the best first. Words are parts of names, makers' numbers, sizes and values: "
                                "\"10k 0603\" finds resistors of that size, and placing one gives it the value 10k.");
    m.def("library_part", [](const std::string& name) {
        const auto found = libraries().find(q(name));
        if (!found) {
            fail(QStringLiteral("No library has a component called %1: see find_parts().").arg(q(name)));
        }
        return partOf(*found);
    }, "name"_a, "A copy of the component with this name, from the first library that has it: yours, those that were added, the program's.");
}

} // namespace bl::python
