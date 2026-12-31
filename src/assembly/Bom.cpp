#include "assembly/Bom.h"

#include "assembly/Mass.h"
#include "doc/BoardShape.h"
#include "doc/Weld.h"
#include "doc/Route.h"

#include <QDir>
#include <QFileInfo>
#include <QMap>
#include <QObject>
#include <QRegularExpression>
#include <QSet>
#include <QStringList>

#include <algorithm>
#include <cmath>
#include <numeric>
#include <stdexcept>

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

QString property(const std::vector<doc::CustomProperty>& properties, const QString& name) {
    for (const auto& p : properties) {
        if (plain(p.name) == name) {
            return p.value.trimmed();
        }
    }
    return {};
}

void addLength(const BomLength& cut, std::vector<BomItem>& items, QMap<QString, size_t>& index,
               const std::vector<QUuid>& path = {}, const QString& material = {}, const QString& note = {},
               const std::shared_ptr<const kernel::Stock>& stock = {}) {
    if (cut.key.trimmed().isEmpty() || !(cut.length > 0) || !std::isfinite(cut.length)) {
        throw std::invalid_argument("A cut needs a stock key and a positive length.");
    }
    // Separate catalogues may use the same name for different sections.
    const QString base = QStringLiteral("length:%1:%2:").arg(cut.key.size()).arg(material.size()) + cut.key + material;
    QString key = base;
    for (int variant = 1; index.contains(key); ++variant) {
        const auto& known = items[index.value(key)].stock;
        if ((!known && !stock) || (known && stock && known->section == stock->section)) {
            break;
        }
        key = base + QString::number(variant);
    }
    if (!index.contains(key)) {
        index.insert(key, items.size());
        auto& item = items.emplace_back();
        item.number = static_cast<int>(items.size());
        item.partNumber = cut.key;
        item.description = cut.description;
        item.material = material;
        item.stock = stock;
    }
    auto& item = items[index.value(key)];
    item.cuts.push_back(cut.length);
    if (!note.isEmpty() && !item.note.split(QLatin1Char('\n')).contains(note)) {
        if (!item.note.isEmpty()) {
            item.note += QLatin1Char('\n');
        }
        item.note += note;
    }
    if (!path.empty() && (item.paths.empty() || item.paths.back() != path)) {
        item.paths.push_back(path);
        if (item.components.empty() || item.components.back() != path.front()) {
            item.components.push_back(path.front());
        }
    }
}

// How much of a part is counted by length.
enum class ByLength { Nothing, Stock, Everything };

ByLength addPartLengths(const Component& c, const std::vector<QUuid>& path, std::vector<BomItem>& items,
                        QMap<QString, size_t>& index) {
    const auto& part = *c.part;
    // A project harness has its own parts list, including its cut lengths.
    for (const auto& f : part.features)
        if (f.route && f.route->snapshot) return ByLength::Nothing;
    bool routed = false;
    for (const auto& f : part.features) {
        if (!f.routed || !f.route) continue;
        for (const auto& wire : f.route->wires) {
            auto type = wire.name.isEmpty() ? QObject::tr("Wire") : wire.name;
            if (!wire.colourCode.isEmpty()) type += " " + wire.colourCode;
            else if (wire.colour) type += " " + wire.colour->name() + (wire.stripe ? "/" + wire.stripe->name() : QString());
            addLength({type, QObject::tr("Cut wire or cable"), f.routed->cuts.value(wire.id).cutLength},
                      items, index, path);
            routed = true;
        }
    }
    const auto rest = [&](bool welds) {
        for (const auto& b : part.bodies) {
            if (!b.visible || b.shape.IsNull() || (welds && b.stock)) continue;
            const auto* maker = part.feature(b.feature);
            if (!maker || !maker->routed) return ByLength::Stock;
        }
        return ByLength::Everything;
    };
    const auto text = property(part.properties, QStringLiteral("bomlength"));
    if (routed && text.compare(QLatin1String("cut list"), Qt::CaseInsensitive) != 0)
        return rest(false);
    if (text.isEmpty()) {
        return ByLength::Nothing;
    }
    if (text.compare(QLatin1String("cut list"), Qt::CaseInsensitive) == 0) {
        const auto rows = doc::cutList(part);
        for (const auto& row : rows) {
            const auto& section = part.bodies[row.firstBody].stock->section;
            if (QString::fromStdString(section.name).trimmed().isEmpty() || !(row.length > 0) ||
                !std::isfinite(row.length)) {
                return ByLength::Nothing;
            }
        }
        for (const auto& row : rows) {
            const auto& stock = part.bodies[row.firstBody].stock;
            const QString name = QString::fromStdString(stock->section.name);
            for (int i = 0; i < row.count; ++i) {
                addLength({name, {}, row.length}, items, index, path, part.material.name, {}, stock);
            }
        }
        return rows.empty() && !routed ? ByLength::Nothing : rest(true);
    }
    const auto length = units::parseLength(text.toStdString(), part.units);
    if (!length || !(*length > 0) || !std::isfinite(*length)) {
        return ByLength::Nothing;
    }
    auto key = property(part.properties, QStringLiteral("partnumber"));
    if (key.isEmpty()) {
        key = QFileInfo(c.file).completeBaseName();
    }
    if (key.trimmed().isEmpty()) {
        return ByLength::Nothing;
    }
    addLength({key, property(part.properties, QStringLiteral("description")), *length}, items, index, path,
              part.material.name);
    return ByLength::Everything;
}

constexpr QChar kOnBoard(0x1f); // in a note, between the board's name and the references there

// The name of the board is only told where there are several.
void nameBoards(std::vector<BomItem>& items) {
    QSet<QString> boards;
    for (const BomItem& item : items) {
        if (item.onBoard) {
            for (const QString& line : item.note.split(QLatin1Char('\n'))) {
                boards.insert(line.section(kOnBoard, 0, 0));
            }
        }
    }
    for (BomItem& item : items) {
        if (item.onBoard) {
            QStringList lines = item.note.split(QLatin1Char('\n'));
            for (QString& line : lines) {
                line = boards.size() > 1 ? line.replace(kOnBoard, QStringLiteral(": ")) : line.section(kOnBoard, 1);
            }
            item.note = lines.join(QLatin1Char('\n'));
        }
    }
}

// What stands on the boards of a part, alike parts in one row. Balloons and tables point at the board: these have no paths.
void addBoardParts(const Component& c, const QUuid& component, std::vector<BomItem>& items, QMap<QString, size_t>& index) {
    for (const doc::Feature& f : c.part->features) {
        if (!f.board || f.suppressed) {
            continue;
        }
        std::vector<doc::BoardShape::Item> parts = f.board->items;
        if (parts.empty()) { // a board that was read from another program's file
            for (const auto& p : f.board->placements) {
                const auto same = std::ranges::find_if(parts, [&p](const auto& i) { return i.value == p.value && i.kind == p.kind; });
                (same == parts.end() ? parts.emplace_back(doc::BoardShape::Item{.value = p.value, .kind = p.kind}) : *same).references.push_back(p.reference);
            }
        }
        for (const auto& part : parts) {
            const auto text = [](const std::string& s) { return QString::fromStdString(s).trimmed(); };
            const QString number = text(part.number), value = text(part.value), kind = text(part.kind), maker = text(part.maker);
            const QString key = QStringLiteral("board:") + QStringList{number, value, kind, maker, text(part.description)}.join(QChar(0x1f));
            if (!index.contains(key)) {
                index.insert(key, items.size());
                BomItem& item = items.emplace_back();
                item.number = static_cast<int>(items.size());
                item.numbered = !number.isEmpty();
                item.onBoard = true;
                item.partNumber = !number.isEmpty() ? number : !value.isEmpty() ? value : kind;
                item.description = text(part.description);
                if (item.description.isEmpty()) {
                    item.description = QStringList{value, kind}.filter(QRegularExpression(QStringLiteral("."))).join(QStringLiteral(", "));
                }
                item.maker = maker;
                for (const auto& [name, says] : {std::pair(QObject::tr("Value"), value), {QObject::tr("Footprint"), kind}, {QObject::tr("Manufacturer"), maker}}) {
                    if (!says.isEmpty()) {
                        item.properties.push_back({name, says});
                    }
                }
            }
            BomItem& item = items[index.value(key)];
            item.quantity += static_cast<qint64>(part.references.size());
            QStringList references;
            for (const std::string& reference : part.references) {
                references << QString::fromStdString(reference);
            }
            const QString note = QFileInfo(c.file).completeBaseName() + kOnBoard + references.join(QStringLiteral(", "));
            if (!item.note.split(QLatin1Char('\n')).contains(note)) {
                item.note += (item.note.isEmpty() ? QString() : QStringLiteral("\n")) + note;
            }
            if (item.components.empty() || item.components.back() != component) {
                item.components.push_back(component);
            }
        }
    }
}

// The path starts at the component in the top assembly, even for a nested parts-only list.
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
        if (kind != BomKind::TopLevel && c.assembly) {
            addItems(*c.assembly, kind, weigh, path, items, byFile);
            continue;
        }
        const ByLength listed = c.part && !c.assembly ? addPartLengths(c, path, items, byFile) : ByLength::Nothing;
        if (listed == ByLength::Everything) {
            continue;
        }
        // A configuration is another part: another number, mass and material.
        const QString configuration = c.assembly || !c.part || c.part->configurations.size() < 2 ? QString() : c.part->activeConfiguration;
        const QString key = QStringLiteral("file:") + QDir::cleanPath(c.file).toLower() + QLatin1Char('|') + configuration;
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
            if (kind == BomKind::WithBoards && c.part) {
                addBoardParts(c, component, items, byFile);
            }
            continue;
        }
        BomItem item;
        item.number = static_cast<int>(items.size()) + 1;
        item.quantity = 1;
        item.file = c.file;
        item.configuration = configuration;
        item.assembly = c.assembly != nullptr;
        item.rest = listed == ByLength::Stock;
        if (item.rest) {
            item.note = QObject::tr("Without its stock, which is listed by length");
        }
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
            const auto& data = c.part->electrical;
            if (!data.number.isEmpty()) {
                item.partNumber = data.number;
                item.numbered = true;
            }
            if (!data.description.isEmpty()) {
                item.description = data.description;
            }
            if (item.maker = data.maker; !item.maker.isEmpty()) {
                std::erase_if(item.properties, [](const auto& p) { return plain(p.name) == QLatin1String("maker") || plain(p.name) == QLatin1String("manufacturer"); });
                item.properties.push_back({QObject::tr("Manufacturer"), data.maker});
            }
            item.material = c.part->material.name;
            if (weigh) {
                const MassSummary mass = massOf(c, !item.rest);
                item.mass = mass.weighed() ? mass.mass : 0.0;
            }
        }
        byFile.insert(key, items.size());
        items.push_back(std::move(item));
        if (kind == BomKind::WithBoards && c.part) {
            addBoardParts(c, component, items, byFile);
        }
    }
    for (const auto& supply : model.supplies) {
        if (const auto* length = std::get_if<double>(&supply.amount)) {
            const QString key = supply.partNumber.trimmed().isEmpty() ? supply.name : supply.partNumber;
            addLength({key, supply.name, *length}, items, byFile, {}, {}, supply.note);
            continue;
        }
        const QString key = QStringLiteral("supply:") + supply.id.toString();
        if (!byFile.contains(key)) {
            byFile.insert(key, items.size());
            auto& item = items.emplace_back();
            item.number = static_cast<int>(items.size());
            item.partNumber = supply.partNumber;
            item.description = supply.name;
            item.note = supply.note;
        }
        items[byFile.value(key)].quantity += std::get<int>(supply.amount);
    }
}

} // namespace

QString supplyError(const BomSupply& supply) {
    if (supply.id.isNull() || supply.name.trimmed().isEmpty()) {
        return QObject::tr("Give the parts list item a name.");
    }
    if (const auto* pieces = std::get_if<int>(&supply.amount)) {
        if (*pieces <= 0) {
            return QObject::tr("Enter a whole number of pieces greater than zero.");
        }
    } else {
        const double length = std::get<double>(supply.amount);
        if (!(length > 0) || !std::isfinite(length)) {
            return QObject::tr("Enter a length greater than zero.");
        }
    }
    return {};
}

QString lengthPropertyError(const std::vector<doc::CustomProperty>& properties, const Units& units) {
    const auto text = property(properties, QStringLiteral("bomlength"));
    if (text.isEmpty() || text.compare(QLatin1String("cut list"), Qt::CaseInsensitive) == 0) {
        return {};
    }
    const auto value = units::parseLength(text.toStdString(), units);
    if (!value || !std::isfinite(*value) || *value <= 0) {
        return QObject::tr("For BOM Length enter a positive length, such as 250 mm, or write 'cut list'.");
    }
    return {};
}

double BomItem::length() const { return std::accumulate(cuts.begin(), cuts.end(), 0.0); }

QString BomItem::quantityText(const Units& units) const {
    return byLength() ? QString::fromStdString(units::formatLength(length(), units)) : QString::number(quantity);
}

QString BomItem::cutText(const Units& units) const {
    std::vector<std::pair<QString, int>> pieces; // what reads the same is written once, with how many
    for (const double cut : cuts) {
        const QString length = QString::fromStdString(units::formatLength(cut, units));
        const auto known = std::ranges::find(pieces, length, &std::pair<QString, int>::first);
        if (known == pieces.end()) {
            pieces.emplace_back(length, 1);
        } else {
            ++known->second;
        }
    }
    QStringList parts;
    for (const auto& [length, count] : pieces) {
        parts << (count > 1 ? QStringLiteral("%1 × %2").arg(QString::number(count), length) : length);
    }
    return parts.join(QStringLiteral(", "));
}

std::vector<std::pair<BomKind, QString>> bomKinds(const AssemblyModel& model) {
    const auto used = [](const Component& c) { return !c.suppressed && c.part; };
    const bool nested = std::ranges::any_of(model.components, [&](const Component& c) { return used(c) && c.assembly; });
    const auto hasBoard = [&](const auto& self, const AssemblyModel& m) -> bool {
        return std::ranges::any_of(m.components, [&](const Component& c) { return used(c) && (c.assembly ? self(self, *c.assembly) : c.part->boardCount > 0); });
    };
    const bool boards = hasBoard(hasBoard, model);
    std::vector<std::pair<BomKind, QString>> kinds{{BomKind::TopLevel, boards && !nested ? QObject::tr("Circuit boards as one item") : QObject::tr("Sub-assemblies as one item")}};
    if (nested) {
        kinds.emplace_back(BomKind::PartsOnly, QObject::tr("Parts only"));
    }
    if (boards) {
        kinds.emplace_back(BomKind::WithBoards, nested ? QObject::tr("Parts only, with those on circuit boards") : QObject::tr("With the parts on circuit boards"));
    }
    return kinds;
}

std::vector<BomItem> billOfMaterials(const AssemblyModel& model, BomKind kind, bool weigh,
                                     const std::vector<BomLength>& lengths) {
    std::vector<BomItem> items;
    QMap<QString, size_t> byFile;
    addItems(model, kind, weigh, {}, items, byFile);
    for (const auto& cut : lengths) {
        addLength(cut, items, byFile);
    }
    nameBoards(items);
    return items;
}

QString bomCsv(const std::vector<BomItem>& items, const Units& units) {
    const bool cuts = std::ranges::any_of(items, &BomItem::byLength);
    const bool notes = std::ranges::any_of(items, [](const auto& i) { return !i.note.isEmpty(); });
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
    if (cuts) {
        header << QObject::tr("Cut lengths");
    }
    if (notes) {
        header << QObject::tr("Note");
    }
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
                          item.quantityText(units),
                          item.mass > 0.0 ? QString::number(item.mass / factor, 'g', 6) : QString()};
        if (cuts) {
            cells << item.cutText(units);
        }
        if (notes) {
            cells << item.note;
        }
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
