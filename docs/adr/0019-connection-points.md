# 0019. Connection points

- **Status:** Accepted
- **Date:** 2026-12-28

## Context

A wire has to know where it goes in, which way it leaves, which pin that is and how far it must run straight. The shape
of a connector does not say this, and most connectors come as a STEP file from their maker, without features or names. A
newer file of the same connector numbers its faces in another order.

## Decision

**A feature of the part.** The pins belong to the connector, wherever it is used. Kept in the assembly they would be
entered again for each product. The feature follows the coordinate system: it changes no body, it can be suppressed, takes
part in configurations and equations, and a mate may use it as a frame.

**What it stores.** The place of the first pin, the direction out, the direction up, a straight length, and the pins: how
many to a row, how many rows, the pin in the far corner, the order they are counted in and the first number. For each pin
a name and a signal, and a number of its own where the count does not fit. Rows and grids are one feature, never one
feature for each pin. Its frame has Z out of the connector, Y up and X along the rows, with the origin at the first pin.
Rows can lie at different depths; they are spread evenly between the two picks.

**Numbers or a reference.** Each place and each direction is either typed numbers or a reference to a face, an edge or a
reference feature (ADR 0003).

- On a body made by features, a pick is a reference: the points follow the model.
- On a body that was read from a file, a pick is turned into numbers. The names of its faces are only their order in the
  file, so in a changed file the same name can belong to another face, and nobody would be told. Numbers stay where they
  were put when the file behind them is replaced, because makers keep the origin of their parts.

The user can change either with **Follow the model**.

**Clips are the same feature** with another kind: the wire passes through, so the straight length counts in both
directions, and instead of pins there is the thickest bundle it holds. A route asks both kinds for the same things.

**Parts whose file must not change** (a maker's part, a library that can only be read) keep their points in a small file
beside them, or in the user's own folder where that place cannot be written to. It holds the same data in the same form
as the feature, and is found by the part's file id or the STEP file's check sum and name. Points in the part itself win.

## Consequences

Routes, mates, wire lists and mating pairs refer to a point by the part, the feature and the number of the pin, so
renumbering is a change they have to follow. A connector whose origin moved in a new file needs its points moved once,
which is typing three numbers. Pins that are not on a regular grid have places of their own, measured from their faces by
**Find pins** or from the first pin and the last. Such a feature remembers that every pin was on an end or a hole, and says
which ones are gone when the file behind it is replaced. A point that somebody put in the air says nothing.
