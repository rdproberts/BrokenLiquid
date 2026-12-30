#include "board/NameScope.h"

#include <algorithm>

namespace bl::board {

NameScopes::NameScopes(const Circuit& circuit) : m_circuit(circuit), m_wide(circuit.pages.size()) {
    QHash<QString, int> names;
    for (const Page& page : circuit.pages) {
        ++names[page.name];
    }
    for (int i = 0; i < circuit.pages.size(); ++i) {
        const Page& page = circuit.pages[i];
        m_pageNames << (names[page.name] > 1 ? QStringLiteral("%1 (%2)").arg(page.name).arg(i + 1) : page.name);
        const bool own = std::ranges::any_of(page.labels, [](const electrical::Label& l) { return l.onPage && !l.port; });
        for (const electrical::Label& label : page.labels) {
            const bool port = label.port && !page.block.isNull(), wide = own && (!label.onPage || label.port);
            if (!port && !wide) {
                continue;
            }
            for (const QString& signal : electrical::signalsOf(label.text)) {
                if (port) {
                    m_ports[page.block].insert(signal);
                }
                if (wide) {
                    m_wide[i].insert(signal);
                }
            }
        }
        for (const electrical::Supply& supply : page.supplies) {
            m_supplies.insert(supply.name);
        }
    }
}

const QSet<QString>& NameScopes::ports(const QUuid& block) const {
    static const QSet<QString> none;
    const auto it = m_ports.constFind(block);
    return it == m_ports.cend() ? none : *it;
}

bool NameScopes::isPort(const QUuid& block, const QString& signal) const { return ports(block).contains(signal); }

NameScope NameScopes::inside(const QUuid& block, const QString& signal) const {
    if (m_supplies.contains(signal) && !isPort(block, signal)) {
        return {.supply = true};
    }
    return {.block = block};
}

NameScope NameScopes::of(int page, const electrical::Label& label, const QString& signal) const {
    NameScope scope = inside(m_circuit.pages[page].block, signal);
    if (!scope.supply && label.onPage && !label.port && !m_wide[page].contains(signal)) {
        scope.page = page;
    }
    return scope;
}

} // namespace bl::board
