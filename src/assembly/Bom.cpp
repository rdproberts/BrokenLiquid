#include "assembly/Bom.h"

#include "kernel/ShapeInfo.h"

#include <BRep_Builder.hxx>
#include <TopoDS_Compound.hxx>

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

double massOf(const doc::PartModel& part) {
    if (!part.material.isSet()) {
        return 0.0;
    }
    BRep_Builder builder;
    TopoDS_Compound all;
    builder.MakeCompound(all);
    for (const doc::Body& b : part.bodies) {
        if (b.visible && !b.shape.IsNull()) {
            builder.Add(all, b.shape);
        }
    }
    return kernel::massProperties(all, part.material.density).mass;
}

QString quoted(const QString& text) {
    if (!text.contains(QLatin1Char(',')) && !text.contains(QLatin1Char('"')) && !text.contains(QLatin1Char('\n'))) {
        return text;
    }
    QString s = text;
    s.replace(QLatin1Char('"'), QStringLiteral("\"\""));
    return QLatin1Char('"') + s + QLatin1Char('"');
}

} // namespace

std::vector<BomItem> billOfMaterials(const AssemblyModel& model) {
    std::vector<BomItem> items;
    QMap<QString, size_t> byFile;
    for (const Component& c : model.components) {
        if (c.suppressed) {
            continue;
        }
        const QString key = QDir::cleanPath(c.file).toLower();
        const auto known = byFile.constFind(key);
        if (known != byFile.constEnd()) {
            ++items[*known].quantity;
            items[*known].components.push_back(c.id);
            continue;
        }
        BomItem item;
        item.number = static_cast<int>(items.size()) + 1;
        item.quantity = 1;
        item.file = c.file;
        item.partNumber = QFileInfo(c.file).completeBaseName();
        item.components.push_back(c.id);
        if (c.part) {
            for (const doc::CustomProperty& p : c.part->properties) {
                if (plain(p.name) == QLatin1String("partnumber")) {
                    if (!p.value.trimmed().isEmpty()) {
                        item.partNumber = p.value;
                    }
                } else if (plain(p.name) == QLatin1String("description")) {
                    item.description = p.value;
                } else {
                    item.properties.push_back(p);
                }
            }
            item.material = c.part->material.name;
            item.mass = massOf(*c.part);
        }
        byFile.insert(key, items.size());
        items.push_back(std::move(item));
    }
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
