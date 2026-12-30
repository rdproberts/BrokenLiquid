#pragma once

// What is done with things on a page, named by their ids: symbols, lines, junctions, labels, supplies, "not connected" marks, the
// boxes of blocks and tables. Ids that are not there are passed over.

#include "electrical/Page.h"

#include <QHash>
#include <QSet>

namespace bl::electrical {

QSet<QUuid> idsOn(const Page& page);
Page only(Page page, const QSet<QUuid>& ids); // with nothing else on it
bool remove(Page& page, const QSet<QUuid>& ids); // false: none of them was there
// Turns, mirrors and moves them; see about().
bool transform(Page& page, const QSet<QUuid>& ids, const Pose& by);
// What to turn them about: a single symbol about its own origin, others about a point of the grid near their middle.
Point middleOf(const Page& page, const QSet<QUuid>& ids, const PinsOf& pinsOf);
// Everything on it with a new id, except for the parts of its symbols. `ids`: which is which now.
void renew(Page& page, QHash<QUuid, QUuid>* ids = nullptr);

} // namespace bl::electrical
