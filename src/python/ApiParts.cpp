// The references of a board's components, their pieces, and its parts list.

#include "python/ApiBoardParts.h"

#include "board/Numbering.h"
#include "board/PartsTable.h"
#include "board/Pieces.h"

#include <QSaveFile>

namespace bl::python {
namespace {

using namespace py::literals;
namespace column = board::column;

// Columns by their words. "Part number" and "part number" are "part_number" too.
QString columnFrom(const QString& name) {
    const QString word = name.trimmed().toLower().replace(u' ', u'_');
    for (const QString& key : {column::kReferences, column::kQuantity, column::kValue, column::kPartNumber, column::kMaker, column::kAlternatives,
                               column::kFootprint, column::kDescription, column::kComponent, column::kDoNotFit, column::kPage}) {
        if (word == key) {
            return key;
        }
    }
    if (name.trimmed().isEmpty()) {
        throw Error("A column needs a name.");
    }
    return name.trimmed();
}
QStringList columnsFrom(const std::vector<std::string>& names) {
    QStringList all;
    for (const std::string& name : names) {
        all << columnFrom(q(name));
    }
    all.removeDuplicates();
    if (all.isEmpty()) {
        throw Error("A parts list needs a column.");
    }
    return all;
}

QList<QUuid> idsOf(const PyBoard& b, const py::handle& given) {
    std::vector<PyBoardComponent> all;
    if (py::isinstance<PyBoardComponent>(given)) {
        all.push_back(given.cast<PyBoardComponent>());
    } else {
        all = given.cast<std::vector<PyBoardComponent>>();
    }
    QList<QUuid> ids;
    for (const PyBoardComponent& c : all) {
        if (!(c.board == b)) {
            throw Error("That component is on another board.");
        }
        c.get();
        ids << c.id;
    }
    return ids;
}

// "CT-1 (Contoso)", ("CT-1", "Contoso"), or a list of these, as the parts list writes them.
QString alternativesFrom(const py::handle& given) {
    if (py::isinstance<py::str>(given)) {
        return q(given.cast<std::string>());
    }
    QList<board::MakerNumber> all;
    for (const py::handle one : given) {
        if (py::isinstance<py::str>(one)) {
            all += board::makerNumbersFrom(q(one.cast<std::string>()));
            continue;
        }
        const auto pair = one.cast<std::vector<std::string>>();
        if (pair.size() != 2) {
            throw Error("An alternative is a part number, or a part number and its maker.");
        }
        all.append({q(pair[1]), q(pair[0])});
    }
    return board::textOf(all);
}

QString cellFrom(const QString& key, const py::handle& value) {
    if (key == column::kAlternatives) {
        return alternativesFrom(value);
    }
    if (py::isinstance<py::bool_>(value)) {
        return value.cast<bool>() ? QStringLiteral("yes") : QStringLiteral("no");
    }
    return value.is_none() ? QString() : q(py::str(value).cast<std::string>());
}

void setCells(const PyBoard& b, const QList<QUuid>& components, const std::vector<std::pair<QString, QString>>& cells, const QString& label) {
    b.board().transact(label, [&](board::Design& design) {
        for (const auto& [key, text] : cells) {
            if (const QString problem = board::setCell(design, components, key, text); !problem.isEmpty()) {
                fail(problem);
            }
        }
        return true;
    });
}

board::NumberingRule ruleFrom(const board::Circuit& circuit, const py::object& order, const py::object& first, const py::object& starts) {
    board::NumberingRule rule = circuit.numbering;
    const auto number = [](const py::handle& given) {
        const int n = given.cast<int>();
        if (n < 0 || n > board::kLastStart) {
            throw Error("References start with a number from 0 to 1000000.");
        }
        return n;
    };
    if (!order.is_none()) {
        const auto word = order.cast<std::string>();
        if (word != "rows" && word != "columns") {
            throw Error("order is \"rows\", row after row from the top, or \"columns\", column after column from the left.");
        }
        rule.down = word == "columns";
    }
    if (!first.is_none()) {
        rule.first = number(first);
        rule.byPage = false;
    }
    if (py::isinstance<py::bool_>(starts)) {
        rule.byPage = starts.cast<bool>();
    } else if (!starts.is_none()) {
        rule.byPage = true;
        for (const auto& [which, start] : starts.cast<py::dict>()) {
            const auto& pages = circuit.pages;
            qsizetype at = -1;
            if (py::isinstance<PyBoardPage>(which)) {
                at = board::pageAt(circuit, which.cast<PyBoardPage>().id);
            } else if (py::isinstance<py::int_>(which)) {
                at = which.cast<int>() - 1;
            } else {
                const auto it = std::ranges::find(pages, q(which.cast<std::string>()), &electrical::Page::name);
                at = it == pages.end() ? -1 : it - pages.begin();
            }
            if (at < 0 || at >= pages.size()) {
                fail(QStringLiteral("There is no page %1.").arg(q(py::str(which).cast<std::string>())));
            }
            rule.pages.insert(pages.at(at).id, number(start));
        }
    }
    return rule;
}

const board::SymbolPiece& pieceOf(const std::vector<board::SymbolPiece>& all, const PyBoardComponent& c, int unit) {
    if (unit < 1 || unit > static_cast<int>(all.size())) {
        fail(QStringLiteral("%1 has %2 units.").arg(c.get().reference).arg(all.size()));
    }
    return all[static_cast<std::size_t>(unit - 1)];
}

} // namespace

void defineParts(py::class_<PyBoard, PyDocument>& cls, py::class_<PyBoardPage>& page, py::class_<PyBoardComponent>& component) {
    component
        .def_property("locked", [](const PyBoardComponent& c) { return c.get().locked; },
                      [](const PyBoardComponent& c, bool on) { c.edit(QStringLiteral("Lock"), [&](auto& x) { x.locked = on; }); },
                      "Whether it keeps its reference when the components are numbered again.")
        .def_property("alternatives", [](const PyBoardComponent& c) {
            std::vector<std::pair<std::string, std::string>> all;
            for (const board::MakerNumber& n : board::alternativesOf(c.board.board().design(), c.get())) {
                all.emplace_back(u8(n.number), u8(n.maker));
            }
            return all;
        }, [](const PyBoardComponent& c, const py::object& all) {
            setCells(c.board, {(c.get(), c.id)}, {{column::kAlternatives, alternativesFrom(all)}}, QStringLiteral("Alternatives"));
        }, "What can be fitted instead: a list of (part number, maker). Without any of its own, the other numbers of its library component.")
        .def("set_field", [](const PyBoardComponent& c, const std::string& name, const py::object& value) {
            const QString field = q(name).trimmed();
            if (field.isEmpty()) {
                throw Error("A field needs a name.");
            }
            c.edit(QStringLiteral("Edit %1").arg(c.get().reference), [&](board::Component& x) {
                const auto same = [&](const board::Field& f) { return f.name.compare(field, Qt::CaseInsensitive) == 0; };
                if (value.is_none()) {
                    x.fields.removeIf(same);
                } else if (const auto it = std::ranges::find_if(x.fields, same); it != x.fields.end()) {
                    it->value = cellFrom(field, value);
                } else {
                    x.fields.append({field, cellFrom(field, value)});
                }
            });
        }, "name"_a, "value"_a, "Sets what is known of it under this name, or takes it away with None.")
        .def_property_readonly("units", [](const PyBoardComponent& c) {
            const board::Design& design = c.board.board().design();
            const board::Component& own = c.get();
            std::vector<std::tuple<int, std::string, py::object>> all;
            for (const board::SymbolPiece& piece : board::piecesOf(design, c.id)) {
                all.emplace_back(piece.unit, u8(board::nameOf(design, own, piece.unit)),
                                 piece.isPlaced() ? py::cast(PyBoardPage{c.board, piece.page}) : py::none());
            }
            return all;
        }, "The pieces it is drawn in: a list of (unit, name, page), such as (2, \"U1B\", <BoardPage>). page is None for one that is not placed yet.")
        .def("swap", [](const PyBoardComponent& c, int unit, const PyBoardComponent& other, int otherUnit) {
            const board::Design& design = c.board.board().design();
            if (!(c.board == other.board)) {
                throw Error("That component is on another board.");
            }
            const auto mine = board::piecesOf(design, (c.get(), c.id)), theirs = board::piecesOf(design, (other.get(), other.id));
            const board::SymbolPiece one = pieceOf(mine, c, unit), two = pieceOf(theirs, other, otherUnit);
            if (!one.isPlaced() && !two.isPlaced()) {
                throw Error("Neither of them is placed.");
            }
            c.board.board().transact(QStringLiteral("Swap Pieces"), [&](board::Design& next) {
                const board::Swapped done = one.isPlaced() ? board::swapPieces(next, one.symbol, two) : board::swapPieces(next, two.symbol, one);
                if (!done.problem.isEmpty()) {
                    fail(done.problem);
                }
                return true;
            });
        }, "unit"_a, "other"_a, "other_unit"_a,
           "Lets two pieces with the same pins change places: two gates of one component, or of two of a kind. The wires stay where they are. "
           "One that is not placed yet takes the other's place.");

    page.def("place_parts_list", [](const PyBoardPage& p, const py::object& at) {
            const board::Design& design = p.board.board().design();
            const planar::Point corner = at.is_none() ? board::tableCorner(design, p.get()) : onGrid(at);
            const QUuid id = QUuid::createUuid();
            p.board.board().transact(QStringLiteral("Parts List on Page"), [&](board::Design& next) {
                next.circuit.pages[board::pageAt(next.circuit, p.id)].tables.append({id, corner});
                return true;
            });
            return board::partsTables(p.board.board().design()).back().left;
        }, "at"_a = py::none(),
           "Puts the parts list on the page as a table, with its upper left corner there. It goes on in the next one of the board where it does not "
           "fit; returns how many rows are on none.")
        .def("remove_parts_list", [](const PyBoardPage& p) {
            p.get();
            p.board.board().transact(QStringLiteral("Delete"), [&](board::Design& next) {
                next.circuit.pages[board::pageAt(next.circuit, p.id)].tables.clear();
                return true;
            });
        }, "Takes the tables with the parts list off the page.");

    cls.def("parts_list", [](const PyBoard& b, bool grouped) {
           const board::Design& design = b.board().design();
           py::list all;
           const auto rows = board::partsOf(design, design.list.notFitted, grouped ? board::PartsBy::Kind : board::PartsBy::Part);
           for (const board::PartsRow& row : rows) {
               py::dict o;
               const auto put = [&](const QString& key) { o[py::str(u8(key))] = u8(board::cellOf(design, row, key)); };
               o["references"] = [&] {
                   std::vector<std::string> names;
                   for (const QString& name : row.references) {
                       names.push_back(u8(name));
                   }
                   return names;
               }();
               o["quantity"] = row.uses.size();
               for (const QString& key : {column::kValue, column::kPartNumber, column::kMaker, column::kAlternatives, column::kFootprint, column::kDescription, column::kComponent}) {
                   put(key);
               }
               o["do_not_fit"] = !row.fitted;
               for (const QString& key : design.list.columns) {
                   if (!o.contains(u8(key))) {
                       put(key);
                   }
               }
               std::vector<PyBoardComponent> components;
               for (const QUuid& id : row.components()) {
                   components.push_back({b, id});
               }
               o["components"] = components;
               all.append(o);
           }
           return all;
       }, py::kw_only(), "grouped"_a = true,
           "The rows of the parts list as dictionaries: \"references\", \"quantity\", \"value\", \"part_number\", \"maker\", \"alternatives\", \"footprint\", "
           "\"description\", \"component\", \"do_not_fit\", and \"components\", which can be given to set_parts(). Parts that are the same stand in one row: "
           "\"100n\" and \"0.1 µF\" are. They are sorted by kind and size. grouped=False: a row for each component.")
        .def_property("parts_columns", [](const PyBoard& b) {
            std::vector<std::string> all;
            for (const QString& key : b.board().design().list.columns) {
                all.push_back(u8(key));
            }
            return all;
        }, [](const PyBoard& b, const std::vector<std::string>& names) {
            const QStringList columns = columnsFrom(names);
            b.board().transact(QStringLiteral("Columns"), [&](board::Design& design) { design.list.columns = columns; return true; });
        }, "What tables on pages and exported files show, in this order: the words of parts_list(), \"page\", or the name of a field such as \"Tolerance\".")
        .def_property("list_not_fitted", [](const PyBoard& b) { return b.board().design().list.notFitted; },
                      [](const PyBoard& b, bool on) { b.board().transact(QStringLiteral("Parts List"), [&](board::Design& design) { design.list.notFitted = on; return true; }); },
                      "Whether the parts list has the parts that are not fitted, in rows of their own at the end.")
        .def("parts_list_problems", [](const PyBoard& b) {
            const board::Design& design = b.board().design();
            std::vector<std::string> all;
            for (const QString& text : board::remarksOn(design, board::partsOf(design, design.list.notFitted), design.list.columns)) {
                all.push_back(u8(text));
            }
            return all;
        }, "What to look at before parts are bought, in words: one part number for different things, or rows that look the same.")
        .def("export_parts_list", [](const PyBoard& b, const py::object& path, const std::optional<std::vector<std::string>>& columns) {
            const QString to = outputPath(path);
            board::PartsSetup setup = b.board().design().list;
            if (columns) {
                setup.columns = columnsFrom(*columns);
            }
            const QByteArray data = board::partsCsv(b.board().design(), setup);
            QSaveFile file(to);
            if (!file.open(QIODevice::WriteOnly) || file.write(data) != data.size() || !file.commit()) {
                fail(QStringLiteral("Cannot write %1: %2").arg(to, file.errorString()));
            }
        }, "path"_a, "columns"_a = py::none(), "Saves the parts list as a CSV file for spreadsheets, with the columns of parts_columns or these.")
        .def("set_parts", [](const PyBoard& b, const py::object& components, const py::kwargs& values) {
            std::vector<std::pair<QString, QString>> cells;
            for (const auto& [name, value] : values) {
                if (const auto word = name.cast<std::string>(); word == "fields") {
                    for (const auto& [field, text] : value.cast<py::dict>()) {
                        const QString own = q(py::str(field).cast<std::string>());
                        if (columnFrom(own) != own.trimmed()) {
                            fail(QStringLiteral("%1 is no field: give it by its own name.").arg(own));
                        }
                        cells.emplace_back(own.trimmed(), cellFrom(own, text));
                    }
                } else {
                    static const QStringList known{column::kValue, column::kPartNumber, column::kMaker, column::kAlternatives, column::kFootprint, column::kDoNotFit, column::kLocked};
                    if (!known.contains(q(word))) {
                        fail(QStringLiteral("set_parts() takes %1 and fields, not %2.").arg(known.join(QStringLiteral(", ")), q(word)));
                    }
                    cells.emplace_back(q(word), cellFrom(q(word), value));
                }
            }
            setCells(b, idsOf(b, components), cells, QStringLiteral("Edit Parts"));
        }, "components"_a,
           "Changes several components at once, as one undo step: set_parts(row[\"components\"], part_number=\"CT-100N\", maker=\"Contoso\"). Takes value, "
           "part_number, maker, alternatives, footprint, do_not_fit, locked, and fields={\"Tolerance\": \"1%\"}.")
        .def("number_components", [](const PyBoard& b, bool newOnly, const py::object& order, const py::object& first, const py::object& starts, bool preview) {
            board::Design draft = b.board().design();
            draft.circuit.numbering = ruleFrom(draft.circuit, order, first, starts);
            const auto parts = board::renumbered(draft, newOnly ? board::Renumber::New : board::Renumber::All);
            std::vector<std::tuple<PyBoardComponent, std::string, std::string>> all;
            for (const board::Renumbered& part : parts) {
                if (part.changes()) {
                    all.emplace_back(PyBoardComponent{b, part.component}, u8(part.before), u8(part.after));
                }
            }
            if (!preview) {
                b.board().transact(QStringLiteral("Number Components"), [&](board::Design& design) {
                    design.circuit.numbering = draft.circuit.numbering;
                    board::renumber(design.circuit, parts);
                    return true;
                });
            }
            return all;
        }, "new_only"_a = false, py::kw_only(), "order"_a = py::none(), "first"_a = py::none(), "page_starts"_a = py::none(), "preview"_a = false,
           "Gives the components their references again by where they stand, and returns what changed: a list of (component, before, after). Connections and "
           "the layout stay. Locked ones and names such as \"MAINS\" are kept. new_only: only those placed since the last time, without a number, or doubled. "
           "order: \"rows\" or \"columns\". page_starts: {page: first number}, or True for 101, 201 and so on. The board remembers these. preview: changes nothing.")
        .def_property_readonly("doubled_references", [](const PyBoard& b) {
            std::vector<std::string> all;
            for (const QString& name : board::doubledReferences(b.board().circuit())) {
                all.push_back(u8(name));
            }
            return all;
        }, "References that several components have.");
}

} // namespace bl::python
