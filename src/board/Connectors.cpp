#include "board/Connectors.h"

#include "board/Component.h"
#include "board/DesignFile.h"
#include "board/SolidBoard.h"
#include "core/NameOrder.h"

#include <algorithm>

namespace bl::board {
namespace {

// The pads of a pin, by the table of its component, or those with its own number.
QStringList padsOf(const FootprintChoice* choice, const QString& pin) { return choice ? choice->padsOf(pin) : QStringList{pin}; }

bool isConnector(const Design& design, const Component& component, const QString& reference, const QString& key) {
    if (const auto said = design.connectors.constFind(key); said != design.connectors.cend()) {
        return *said != doc::BoardWay::No;
    }
    return isPlug(design, component) || doc::isConnector(reference.section(QLatin1Char('/'), -1).toStdString(), component.footprint.toStdString());
}

} // namespace

bool isPlug(const Design& design, const Component& component) {
    const auto part = design.parts.value(component.part);
    return part && (part->electrical.kind == QLatin1String("plug") || part->electrical.kind == QLatin1String("socket") ||
                    part->electrical.kind == QLatin1String("terminal"));
}

QHash<QString, QString> padNames(const Design& design, const Component& component) {
    QHash<QString, QString> names;
    const FootprintChoice* choice = design.choiceOf(component);
    const electrical::Symbol* symbol = design.symbols->find(component.symbol);
    for (int unit = 1; symbol && unit <= static_cast<int>(symbol->units.size()); ++unit) {
        for (const electrical::Pin& pin : design.symbols->pins(component.symbol, unit)) {
            for (const QString& pad : padsOf(choice, pin.number)) {
                names.insert(pad, pin.name);
            }
        }
    }
    return names;
}

std::vector<doc::BoardPin> connectorPins(const Design& design) {
    QHash<PinRef, QString> signal;
    for (const Net& net : design.circuit.nets) {
        if (net.given) {
            for (const PinRef& pin : net.pins) {
                signal.insert(pin, net.name);
            }
        }
    }
    struct Found {
        QString reference;
        std::vector<doc::BoardPin> pins;
    };
    std::vector<Found> found;
    for (const PartUse& use : usesOf(design.circuit)) {
        const Component& component = *use.component;
        const QString reference = referenceOf(design.circuit, component, use.path);
        const QString key = QString::fromStdString(solidKey(use.path, component.id));
        const electrical::Symbol* symbol = design.symbols->find(component.symbol);
        if (component.doNotFit || !symbol || !isConnector(design, component, reference, key)) {
            continue;
        }
        const FootprintChoice* choice = design.choiceOf(component);
        Found& part = found.emplace_back(reference);
        QSet<QString> numbers;
        for (int unit = 1; unit <= static_cast<int>(symbol->units.size()); ++unit) {
            for (const electrical::Pin& pin : design.symbols->pins(component.symbol, unit)) {
                for (const QString& pad : padsOf(choice, pin.number)) {
                    if (!numbers.contains(pad)) {
                        numbers.insert(pad);
                        part.pins.push_back({key + QLatin1Char('/') + pad, reference + QLatin1Char('.') + pad, pin.name,
                                             signal.value({use.path, component.id, pin.number})});
                    }
                }
            }
        }
        std::ranges::stable_sort(part.pins, [](const auto& a, const auto& b) { return compareNames(a.number, b.number) < 0; });
    }
    std::ranges::stable_sort(found, [](const Found& a, const Found& b) { return compareNames(a.reference, b.reference) < 0; });
    std::vector<doc::BoardPin> all;
    for (Found& part : found) {
        std::ranges::move(part.pins, std::back_inserter(all));
    }
    return all;
}

std::vector<doc::BoardPin> connectorPins(const QString& path, QString& error) {
    LoadedDesign loaded = loadDesign(path);
    if (!loaded.ok) {
        error = loaded.error;
        return {};
    }
    settle(loaded.design);
    return connectorPins(loaded.design);
}

} // namespace bl::board
