#pragma once

// Where a signal goes on. The mark "/3.B4" beside a name says: on page 3, in the field B4. Marks are not stored but worked out from
// the pages, so they are right however pages are moved, renamed, taken out or given another border.
//
// The number is the one in the page's title block: its place among all pages. A name for all pages has the mark of the page before
// it that has the signal, and of the one after it. So two are enough however many pages there are: one follows the signal from its
// first page to its last, and back the same way. "+3" says that three more pages have it. The port of a block has the box it comes
// out of in front of them. Supplies are everywhere and names for one page stay on it: neither has a mark. Where a bus and its
// single signals are named on one page, the bus alone has them.

#include "board/NameScope.h"
#include "drawing/Display.h"
#include "drawing/Zones.h"

#include <map>
#include <optional>
#include <tuple>

namespace bl::board {

using planar::Point;

struct Design;

struct SignalPlace {
    int page = -1; // its place in the circuit, from 0
    QUuid item;    // the name there, or the box with this pin; null: the page as a whole
    Point at;
    QString field; // "B4"; empty where the border has no fields
    bool box = false;

    QString mark() const; // "/3.B4"
    bool operator==(const SignalPlace&) const = default;
};

struct PageMark {
    QUuid owner;                   // the name or the box it stands at, whose id its text has on the page
    std::optional<SignalPlace> to; // none: it only says how many more there are
    drawing::Label text;
};

// The places of all names of a circuit, worked out once for as many pages as are drawn. The design has to stay where it is.
class SignalPlaces {
public:
    explicit SignalPlaces(const Design& design);

    // Everywhere else that this name goes on: the boxes of the block whose port it is, then one place on each page that has the
    // signal, in the order of the pages. On a page it is one that has a mark, so that one gets back from there: the name written the
    // same way, or the first one that is read.
    QList<SignalPlace> of(int page, const electrical::Label& label) const;
    std::optional<SignalPlace> inside(const electrical::BlockUse& box) const;                     // the first page of its block
    std::optional<SignalPlace> inside(const electrical::BlockUse& box, const QString& pin) const; // the port with that name
    std::vector<PageMark> marksOn(int page) const;

private:
    using Key = std::pair<QUuid, QString>; // a block, null for the circuit itself, and a signal in it
    struct Named {
        int page = 0, index = 0; // of the page's labels, or its boxes
        Point at;
        bool marked = true; // no: the bus it belongs to is named on this page
    };
    std::vector<Key> keysOf(int page, const electrical::Label& label) const;
    QString fieldAt(int page, Point at) const;

    const Design& m_design;
    NameScopes m_scopes;
    QHash<Key, std::vector<Named>> m_names, m_boxes;
    QHash<QUuid, std::pair<int, int>> m_blocks; // the first page of each, and how many it has
    mutable std::map<std::tuple<const void*, drawing::Paper, bool>, drawing::Zones> m_zones; // by border: most pages have the same
};

std::vector<drawing::Item> itemsOf(const std::vector<PageMark>& marks); // as they are drawn

} // namespace bl::board
