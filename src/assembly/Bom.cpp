#include "assembly/Bom.h"

#include "assembly/Mass.h"

#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QObject>
#include <QStringList>

namespace bl::assembly {
namespace {

// "Part Number", "part number", "PartNumber": the same property to a user.
QString plain(const QString& name) {
    QString s = name.toLower();
    s.remove(QLatin1Char(' '));
    return s;
}

QString quoted(const QString& text) {
    if (!text.contains(QLatin1Char(',')) && !text.contains(QLatin1Char('"')) && !text.contains(QLatin1Char('\n'))) {
        return text;
    }
    QString s = text;
    s.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + s + QLatin1Char('"');
}

// Adds the model's components to `items`; `top` is the top-level component they are in.
void addItems(const AssemblyModel& model, BomKind kind, bool weigh, const std::vector<QUuid>& inside, std::vector<BomItem>& items,
              QMap<QString, size_t>& byFile) {
    const auto fallback = [](const QString& file, const QString& configuration) {
        const QString name = QFileInfo(file).completeBaseName();
        return configuration.isEmpty() ? name : QStringLiteral("%1 (%2)").arg(name, configuration);
    };
    for (const Component& c : model.components) {
        if (c.suppressed) {
            continue;
        }
        std::vector<QUuid> path = inside;
        path.push_back(c.id);
        const QUuid component = path.front();
        if (kind == BomKind::PartsOnly && c.assembly) {
            addItems(*c.assembly, kind, weigh, path, items, byFile);
            continue;
        }
        // A configuration is another part: another number, mass and material.
        const QString configuration = c.assembly || !c.part || c.part->configurations.size() < 2 ? QString() : c.part->activeConfiguration;
        const QString key = QDir::cleanPath(c.file).toLower() + QLatin1Char('|') + configuration;
        if (const auto known = byFile.constFind(key); known != byFile.constEnd()) {
            BomItem& item = items[*known];
            ++item.quantity;
            // One of them set to the configuration names it, whichever comes first.
            if (!c.configuration.isEmpty() && !configuration.isEmpty() && item.partNumber == fallback(c.file, {}) && !item.numbered) {
                item.partNumber = fallback(c.file, configuration);
            }
            if (item.components.back() != component) {
                item.components.push_back(component);
            }
            item.paths.push_back(std::move(path));
            continue;
        }
        BomItem item;
        item.number = static_cast<int>(items.size()) + 1;
        item.quantity = 1;
        item.file = c.file;
        item.configuration = configuration;
        item.assembly = c.assembly != nullptr;
        item.partNumber = fallback(c.file, c.configuration.isEmpty() ? QString() : configuration);
        item.components.push_back(component);
        item.paths.push_back(std::move(path));
        if (c.part) {
            for (const doc::CustomProperty& p : c.part->properties) {
                if (plain(p.name) == QLatin1String("partnumber")) {
                    if (!p.value.trimmed().isEmpty()) {
                        item.partNumber = p.value;
                        item.numbered = true;
                    }
                } else if (plain(p.name) == QLatin1String("description")) {
                    item.description = p.value;
                } else {
                    item.properties.push_back(p);
                }
            }
            item.material = c.part->material.name;
            if (weigh) {
                const MassSummary mass = massOf(c);
                item.mass = mass.weighed() ? mass.mass : 0.0;
            }
        }
        byFile.insert(key, items.size());
        items.push_back(std::move(item));
    }
}

} // namespace

std::vector<BomItem> billOfMaterials(const AssemblyModel& model, BomKind kind, bool weigh) {
    std::vector<BomItem> items;
    QMap<QString, size_t> byFile;
    addItems(model, kind, weigh, {}, items, byFile);
    return items;
}

QString bomCsv(const std::vector<BomItem>& items, const Units& units) {
    QStringList extra;
    for (const BomItem& item : items) {
        for (const doc::CustomProperty& p : item.properties) {
            if (!extra.contains(p.name)) {
                extra << p.name;
            }
        }
    }
    const double factor = units::massFactor(units.system);
    QStringList header{QObject::tr("Item"),     QObject::tr("Part Number"), QObject::tr("Description"),
                       QObject::tr("Material"), QObject::tr("Quantity"),
                       QObject::tr("Mass (%1)").arg(QLatin1String(units::massSymbol(units.system)))};
    header += extra;
    QStringList lines;
    const auto addLine = [&lines](const QStringList& cells) {
        QStringList out;
        for (const QString& c : cells) {
            out << quoted(c);
        }
        lines << out.join(QLatin1Char(','));
    };
    addLine(header);
    for (const BomItem& item : items) {
        QStringList cells{QString::number(item.number), item.partNumber, item.description, item.material,
                          QString::number(item.quantity),
                          item.mass > 0.0 ? QString::number(item.mass / factor, 'g', 6) : QString()};
        for (const QString& name : extra) {
            QString value;
            for (const doc::CustomProperty& p : item.properties) {
                if (p.name == name) {
                    value = p.value;
                }
            }
            cells << value;
        }
        addLine(cells);
    }
    return lines.join(QStringLiteral("\r\n")) + QStringLiteral("\r\n");
}

} // namespace bl::assembly
