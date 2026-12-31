#include "electrical/Reports.h"

#include "assembly/AssemblyRebuild.h"
#include "core/NameOrder.h"
#include "doc/Csv.h"
#include "doc/Document.h"
#include "doc/Route.h"
#include "drawing/Annotations.h"
#include "electrical/ConnectionTable.h"
#include "electrical/Harness.h"

#include <QSaveFile>
#include <algorithm>
#include <numeric>
#include <stdexcept>

namespace bl::electrical {
namespace {

[[noreturn]] void reject(const QString& message) {
    throw std::runtime_error(message.toStdString());
}

// Stable headings also serve as column keys in files and scripts.
const QMap<QString, ReportSpec>& defaults() {
    static const QMap<QString, ReportSpec> all{
        {"parts",
         {"parts",
          {"Kind", "Part", "Count", "Length", "Mass"},
          {},
          {"Kind", "Part"},
          {"Count", "Length", "Mass"}}},
        {"wires",
         {"wires",
          {"Wire", "From", "From pin", "To", "To pin", "Type", "Colour", "Size", "Cable", "Core", "Harness",
           "Length", "Mass"}}},
        {"wire lengths",
         {"wires", {"Type", "Count", "Length", "Mass"}, {}, {"Type"}, {"Count", "Length", "Mass"}}},
        {"cables",
         {"cables",
          {"Cable", "Type", "Core", "Wire", "From", "From pin", "To", "To pin", "Harness", "Length",
           "Mass"}}},
        {"connectors", {"connectors", {"Device", "Part", "Pin", "Name", "Signal", "Wires"}}},
        {"devices", {"devices", {"Device", "Part", "Location", "Pins"}}},
        {"terminals", {"terminals", {"Device", "Pin", "Name", "Signal", "Wires", "Count"}}}};
    return all;
}

struct Row {
    QMap<QString, QString> text;
    QMap<QString, double> numbers{{"Count", 1}};
    void measure(std::optional<double> length, const SheetData* data) {
        if (!length)
            return;
        numbers["Length"] = *length;
        if (data && data->mass)
            numbers["Mass"] = *length * *data->mass / 1000;
    }
    QString cell(const QString& field, const Units& units) const {
        if (!numbers.contains(field))
            return text.value(field);
        const double value = numbers.value(field);
        if (field == "Length")
            return QString::fromStdString(units::formatLength(value, units));
        if (field == "Mass")
            return QString::fromStdString(units::formatMass(value, units));
        return QString::number(value, 'f', 0);
    }
};

std::vector<Row> records(const Project& p, const QString& source, const Lengths& lengths) {
    std::vector<Row> rows;
    const auto nets = signalsOf(p);
    if (source != "wires" && source != "cables") {
        QHash<QUuid, QString> places;
        for (const auto& l : p.locations)
            places.insert(l.id, l.name);
        QHash<QUuid, QStringList> wires;
        for (const auto& w : p.wires) {
            if (!w.from.isNull())
                wires[w.from] << w.number;
            if (!w.to.isNull() && w.from != w.to)
                wires[w.to] << w.number;
        }
        for (const auto& d : p.devices) {
            Row device;
            device.text = {{"Device", d.tag}, {"Part", d.partNumber}, {"Location", places.value(d.location)}};
            if (source == "parts") {
                device.text["Kind"] = "Device";
                if (d.partNumber.isEmpty())
                    device.text["Part"] = d.tag;
                rows.push_back(device);
            } else if (source == "devices") {
                device.numbers["Pins"] = double(d.pins.size());
                rows.push_back(device);
            } else
                for (const auto& pin : d.pins) {
                    if (source == "terminals" && !wires.contains(pin.id))
                        continue;
                    Row r = device;
                    r.text["Pin"] = pin.number;
                    r.text["Name"] = pin.name;
                    r.text["Signal"] = nets.of(pin.id) ? nets.of(pin.id)->name : pin.signal;
                    r.text["Wires"] = wires.value(pin.id).join(", ");
                    rows.push_back(std::move(r));
                }
        }
        if (source != "parts")
            return rows;
    }
    const auto cells = table::rowsOf(p);
    QHash<QUuid, int> index;
    for (int i = 0; i < p.wires.size(); ++i)
        index.insert(p.wires[i].id, i);
    auto wire = [&](int i) {
        const auto& w = p.wires[i];
        const auto& c = cells[i];
        Row r;
        r.text = {{"Wire", w.number},
                  {"From", c[table::From]},
                  {"From pin", c[table::FromPin]},
                  {"To", c[table::To]},
                  {"To pin", c[table::ToPin]},
                  {"Type", w.type},
                  {"Colour", c[table::Colour]},
                  {"Cable", c[table::CableTag]},
                  {"Core", w.core},
                  {"Harness", c[table::Loom]},
                  {"Note", w.note},
                  {"Signal", nets.of(w.id) ? nets.of(w.id)->name : c[table::Signal]}};
        const auto* type = p.types.wire(w.type);
        if (!type)
            type = standardWires().wire(w.type);
        r.text["Size"] = type ? textOf(type->size) : c[table::Size];
        if (lengths.contains(w.id))
            r.measure(lengths.value(w.id), type);
        return r;
    };
    if (source != "cables") {
        for (int i = 0; i < p.wires.size(); ++i) {
            if (source == "parts" && !cells[i][table::CableTag].isEmpty())
                continue;
            auto r = wire(i);
            if (source == "parts") {
                r.text["Kind"] = "Wire";
                r.text["Part"] = p.wires[i].type.isEmpty() ? r.text.value("Size") : p.wires[i].type;
            }
            rows.push_back(std::move(r));
        }
    }
    if (source == "wires")
        return rows;
    for (const auto& c : p.cables) {
        const auto* type = p.types.cable(c.type);
        if (!type)
            type = standardWires().cable(c.type);
        if (source == "parts" || c.cores.isEmpty()) {
            Row r;
            r.text = {{"Kind", "Cable"},
                      {"Part", c.type.isEmpty() ? c.tag : c.type},
                      {"Cable", c.tag},
                      {"Type", c.type}};
            std::optional<double> longest;
            for (const auto& id : c.cores) {
                if (!lengths.contains(id)) {
                    longest.reset();
                    break;
                }
                longest = std::max(lengths.value(id), longest.value_or(0));
            }
            r.measure(longest, type);
            rows.push_back(std::move(r));
        } else {
            for (int i = 0; i < c.cores.size(); ++i) {
                auto r = wire(index.value(c.cores[i]));
                r.text["Wire type"] = r.text.value("Type");
                r.text["Type"] = c.type;
                if (r.text.value("Core").isEmpty())
                    r.text["Core"] = QString::number(i + 1);
                rows.push_back(std::move(r));
            }
        }
    }
    return rows;
}

// The column people mean, whatever the case they write it in. Empty: none.
QString columnOf(const QString& word, const QString& source) {
    for (const auto& field : fields(source))
        if (!field.compare(word.trimmed(), Qt::CaseInsensitive))
            return field;
    return {};
}

// `column`: the one before the filter's equals sign.
bool matches(const Row& r, const QString& filter, const QString& column, const Units& units) {
    if (filter.isEmpty())
        return true;
    const auto split = filter.indexOf('=');
    if (split > 0)
        return !r.cell(column, units)
                    .compare(filter.mid(split + 1).trimmed(), Qt::CaseInsensitive);
    for (const auto& s : r.text)
        if (s.contains(filter, Qt::CaseInsensitive))
            return true;
    for (const auto& key : r.numbers.keys())
        if (r.cell(key, units).contains(filter, Qt::CaseInsensitive))
            return true;
    return false;
}

std::vector<Row> group(const std::vector<Row>& rows, const ReportSpec& spec, const Units& units) {
    QMap<QStringList, size_t> byKey;
    std::vector<Row> out;
    auto sums = spec.sums;
    if (!sums.contains("Count"))
        sums << "Count"; // of a group, it can only be how many there are
    for (const auto& row : rows) {
        QStringList key;
        for (const auto& field : spec.groups)
            key << row.cell(field, units);
        if (!byKey.contains(key)) {
            byKey.insert(key, out.size());
            out.push_back(row);
            continue;
        }
        auto& dest = out[byKey.value(key)];
        // A partial sum must not be mistaken for an order quantity.
        for (const auto& column : sums) {
            if (!row.numbers.contains(column))
                dest.numbers.remove(column);
            else if (dest.numbers.contains(column))
                dest.numbers[column] += row.numbers.value(column);
        }
        for (const auto& column : spec.columns) {
            if (!sums.contains(column) && dest.cell(column, units) != row.cell(column, units)) {
                dest.text.remove(column);
                dest.numbers.remove(column);
            }
        }
    }
    if (out.empty() && spec.groups.empty()) {
        Row zero;
        zero.numbers.clear();
        for (const auto& field : sums)
            zero.numbers[field] = 0;
        out.push_back(zero);
    }
    return out;
}
} // namespace

QStringList presets() {
    return defaults().keys();
}

QStringList fields(const QString& source) {
    if (!defaults().contains(source) || defaults().value(source).source != source)
        reject(QObject::tr("Choose an existing report type."));
    auto columns = defaults().value(source).columns;
    if (source == "wires" || source == "cables")
        columns << "Signal" << "Note";
    if (source == "cables")
        columns << "Wire type" << "Size" << "Colour";
    if (source == "connectors" || source == "terminals")
        columns << "Location" << "Part";
    if (source == "parts")
        columns << "Device" << "Wire" << "Cable" << "Harness" << "Colour" << "Size";
    columns << "Count";
    columns.removeDuplicates();
    return columns;
}

ReportSpec reportSpec(const Project& p, const QString& name) {
    if (p.reports.contains(name))
        return p.reports.value(name);
    if (!defaults().contains(name))
        reject(QObject::tr("There is no report named %1.").arg(name));
    return defaults().value(name);
}

void checkReport(const ReportSpec& spec) {
    const auto allowed = fields(spec.source);
    if (spec.columns.empty())
        reject(QObject::tr("Choose at least one column."));
    if (spec.pageRows < 1 || spec.pageRows > 30)
        reject(QObject::tr("Choose 1 to 30 rows per page."));
    for (const auto* list : {&spec.columns, &spec.order, &spec.groups, &spec.sums}) {
        QSet<QString> seen;
        for (auto key : *list) {
            if (list == &spec.order && key.startsWith('-'))
                key.remove(0, 1);
            if (!allowed.contains(key) || seen.contains(key))
                reject(QObject::tr("Unknown or repeated report column: %1.").arg(key));
            seen.insert(key);
        }
    }
    for (const auto& key : spec.sums)
        if (!QStringList{"Count", "Mass", "Length", "Pins"}.contains(key) || spec.groups.contains(key) ||
            !spec.columns.contains(key))
            reject(QObject::tr("Sum a displayed numeric column outside the group keys."));
    const auto at = spec.filter.indexOf('=');
    if (at > 0 && columnOf(spec.filter.left(at), spec.source).isEmpty())
        reject(QObject::tr("Use a column name before the equals sign."));
}

void saveReport(Project& p, const QString& name, const ReportSpec& spec) {
    checkReport(spec);
    if (name.trimmed().isEmpty() || defaults().contains(name.trimmed()))
        reject(QObject::tr("Choose a report name different from the presets."));
    p.reports.insert(name.trimmed(), spec);
}

ReportRows reportRows(const Project& p, const ReportSpec& spec, const Lengths& lengths) {
    checkReport(spec);
    auto rows = records(p, spec.source, lengths);
    const QString column = columnOf(spec.filter.section('=', 0, 0), spec.source);
    std::erase_if(rows, [&](const Row& r) { return !matches(r, spec.filter, column, p.units); });
    if (!spec.groups.empty() || !spec.sums.empty())
        rows = group(rows, spec, p.units);
    if (!spec.order.empty())
        std::stable_sort(rows.begin(), rows.end(), [&](const Row& a, const Row& b) {
            for (const auto& sort : spec.order) {
                const bool descending = sort.startsWith('-');
                const auto key = descending ? sort.mid(1) : sort;
                int cmp = 0;
                if (a.numbers.contains(key) && b.numbers.contains(key)) {
                    const auto x = a.numbers.value(key), y = b.numbers.value(key);
                    cmp = (x > y) - (x < y);
                } else
                    cmp = compareNames(a.cell(key, p.units), b.cell(key, p.units));
                if (cmp)
                    return descending ? cmp > 0 : cmp < 0;
            }
            return false;
        });
    ReportRows result{spec.columns};
    for (const auto& row : rows) {
        auto& line = result.emplace_back();
        for (const auto& field : spec.columns)
            line << row.cell(field, p.units);
    }
    return result;
}

QByteArray reportCsv(const ReportRows& rows) {
    QByteArray csv;
    for (auto row : rows) {
        for (auto& cell : row)
            cell = doc::csv::inert(cell);
        csv += doc::csv::line(row).toUtf8() + "\r\n";
    }
    return csv;
}

void writeReport(const ReportRows& rows, const QString& path) {
    QSaveFile file(path);
    const auto bytes = reportCsv(rows);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit())
        reject(file.errorString());
}

Lengths cutLengths(const Project& p, assembly::PartCache& parts, const std::vector<doc::DocumentBase*>& open) {
    Lengths lengths;
    for (const auto& h : p.harnesses) {
        if (h.part.id.isNull())
            continue;
        const doc::PartModel* part = nullptr;
        for (auto* d : open) {
            const auto* active = qobject_cast<doc::Document*>(d);
            if (active && active->fileId() == h.part.id) {
                part = &active->model();
                break;
            }
        }
        if (!part) {
            part = parts.get(h.part.path).part.get();
            if (!part || part->fileId != h.part.id)
                continue;
        }
        const auto* f = harnessFeature(*part);
        if (!f || !f->routed || harnessStale(p, *part) || f->route->snapshot->project != p.id ||
            f->route->snapshot->harness != h.id)
            continue;
        for (const auto& id : h.wires) {
            const auto cut = f->routed->cuts.constFind(id);
            if (cut != f->routed->cuts.cend())
                lengths.insert(id, cut->cutLength);
        }
    }
    return lengths;
}

drawing::DrawingModel reportSheets(const ReportRows& rows, const QString& title, const Units& units,
                                   int pageRows) {
    if (rows.empty() || pageRows < 1 || pageRows > 30)
        reject(QObject::tr("Choose 1 to 30 rows per page."));
    drawing::DrawingModel model;
    model.units = units;
    model.sheets.clear();
    drawing::Annotation table;
    table.type = drawing::AnnotationType::Table;
    table.bom = false;
    table.textHeight = 3;
    // Keep column widths and the repeated heading the same across the set.
    drawing::Sheet paper;
    for (const auto size : {drawing::Paper::A3, drawing::Paper::A2, drawing::Paper::A1, drawing::Paper::A0}) {
        paper.paper = size;
        for (table.textHeight = 3; table.textHeight >= 2; table.textHeight -= 0.25) {
            table.columns = drawing::tableColumns(rows, {}, table.textHeight);
            if (std::accumulate(table.columns.begin(), table.columns.end(), 0.) <= paper.width() - 45)
                break;
        }
        if (table.textHeight >= 2) break;
    }
    if (table.textHeight < 2)
        reject(QObject::tr("The table is too wide for a drawing sheet. Shorten long values or choose fewer columns."));
    size_t first = 1;
    do {
        auto& page = model.sheets.emplace_back();
        page.paper = paper.paper;
        page.name = title + " " + QString::number(model.sheets.size());
        auto& t = page.annotations.emplace_back(table);
        t.id = QUuid::createUuid();
        t.place = {25, page.height() - 20};
        t.cells.push_back(rows.front());
        const size_t end = std::min(rows.size(), first + pageRows);
        t.cells.insert(t.cells.end(), rows.begin() + first, rows.begin() + end);
        first = end;
    } while (first < rows.size());
    model.sheetCount = int(model.sheets.size());
    return model;
}
} // namespace bl::electrical
