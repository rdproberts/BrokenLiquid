#include "python/Api.h"

#include "doc/Configurations.h"
#include "doc/Equations.h"
#include "doc/Rebuild.h"

namespace bl::python {
namespace {

using Rows = std::vector<doc::Configuration>;

void replace(const PyPart& p, Rows rows) {
    if (const auto reason = doc::validateConfigurations(p.part().model(), rows); !reason.isEmpty()) {
        fail(reason);
    }
    p.part().transact(QStringLiteral("Configurations"), [&](doc::PartModel& m) {
        m.configurations = std::move(rows);
        if (!doc::configuration(m, m.activeConfiguration)) {
            m.activeConfiguration = m.configurations.front().name;
        }
        return true;
    });
}

doc::Configuration rowOf(const PyPart& p, const std::string& name, const py::dict& overrides) {
    doc::Configuration row{q(name), {}};
    const auto values = doc::modelValues(p.part().model());
    for (const auto& item : overrides) {
        const auto key = q(py::str(item.first).cast<std::string>());
        QString text = q(py::str(item.second).cast<std::string>());
        if (!py::isinstance<py::str>(item.second)) {
            for (const auto& value : values) {
                if (value.name == key && value.kind == doc::ModelValue::Kind::Length) {
                    text += QStringLiteral("mm");
                }
            }
        }
        if (!text.isEmpty()) {
            row.cells.insert(key, text);
        }
    }
    return row;
}

// Builds the row `name` aside, and says what does not build with it: a row is otherwise built when it is chosen.
void warnOfRow(const PyPart& p, const QString& name) {
    const doc::PartModel& m = p.part().model();
    QStringList bad;
    if (m.activeConfiguration == name) {
        bad = doc::partProblems(m);
    } else {
        doc::PartModel trial = m;
        trial.activeConfiguration = name;
        doc::rebuild(trial, &m);
        bad = doc::partProblems(trial);
    }
    if (!bad.isEmpty()) {
        warn(QStringLiteral("%1 does not build. %2").arg(name, bad.join(QLatin1Char(' '))));
    }
}

} // namespace

void defineConfigurations(py::class_<PyPart, PyDocument>& cls) {
    using namespace py::literals;
    cls.def_property_readonly("configurations", [](const PyPart& p) {
        py::dict result;
        for (const auto& row : p.part().model().configurations) {
            py::dict cells;
            for (auto it = row.cells.cbegin(); it != row.cells.cend(); ++it) {
                cells[py::str(u8(it.key()))] = u8(it.value());
            }
            result[py::str(u8(row.name))] = cells;
        }
        return result;
    }, "A copy of the table, keyed by configuration name, with cell values as text.")
    .def_property("active_configuration", [](const PyPart& p) { return u8(p.part().model().activeConfiguration); },
        [](const PyPart& p, const std::string& name) {
            p.part().transact(QStringLiteral("Activate Configuration"), [&](doc::PartModel& m) {
                if (!doc::configuration(m, q(name))) {
                    throw Error("Choose an existing configuration.");
                }
                m.activeConfiguration = q(name);
                return true;
            }, [](const doc::PartModel& m) {
                if (!m.configurationError.isEmpty()) {
                    fail(m.configurationError);
                }
                return true;
            });
        }, "Read or switch the current configuration by name.")
    .def("add_configuration", [](const PyPart& p, const std::string& name, const py::dict& overrides, bool check) {
        auto rows = p.part().model().configurations;
        rows.push_back(rowOf(p, name, overrides));
        replace(p, std::move(rows));
        if (check) {
            warnOfRow(p, q(name));
        }
    }, "name"_a, "overrides"_a = py::dict(), py::kw_only(), "check"_a = true,
       "Add a row. Keys are dimensions (numeric lengths in mm), variables, suppress:Feature, material or "
       "property:Name. For example, add_configuration('Short', {'Box1.Width': 20, 'suppress:Hole1': True}). "
       "It is built once, with a warning if something in it fails; check=False leaves that until it is chosen.")
    .def("set_configuration", [](const PyPart& p, const std::string& name, const py::dict& overrides, bool check) {
        auto rows = p.part().model().configurations;
        for (auto& row : rows) {
            if (row.name == q(name)) {
                row = rowOf(p, name, overrides);
                replace(p, std::move(rows));
                if (check) {
                    warnOfRow(p, q(name));
                }
                return;
            }
        }
        throw Error("Choose an existing configuration.");
    }, "name"_a, "overrides"_a, py::kw_only(), "check"_a = true,
       "Replace the overrides of a row. Omitted cells inherit the part values. `check` as in add_configuration().")
    .def("delete_configuration", [](const PyPart& p, const std::string& name) {
        auto rows = p.part().model().configurations;
        if (!std::erase_if(rows, [&](const auto& row) { return row.name == q(name); })) {
            throw Error("Choose an existing configuration.");
        }
        replace(p, std::move(rows));
    }, "name"_a, "Remove a row. Deleting the active row activates the first remaining row.")
    .def("import_configurations", [](const PyPart& p, const std::string& path) {
        Rows rows;
        QString error;
        if (!doc::readConfigurations(p.part().model(), q(path), rows, error)) {
            fail(error);
        }
        replace(p, std::move(rows));
    }, "path"_a, "Replace the table from a CSV file as spreadsheets write it, with commas, semicolons or tabs. The first column is "
       "Configuration.")
    .def("export_configurations", [](const PyPart& p, const std::string& path) {
        QString error;
        if (!doc::writeConfigurations(p.part().model().configurations, outputPath(py::str(path)), error)) {
            fail(error);
        }
    }, "path"_a, "Write the configuration table to CSV. Blank cells inherit the part value.");
}

} // namespace bl::python
