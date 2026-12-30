#pragma once

// Where a name in a circuit holds: which labels of the same text mean the same net. The nets are worked out by it (connect()),
// and renaming one finds its places by it.

#include "board/Circuit.h"

#include <QSet>

#include <vector>

namespace bl::board {

struct NameScope {
    bool supply = false; // everywhere, in all blocks; the rest means nothing then
    QUuid block;         // null: the circuit itself
    int page = -1;       // the page's place in the circuit; -1: all pages of the block

    bool operator==(const NameScope&) const = default;
};
inline size_t qHash(const NameScope& s, size_t seed = 0) { return qHashMulti(seed, s.supply, s.block, s.page); }

// 1. What is called the same on one page is one net.
// 2. A label for all pages means the same on all pages of the circuit, or of the block it is in.
// 3. The name of a supply means the supply, wherever it is written, except where a block has a port of that name: that can
//    be fed with another one.
class NameScopes {
public:
    explicit NameScopes(const Circuit& circuit);

    NameScope of(int page, const electrical::Label& label, const QString& signal) const; // of one of the label's signals
    NameScope inside(const QUuid& block, const QString& signal) const; // of a port that a box shows
    bool isPort(const QUuid& block, const QString& signal) const;
    const QSet<QString>& ports(const QUuid& block) const;
    const QSet<QString>& supplies() const { return m_supplies; }
    QString pageName(int page) const { return m_pageNames[page]; } // no two pages have the same

private:
    const Circuit& m_circuit;
    QHash<QUuid, QSet<QString>> m_ports; // by block
    QSet<QString> m_supplies;
    std::vector<QSet<QString>> m_wide; // by page that has labels for itself: what its other labels say
    QStringList m_pageNames;
};

// One name of a net, and where it holds.
struct NetName {
    QUuid net;
    Path path; // of the use of the block it is in
    NameScope scope;
    QString signal; // "SDA"
    QString full;   // "Left/SDA", as the net is called by it
    bool port = false;
    int depth = 0; // the net has the name with the least, then the first in the alphabet
};
// All names of all nets that are drawn, the winning ones first. The nets have the ids they have in the circuit.
QList<NetName> namesOf(const Circuit& circuit, const PinSource& pins);

} // namespace bl::board
