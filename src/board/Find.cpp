#include "board/Find.h"

#include "core/NameOrder.h"

#include <QCoreApplication>
#include <QRegularExpression>

#include <algorithm>

namespace bl::board {
namespace {

enum Rank { Exactly, Begins, Value, Inside, Not };

Rank rankOf(const QString& name, const QString& text) {
    const qsizetype at = name.indexOf(text, 0, Qt::CaseInsensitive);
    return at < 0 ? Not : at > 0 ? Inside : name.size() == text.size() ? Exactly : Begins;
}

// Inside a block a name has those of the boxes before it, and people ask for the last one.
Rank rankOfNet(const QString& name, const QString& text) {
    return std::min(rankOf(name, text), text.contains(QLatin1Char('/')) ? Not : rankOf(name.section(QLatin1Char('/'), -1), text));
}

} // namespace

std::vector<Found> find(const Design& design, const QString& asked) {
    const QString text = asked.simplified();
    std::vector<std::pair<Rank, Found>> all;
    if (text.isEmpty()) {
        return {};
    }
    // "U1.5", "U1 5" or "U1:5": the part, and its pin.
    const qsizetype cut = text.lastIndexOf(QRegularExpression(QStringLiteral("[.: ]")));
    const QString before = cut > 0 ? text.left(cut).trimmed() : QString(), after = cut > 0 ? text.mid(cut + 1) : QString();

    for (const PartUse& use : usesOf(design.circuit)) {
        const Component& c = *use.component;
        const QString reference = referenceOf(design.circuit, c, use.path);
        const PinRef part{use.path, c.id, {}};
        Rank rank = rankOfNet(reference, text);
        for (const QString& other : {c.value, c.partNumber}) {
            if (const Rank is = rankOf(other, text); is != Not) {
                rank = std::min(rank, is == Inside ? Inside : Value);
            }
        }
        if (rank != Not) {
            QStringList detail{c.value, c.footprint};
            detail.removeAll(QString());
            all.push_back({rank, {Found::Kind::Part, reference, detail.join(QStringLiteral(", ")), {.parts = {part}}}});
        }
        // Its pins: by number and name after the part, or by the name alone.
        const bool isOwner = !after.isEmpty() && rankOfNet(reference, before) == Exactly;
        const electrical::Symbol* symbol = design.symbols->find(c.symbol);
        if (!symbol) {
            continue;
        }
        QSet<QString> told;
        for (const electrical::SymbolUnit& unit : symbol->units) {
            for (const Pin& pin : unit.pins) {
                Rank is = isOwner ? std::min(rankOf(pin.number, after) == Exactly ? Exactly : Not, rankOf(pin.name, after)) : Not;
                is = is == Inside ? Not : is;
                if (is == Not && !pin.name.isEmpty() && rankOf(pin.name, text) == Exactly) {
                    is = Value;
                }
                if (is == Not || told.contains(pin.number)) {
                    continue;
                }
                told.insert(pin.number);
                Found found{Found::Kind::Pin, reference + QLatin1Char('.') + pin.number, pin.name, {.pins = {{use.path, c.id, pin.number}}}};
                all.push_back({is, std::move(found)});
            }
        }
    }
    QHash<PinRef, qsizetype> pins; // their place in `all`
    for (std::size_t i = 0; i < all.size(); ++i) {
        for (const PinRef& pin : all[i].second.chosen.pins) {
            pins.insert(pin, static_cast<qsizetype>(i));
        }
    }
    for (const Net& net : design.circuit.nets) {
        if (const Rank rank = rankOfNet(net.name, text); rank != Not) {
            all.push_back({rank, {Found::Kind::Net, net.name, net.pins.size() == 1 ? QCoreApplication::translate("Chosen", "1 pin") : QCoreApplication::translate("Chosen", "%1 pins").arg(net.pins.size()), {.nets = {net.id}}}});
        }
        for (const PinRef& pin : pins.isEmpty() ? QList<PinRef>() : net.pins) {
            if (const auto at = pins.constFind(pin); at != pins.cend()) {
                Found& found = all[static_cast<std::size_t>(*at)].second;
                found.chosen.nets.insert(net.id);
                found.detail = found.detail.isEmpty() || found.detail == net.name ? net.name : found.detail + QStringLiteral(", ") + net.name;
            }
        }
    }
    std::ranges::stable_sort(all, [](const auto& a, const auto& b) {
        if (a.first != b.first || a.second.kind != b.second.kind) {
            return std::pair(a.first, a.second.kind) < std::pair(b.first, b.second.kind);
        }
        return compareNames(a.second.name, b.second.name) < 0;
    });
    std::vector<Found> out;
    out.reserve(all.size());
    for (auto& [rank, found] : all) {
        out.push_back(std::move(found));
    }
    return out;
}

} // namespace bl::board
