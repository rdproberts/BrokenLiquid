#pragma once

// What is chosen in a board's design, by the ids of the design. The pages of the circuit, the layout and the board in 3D each say
// here what a pick of theirs means, and ask what of a choice they have to light up. None of them knows the others.

#include "board/LayoutScene.h"
#include "doc/BoardPrint.h"

#include <QObject>

#include <string>

namespace bl::board {

inline constexpr QColor kChosenNet(0x00, 0xb4, 0xe6), kChosenPin(0xff, 0x9c, 0x1c); // as they light up on the board in 3D, and the pins on the pages

struct Chosen {
    QSet<PinRef> parts; // without a number. One in a block is there once for each use of the block
    QSet<PinRef> pins;
    QSet<QUuid> nets;

    bool isEmpty() const { return parts.isEmpty() && pins.isEmpty() && nets.isEmpty(); }
    void add(const Chosen& more);
    bool operator==(const Chosen&) const = default;
};

// The one place that knows what is chosen in an open design. It is no part of the design: nothing of it is saved or undone.
class Choice : public QObject {
    Q_OBJECT
public:
    using QObject::QObject;

    const Chosen& chosen() const { return m_chosen; }
    // `by`: the view it was picked in, which shows it already; null: somebody beside the views asks for it.
    void set(Chosen chosen, const QObject* by = nullptr);
    // After a change of the design: without what is gone. Says nothing, as the views look again then anyway.
    void follow(const Design& now, const QHash<QUuid, QUuid>& replaced);

signals:
    void changed(const QObject* by);

private:
    Chosen m_chosen;
};

// --- what a pick means ----------------------------------------------------------------------------------

// Of things on a page: symbols and their texts stand for parts, boxes for all parts in them, and wires and names for nets. What is
// drawn in a block that is used twice stands for both.
Chosen chosenOnPage(const Design& design, const Drawn& drawn, const QUuid& page, const QSet<QUuid>& items);
// The pin whose line is within reach of a place on a page, with its net. Nothing: none is.
Chosen chosenPin(const Design& design, const QUuid& page, Point at, Length reach);

Chosen chosenOnBoard(const Design& design, const QSet<QUuid>& items);
// The pad of a part that lies there, with its net.
Chosen chosenPad(const LayoutScene& scene, const QUuid& placement, Point at, Length reach, const Look& look);
// Likewise by the number of the pad, as partOfFace() has it of a lead.
Chosen chosenLead(const LayoutScene& scene, const PinRef& lead);
// The copper that is seen at a place on one face of the board: a pad with its net, or the net.
Chosen chosenOnFace(const LayoutScene& scene, Point at, bool bottom);

// --- what of it a view shows ----------------------------------------------------------------------------

struct PageShows {
    QSet<QUuid> symbols, boxes; // boxes: with a chosen part inside
    QSet<QUuid> lines;
    std::vector<Point> pins; // where the chosen ones end
    std::vector<Point> ends; // likewise, those of chosen nets
    planar::Bounds box;      // round all of it

    bool isEmpty() const { return symbols.isEmpty() && boxes.isEmpty() && lines.isEmpty() && pins.empty() && ends.empty(); }
};
PageShows shownOn(const Design& design, const Drawn& drawn, const Page& page, const Chosen& chosen);
// The page to look at it: this one if it has some of it, or else the first that has, before those with a box for it. Null: none.
QUuid pageFor(const Design& design, const Drawn& drawn, const Chosen& chosen, const QUuid& now = {});

struct LayoutShows {
    QSet<QUuid> lit;         // parts and nets, as the scene marks them
    std::vector<Point> pads; // of the chosen pins
    planar::Bounds box;
};
LayoutShows shownOn(const LayoutScene& scene, const Chosen& chosen);

struct SolidShows {
    std::vector<std::string> parts;       // as solidKey() calls them
    std::vector<doc::PrintLayer> copper;  // of the nets, and above it the pads of the pins
    bool bottom = false;                  // the parts, or else the pins, are all on the underside
};
SolidShows shownOnSolid(const LayoutScene& scene, const Chosen& chosen);

// "R1", "R1.2 (SDA)" or "3 parts, 2 nets", for a line of text. The rest: those of the parts that are not on the board.
QString nameOf(const Design& design, const Chosen& chosen);
QStringList notPlaced(const Design& design, const Chosen& chosen);

} // namespace bl::board
