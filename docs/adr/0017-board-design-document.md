# 0017. The board design: one file for circuit, layout and components

- **Status** Accepted
- **Date** 2026-12-28

## Context

A board is drawn twice: as a circuit, and as copper. Where these are two files, somebody has to carry changes from one
to the other, and forgets. The parts used on the board come from libraries that change, and the board has to fit a
housing that is designed at the same time.

## Decision

**One file, `.blpcb`**: a ZIP of small JSON files, like our other documents (ADR 0008), or the same as one text file for
those who keep designs in version control. It holds

| Part | Contents |
|---|---|
| Circuit | Components, blocks, pages with what is drawn on them, and the nets' ids and names |
| Layout | Outline, layers, where components stand, tracks, vias, areas |
| Parts used | A copy of every symbol, footprint and body, each under a name that is unique in the design |
| Rules | Distances and widths, net classes |

**It is no part of `.blelec`.** The same board goes into several products and has revisions of its own. The electrical
project sees it from outside, as a device with connectors, and the assembly as a component.

**Stored and worked out.** What is drawn is stored. What is connected is worked out from it after every edit, from
nothing: pieces of wire first, page by page, then names, blocks and pins. A circuit of 2,000 parts takes about
ten milliseconds, so nothing is kept that could be out of date. The rules are written at `electrical::jointsOf` and
`board::connect`. In short: lines join where something stands, not where they cross; a label holds within its
block, a supply everywhere; no pin is connected to anything that is not drawn.

**Nets keep their ids.** Copper, classes and rules refer to nets, so a net has to stay the same net while the drawing round it
changes. The ids and names are therefore stored, with the pins each net had. After an edit a net of before lives on in
the one that has pins of it and its given name, otherwise in the one with most of its pins, and only without a pin in
common in one that is called the same. Of two nets that are joined, one id is left, and the result says which one
replaces the other. When a net is split, the part with its name keeps the id. A name moved from one wire to another
leaves the ids where they were, because the copper on those pads has not moved either. Names nobody gave are numbers
(`N12`), kept like ids.

**From the circuit to the layout.** Both are in one file and one undo history, but the layout does not change by itself
when the circuit does. For each part on the board it keeps what the circuit said when that was last taken over: reference,
value, footprint, and the net of each pad. Of the nets on the board it keeps the names. Everything on the side of the board
reads that, so the two can differ, and the difference can be shown, saved, opened again and applied line by line. Update from
Schematic does that; parts are matched by id. Copper gets the net of the pads it touches, and where these are on several nets
it stays as it is and is listed.

Only what differs is written into the file. A board that is in step is stored as if nothing were kept, and a file from before
this was kept is in step. A net that comes back with the same pins under another id is the same net to the board.

**Blocks used several times.** A block is drawn once, on pages of its own, and placed as a box any number of times. A
part in it is there once for each use: it is named by the boxes one goes through and its own id. It has one symbol and
one value, and a reference for each use.

**Copies of what is used.** A design opens the same in ten years and on another computer, so it keeps its symbols,
footprints and bodies, each with the library it came from and what it was called there. "Update from library" compares,
and changes only what is chosen. A component names its symbol and
footprint; what the two drawings of a symbol (IEC and ANSI) share is its pins, so the style is one setting of the design, for
all its pages.

**Pages are sheets.** A page has a size, a border and a title block as a sheet of a drawing has, from the same templates
(`electrical/PageSheet.h`). What the title blocks say is kept once. What is copied from a page is a small design of one page,
with the parts, symbols and footprints it needs, so that pasting into another board is the same as into this one.

**The outline is one of our sketches**, stored as a part stores its sketches, with dimensions and relations. It can
be made in the context of an assembly (ADR 0015) and then has the same links as a part's sketch, ordered by feature
(ADR 0022). The layout shows and edits this sketch. The 3D board is built from it. In it the outermost closed line is the
edge, circles and slots are holes, and other closed lines are cut-outs. A name, a size or a plating that a hole has is kept
with its curve. Keep-outs and height limits are sketches of the same kind, one each, with what they forbid beside them.
Everything else (`board::FormShape`, the corners of a keep-out) is worked out from the sketches and never stored. What an
older file or an import has as bare lines on the outline layer becomes a sketch when it comes in.

**Lines of a sketch in whole nanometres** have to be the same on every computer, or two people would order different boards.
A coordinate is rounded in two steps, first to a thousandth of a nanometre and then to a whole one, halves upwards, so that
the last digits a solver leaves behind decide nothing. An arc is halved, and halved again, until each straight piece is
within 490 nm of it, and only then are the places in between rounded. That takes sums, products, quotients and square roots,
which IEEE 754 defines to the last bit, and no sine, which every library rounds its own way. The compiler may not join a
product and a sum (`-ffp-contract=off`). Tests compare the points with numbers that were written down once.

**Places are whole nanometres** (ADR 0016), on pages as well, so that two ends meet or do not. Files give millimetres,
whose sixth decimal is the nanometre, and are read back exactly. A layout has an origin that the window counts from and
draws its grid through. It is a setting: moving it changes no place.

**Undo** keeps whole designs, not a list of what was done. What has not changed is shared: pages and pins in Qt's
containers, whose copies are the same memory until one is changed, and the long lists (components and nets) in blocks of
64 of which a step holds only its own (`core/SharedBlocks.h`). A hundred changes to a circuit of 2,000 parts take a few
megabytes.

**What lies on the board** (parts, tracks, vias, areas, drawings, keep-outs) is found by its id, in one of 512 groups that
copies share until something in one changes (`core/SharedMap.h`). With 50,000 tracks a copy of the design costs nothing, a
step of the history about 20 KB, and what differs between two designs is found by looking at the groups they do not share.
That difference (`board::changesBetween`) is what the document tells its listeners, and what those that work things out
from the layout go by. Files list these things in the order of their ids: one more track is one more entry, wherever it is.

**What is joined on the board** is worked out, like the nets. Pieces of copper of one net touch when they share a layer and
have no gap between them; the shortest lines that would join the rest are kept net by net and found again only for the nets
an edit touches (`board::Continuity`).

**Copper areas** are the one exception to storing nothing that is worked out, because filling them takes longer than opening a
file should. What is stored of an area is its boundary, or that it goes along with the edge of the board, and how it is
filled. The copper is kept beside that, in a file of its own within the ZIP, together with a number for everything it was
worked out from (`board::Filling`). When a file is opened, that number is worked out anew, and copper that has another one
is out of date and filled again. Files are only written with copper that is as it should be; a design in one text file goes
without. The copper is no step of the undo history either. How areas are filled is written at `board/Filling.h`.

**A preview until boards are released.** New boards are only offered to those who turn that on in Options, and are marked as
a preview. A file somebody has always opens. Until then the format may change without older files being carried over.

## Consequences

- There is no "update the board from the schematic" to run or forget.
- The pins of nets stand in the file although they could be worked out. They are only read to find ids again. Someone who
  edits the text by hand can leave them out, and gets new ids.
- Reviewing a change in version control shows drawing and layout together; ids make it wordy.
- A block's parts share one value. A second value needs a second block.
- The format may change until boards are released.
