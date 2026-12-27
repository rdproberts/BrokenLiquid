#include "doc/Configurations.h"

#include "core/Expression.h"
#include "core/ProcessInfo.h"
#include "doc/Equations.h"
#include "doc/Materials.h"

#include <QCoreApplication>
#include <QFile>
#include <QObject>
#include <QRegularExpression>
#include <QSaveFile>
#include <QSet>
#include <QStringDecoder>

#include <algorithm>

namespace bl::doc {
namespace {
QString tr(const char* text) { return QCoreApplication::translate("Configurations", text); }

const auto suppress = QStringLiteral("suppress:");
const auto property = QStringLiteral("property:");
// In a table file only: a variable called like the first column, which has the configurations' names.
const auto variable = QStringLiteral("variable:");
const auto nameColumn = QStringLiteral("Configuration");
const auto material = QStringLiteral("material");

QStringList columns(const std::vector<Configuration>& rows) {
    QStringList keys;
    for (const auto& row : rows) {
        for (auto it = row.cells.cbegin(); it != row.cells.cend(); ++it) {
            if (!keys.contains(it.key())) {
                keys << it.key();
            }
        }
    }
    keys.sort();
    return keys;
}

QString quoted(QString s) {
    s.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + s + QLatin1Char('"');
}

} // namespace

const Configuration* configuration(const PartModel& model, const QString& name) {
    for (const auto& r : model.configurations) {
        if (r.name == name) {
            return &r;
        }
    }
    return nullptr;
}

QStringList configurationColumns(const PartModel& m) {
    auto keys = columns(m.configurations);
    keys << material;
    for (const auto& value : modelValues(m)) {
        keys << value.name;
    }
    for (const auto& eq : m.equations) {
        keys << eq.target;
    }
    for (const auto& f : m.features) {
        keys << suppress + m.featureName(f);
    }
    for (const auto& p : m.properties) {
        keys << property + p.name;
    }
    keys.removeDuplicates();
    return keys;
}

// A direct edit in a feature panel or script changes an existing override.
// Values without a cell are ordinary part edits shared by the other rows.
void recordConfigurationEdits(PartModel& m, const PartModel& previous) {
    if (m.activeConfiguration != previous.activeConfiguration || m.configurations != previous.configurations) {
        return;
    }
    for (auto& row : m.configurations) {
        if (row.name != m.activeConfiguration || row.cells.empty()) {
            continue;
        }
        if (m.baseValues.material && m.material != previous.material) {
            QString error;
            if (materialNamed(m.material.name, &error) == m.material) {
                row.cells[material] = m.material.name;
            } else {
                // Custom materials include a density and live on the part.
                row.cells.remove(material);
                m.baseValues.material.reset();
            }
        }
        for (const auto& f : m.features) {
            if (m.baseValues.suppression.contains(f.id)) {
                const auto* old = previous.feature(f.id);
                if (old && f.suppressed != old->suppressed) {
                    row.cells[suppress + m.featureName(f)] = f.suppressed ? "true" : "false";
                }
            }
        }
        if (m.properties != previous.properties) {
            for (const auto& name : m.baseValues.properties.keys()) {
                auto p = std::find_if(m.properties.begin(), m.properties.end(),
                                      [&](const auto& x) { return x.name == name; });
                if (p == m.properties.end() || p->value.isEmpty()) {
                    row.cells.remove(property + name);
                } else {
                    row.cells[property + name] = p->value;
                }
            }
        }
        QMap<QString, double> old;
        for (const auto& v : modelValues(previous)) {
            if (row.cells.contains(v.name)) {
                old.insert(v.name, v.value);
            }
        }
        for (const auto& v : modelValues(m)) {
            if (old.contains(v.name) && old.value(v.name) != v.value && !equationSetting(previous, v.name)) {
                const auto unit = v.kind == ModelValue::Kind::Length ? "mm" :
                                  v.kind == ModelValue::Kind::Angle ? "rad" : "";
                row.cells[v.name] = QString::number(v.value, 'g', 17) + QLatin1String(unit);
            }
        }
    }
}

QStringList followRenamedVariables(PartModel& m, const PartModel& previous) {
    if (m.equations.size() != previous.equations.size() || m.configurations != previous.configurations) {
        return {};
    }
    const auto has = [](const PartModel& in, const QString& name) {
        return std::any_of(in.equations.begin(), in.equations.end(), [&](const auto& e) { return e.target.trimmed() == name; });
    };
    for (size_t i = 0; i < m.equations.size(); ++i) {
        const QString from = previous.equations[i].target.trimmed(), to = m.equations[i].target.trimmed();
        if (from != to && expr::isVariableName(from.toStdString()) && expr::isVariableName(to.toStdString()) && !has(m, from) &&
            !has(previous, to)) {
            renameConfigurationTargets(m, from, to, expr::Named::Variable);
        }
    }
    QStringList renamed;
    for (size_t i = 0; i < m.configurations.size(); ++i) {
        if (m.configurations[i] != previous.configurations[i]) {
            renamed << m.configurations[i].name;
        }
    }
    return renamed;
}

QString configurationBroken(const PartModel& model, const PartModel& previous) {
    PartModel now = model, before = previous;
    for (const auto& row : model.configurations) {
        now.activeConfiguration = before.activeConfiguration = row.name;
        applyConfiguration(now);
        if (now.configurationError.isEmpty()) {
            continue;
        }
        applyConfiguration(before);
        if (before.configurationError.isEmpty()) {
            return row.name + QStringLiteral(" — ") + now.configurationError;
        }
    }
    return {};
}

void restoreBase(PartModel& m) {
    auto& base = m.baseValues;
    if (!base.dimensions.empty()) {
        restoreDimensions(m, base.dimensions);
    }
    for (auto it = base.suppression.cbegin(); it != base.suppression.cend(); ++it) {
        if (auto* f = m.feature(it.key())) {
            f->suppressed = it.value();
        }
    }
    if (base.material) {
        m.material = *base.material;
    }
    for (auto it = base.properties.cbegin(); it != base.properties.cend(); ++it) {
        if (!it.value()) {
            std::erase_if(m.properties, [&](const auto& p) { return p.name == it.key(); });
        } else {
            auto p = std::find_if(m.properties.begin(), m.properties.end(),
                                  [&](const auto& x) { return x.name == it.key(); });
            if (p == m.properties.end()) {
                m.properties.push_back({it.key(), *it.value()});
            } else {
                p->value = *it.value();
            }
        }
    }
    base = {};
}

void applyConfiguration(PartModel& m) {
    restoreBase(m);
    m.configurationError.clear();
    const auto* row = configuration(m, m.activeConfiguration);
    if (!row || row->cells.empty()) {
        if (!row) {
            m.configurationError = tr("Choose a configuration that exists in this part.");
        }
        applyEquations(m);
        return;
    }
    // Replace equation sources for this evaluation only. The table and
    // the part equations share one dependency order and one cycle check.
    const auto original = m.equations;
    auto& base = m.baseValues;
    const auto values = modelValues(m);
    for (auto it = row->cells.cbegin(); it != row->cells.cend(); ++it) {
        const QString key = it.key();
        const QString text = it.value();
        if (key == material) {
            base.material = m.material;
            if (const auto mat = materialNamed(text, &m.configurationError)) {
                m.material = *mat;
            }
        } else if (key.startsWith(property)) {
            const QString name = key.mid(property.size());
            if (name.trimmed().isEmpty()) {
                m.configurationError = tr("Give the property a name.");
                break;
            }
            auto p = std::find_if(m.properties.begin(), m.properties.end(), [&](const auto& x) { return x.name == name; });
            if (p == m.properties.end()) {
                base.properties.insert(name, std::nullopt);
                m.properties.push_back({name, text});
            } else {
                base.properties.insert(name, p->value);
                p->value = text;
            }
        } else if (key.startsWith(suppress)) {
            const auto name = key.mid(suppress.size());
            const auto found = std::find_if(m.features.begin(), m.features.end(),
                                            [&](const auto& f) { return m.featureName(f) == name; });
            const auto flag = text.trimmed().toLower();
            if (found == m.features.end()) {
                m.configurationError = tr("No feature named %1.").arg(name);
            } else if (flag != "true" && flag != "false" && flag != "1" && flag != "0") {
                m.configurationError = tr("Set %1 to true or false.").arg(key);
            } else {
                base.suppression.insert(found->id, found->suppressed);
                found->suppressed = flag == "true" || flag == "1";
            }
        } else {
            const auto eq = std::find_if(m.equations.begin(), m.equations.end(),
                                         [&](const auto& e) { return e.target.trimmed() == key; });
            if (eq != m.equations.end()) {
                eq->expression = text;
            } else if (std::any_of(values.begin(), values.end(), [&](const auto& v) { return v.name == key; })) {
                m.equations.push_back({key, text, {}, {}});
            } else {
                m.configurationError = tr("No dimension or variable named %1.").arg(key);
            }
        }
        if (!m.configurationError.isEmpty()) {
            break;
        }
    }
    applyEquations(m);
    // An equation that does not work without the row either is no fault of the row's.
    std::optional<PartModel> without;
    const auto alreadyWrong = [&](size_t i) {
        if (i >= original.size() || row->cells.contains(original[i].target.trimmed())) {
            return false;
        }
        if (!without) {
            without = m;
            without->equations = original;
            for (const auto& value : values) {
                if (!row->cells.contains(value.name)) {
                    continue;
                }
                QMap<QString, double> old;
                old.insert(value.name, value.value);
                restoreDimensions(*without, old);
            }
            applyEquations(*without);
        }
        return !without->equations[i].error.isEmpty();
    };
    for (size_t i = 0; i < m.equations.size(); ++i) {
        const auto& eq = m.equations[i];
        if (!eq.error.isEmpty() && m.configurationError.isEmpty() && !alreadyWrong(i)) {
            m.configurationError = eq.target + QStringLiteral(" — ") + eq.error;
        }
    }
    for (size_t i = 0; i < original.size(); ++i) {
        m.equations[i].expression = original[i].expression;
    }
    m.equations.resize(original.size());
    QMap<QString, double> evaluated;
    for (const auto& value : modelValues(m)) {
        evaluated.insert(value.name, value.value);
    }
    for (const auto& value : values) {
        if (row->cells.contains(value.name) || value.value != evaluated.value(value.name, value.value)) {
            base.dimensions.insert(value.name, value.value);
        }
    }
}

QString validateConfigurations(const PartModel& model, const std::vector<Configuration>& rows) {
    if (rows.empty()) {
        return tr("Keep at least one configuration.");
    }
    QSet<QString> names;
    PartModel trial = model;
    trial.configurations = rows;
    for (const auto& row : rows) {
        if (row.name.trimmed().isEmpty() || row.name.trimmed() != row.name || names.contains(row.name)) {
            return tr("Use unique configuration names without spaces at either end.");
        }
        names.insert(row.name);
        if (const auto* old = configuration(model, row.name); old && *old == row) {
            continue; // as it was: when it is broken, that does not hold up the others
        }
        trial.activeConfiguration = row.name;
        applyConfiguration(trial);
        if (!trial.configurationError.isEmpty()) {
            return row.name + QStringLiteral(" — ") + trial.configurationError;
        }
    }
    return {};
}

void renameConfigurationTargets(PartModel& m, const QString& from, const QString& to, expr::Named what) {
    const auto rename = [&](const QString& key) {
        if (what == expr::Named::Variable) {
            return key == from && key != material ? to : key;
        }
        if (key == suppress + from) {
            return suppress + to;
        }
        return key.startsWith(from + QLatin1Char('.')) ? to + key.mid(from.size()) : key;
    };
    for (auto& row : m.configurations) {
        QMap<QString, QString> next;
        for (auto it = row.cells.cbegin(); it != row.cells.cend(); ++it) {
            QString value = it.value();
            if (it.key() != material && !it.key().startsWith(suppress) && !it.key().startsWith(property)) {
                value = QString::fromStdString(expr::renameReferences(value.toStdString(), from.toStdString(), to.toStdString(), what));
            }
            next.insert(rename(it.key()), value);
        }
        row.cells = std::move(next);
    }
    QMap<QString, double> saved;
    for (auto it = m.baseValues.dimensions.cbegin(); it != m.baseValues.dimensions.cend(); ++it) {
        saved.insert(rename(it.key()), it.value());
    }
    m.baseValues.dimensions = std::move(saved);
}

bool writeConfigurations(const std::vector<Configuration>& rows, const QString& path, QString& error) {
    const auto keys = columns(rows);
    QString csv = nameColumn;
    for (const auto& key : keys) {
        csv += QLatin1Char(',') + quoted(key == nameColumn ? variable + key : key);
    }
    for (const auto& row : rows) {
        csv += QStringLiteral("\r\n") + quoted(row.name);
        for (const auto& key : keys) {
            csv += QLatin1Char(',') + quoted(row.cells.value(key));
        }
    }
    auto bytes = csv.toUtf8() + "\r\n";
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly) || file.write(bytes) != bytes.size() || !file.commit()) {
        error = file.errorString();
        return false;
    }
    return true;
}

namespace {

// The text of a CSV file: UTF-8 or UTF-16, or what spreadsheets write without saying so, the computer's own code page.
QString decoded(const QByteArray& bytes) {
    if (bytes.startsWith("\xFF\xFE") || bytes.startsWith("\xFE\xFF")) {
        QStringDecoder utf16(QStringDecoder::Utf16);
        return utf16.decode(bytes);
    }
    QStringDecoder utf8(QStringDecoder::Utf8);
    const QString text = utf8.decode(bytes);
    return utf8.hasError() ? QString::fromStdWString(process::fromUserCodePage(bytes.toStdString())) : text;
}

// Between the cells: a comma, or the semicolon or tab spreadsheets use where a comma is the decimal sign.
QChar separatorOf(const QString& csv) {
    static const QRegularExpression first(QStringLiteral("^\\s*\"?Configuration\"?\\s*([;\\t,])"));
    const auto m = first.match(csv);
    return m.hasMatch() ? m.captured(1).front() : QLatin1Char(',');
}

} // namespace

bool readConfigurations(const PartModel& model, const QString& path, std::vector<Configuration>& rows,
                        QString& error) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        error = file.errorString();
        return false;
    }
    auto csv = decoded(file.readAll());
    if (csv.startsWith(QChar::ByteOrderMark)) {
        csv.remove(0, 1);
    }
    static const QRegularExpression says(QStringLiteral("^\\s*\"?sep=(.)\"?[;,\\t]*\\r?\\n"), QRegularExpression::CaseInsensitiveOption);
    const auto told = says.match(csv); // a first line that spreadsheets read as what stands between the cells
    csv.remove(0, told.capturedLength());
    const QChar separator = told.hasMatch() ? told.captured(1).front() : separatorOf(csv);
    csv += QLatin1Char('\n');
    static const QRegularExpression decimalComma(QStringLiteral("^(\\s*[-+]?\\d+),(\\d+\\s*[^\\d,]*)$"));
    QStringList header, record;
    std::vector<Configuration> table;
    QString text;
    bool inside = false, closed = false;
    error = tr("Check the quotes and columns in the configuration CSV.");
    for (qsizetype i = 0; i < csv.size(); ++i) {
        const auto c = csv.at(i);
        if (inside) {
            if (c != '"') {
                text += c;
            } else if (i + 1 < csv.size() && csv.at(i + 1) == '"') {
                text += c;
                ++i;
            } else {
                inside = false;
                closed = true;
            }
        } else if (c == separator || c == '\n' || c == '\r') {
            record << text;
            text.clear();
            closed = false;
            if (c == separator) {
                continue;
            }
            if (std::ranges::all_of(record, [](const QString& cell) { return cell.trimmed().isEmpty(); })) {
                record.clear(); // an empty line, also of nothing but separators
                continue;
            }
            if (header.empty()) {
                header = record;
                const bool named = header.takeFirst() == nameColumn;
                for (QString& column : header) {
                    if (column.startsWith(variable)) {
                        column.remove(0, variable.size());
                    }
                }
                if (!named || header.contains(QString()) || header.removeDuplicates()) {
                    error = tr("Start with Configuration and give each column a unique name.");
                    return false;
                }
                header.prepend(nameColumn);
            } else {
                if (record.size() != header.size()) {
                    return false;
                }
                auto& row = table.emplace_back();
                row.name = record[0];
                for (qsizetype j = 1; j < record.size(); ++j) {
                    if (record[j].isEmpty()) {
                        continue;
                    }
                    const bool text = header[j].startsWith(QStringLiteral("property:")) || header[j] == QStringLiteral("material");
                    if (separator != QLatin1Char(',') && !text) {
                        record[j].replace(decimalComma, QStringLiteral("\\1.\\2"));
                    }
                    row.cells.insert(header[j], record[j]);
                }
            }
            record.clear();
        } else if (closed || (c == '"' && !text.isEmpty())) {
            return false;
        } else if (c == '"') {
            inside = true;
        } else {
            text += c;
        }
    }
    if (inside) {
        return false;
    }
    error = validateConfigurations(model, table);
    if (!error.isEmpty()) {
        return false;
    }
    rows = std::move(table);
    return true;
}

} // namespace bl::doc
