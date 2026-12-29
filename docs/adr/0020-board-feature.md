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
