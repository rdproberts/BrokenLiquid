# 0020. One Board feature with stable placement identities

## Decision

The part stores a snapshot supplied by a reader or design. The plain input in
`doc/BoardShape.h` knows nothing about the reader. Lengths are whole nanometres
and angles are degrees. The board occupies Z = 0 to thickness. Each contour is
a closed walk, with a permanent id on each line or arc. The reader keeps these
ids across revisions. Splitting a line leaves its id on the surviving segment.
Hole names and part references must likewise be unique. Order carries no identity.

A feature owns the plate and one body occurrence per placement. The plate gets
its usual body id. A placement id derives from the feature id and the reference.
The tree groups the placements under the feature. Shared local shapes are placed
by rigid locations. The origin is the mounting point. Local +Z points away from
the board. Bottom placements turn over about X before turning about board Z.
The snapshot holds a single copy of each supplied model. With no model, equal
footprint boxes and heights share a solid. No external file is needed to rebuild.

Use the feature key and a reserved board path in persistent names. Plate caps
are `top` and `bottom`. Extrusion history maps profile edges to `outline.4`
and drill walls to names such as `H3`. A hole over the edge of the board, or into
another hole, is drilled after the plate is made and keeps its name. A box's outward cap gets the reference
(`J1`), its other faces get local roles under that reference. A supplied model
uses its own fixed local face order within the reference. Changing the model
itself requires a fresh model identity. For a lost board identity, geometric
repair could attach a mate to the next connector. Stop resolution at a missing
name in this case, for both faces and edges (ADR 0003).

## Consequences

Replacing the snapshot in one edit gives the existing rebuild, undo and assembly
mechanisms the same targets on a new revision. A deleted reference must be
reported. The input carries plating, pin signals and space reservations for later
tools. These have no material volume. The snapshot is a copy, never another
editable layout. A later file link owns change detection and reload.

## The live board of a design

A design in our own format is no snapshot. `board::SolidBoard` works out a part with one Board feature from the design each
time and never stores it. The part takes over from the one before what has not changed: a body is made again only when its
placement or its shape differs, and the plate only when the outline or a hole does. After one of 500 parts has moved,
everything else is the same object in memory, so the 3D view changes one thing.

The Board feature and the plate have the same id in every design. A part is called by the id of its component, so another
reference, value or place takes no mate off it. The assembly is then told of a missing part in words, as nobody knows a part
by its id. A footprint that is only a hole gives a hole that is called by its component. Holes of the outline keep the names
they have there.

The bodies of packages and models are made once for each kind and shared through `BoardShape::bodies`. A design turns parts on
the bottom over left to right, while the Board feature turns them over about X. Half a turn lies between the two.

Copper, openings in the solder mask and print are flat shapes a hundredth of a millimetre above the faces
(`doc/BoardPrint.h`, `board/SolidPrint.h`). They belong to the part but are no bodies: nothing picks, measures, weighs, cuts,
draws or exports them, and they are worked out only when a view shows them. Pictures laid on the faces were measured against
them, on a board of 272 x 284 mm with 500 parts and 20,000 tracks:

| | The first time | After one track has changed | Memory | Finest detail |
|---|---|---|---|---|
| Flat shapes, 1.0 million triangles | 1.0 s | 0.12 s | 51 MB on the graphics card | the shape itself |
| Pictures of 4096 pixels, both sides | 1.3 s | 0.6 s for its side | 129 MB | 0.07 mm |
| Pictures of 8192 pixels, both sides | 2.9 s | 1.4 s for its side | 514 MB | 0.035 mm |

So the shapes are used. They stay sharp however close one looks, a section plane cuts them, and holes need no care of their
own. The benchmark `board.solid-print` watches over their time.

**An assembly takes a design as it takes a part.** `assembly::PartReader` says how a file of another kind becomes a part, and
`PartCache` asks it. Everything that works with components goes through that cache: mates, patterns, interference, sections,
parts lists, drawings, sub-assemblies, packing. None of it knows about boards. The reader is registered with the document
types, because the library for assemblies does not know the one for boards. A board shows its file as last saved, as a part does.

The board itself is what somebody edits. Its 3D page and `board.solid` in Python show the part and refuse to change it.

## Board reload trial

The test `BoardShape.Reload` uses the two revisions in
`spikes/board-reload/Board.h`. A fixed interface card carries a locating pin
and two gauges. The second revision clips a corner, adds H4 before H3, moves
J1 by 7 mm and drops R1. The same assembly was solved before and after
replacing its board. All four mates held initially. On reload the pin stayed
on H3 and the top, at (5, 5, 1.6) mm. Its two mates and the gauge mate on J1
remained OK. The gauge moved from X = 29 to X = 36 mm. R1's mate alone
broke and identified R1. The shortened outline edge kept its name. A second
test put R2 exactly on R1's old footprint. Neither face nor edge transferred.

The 500-part correctness test built and changed the array in 20 ms on the
development machine, including the test assertions. That is inside the 5 s
target for this simple case. No file parsing, graphics refresh, detailed models
or progress display were measured. These are original fixtures. A board from
production still needs a trial when one is available.
