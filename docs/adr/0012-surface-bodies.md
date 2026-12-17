# 0012. Surface bodies follow the topology of the built shape

- **Status:** Proposed
- **Date:** 2026-12-16

## Context

A part may contain solids and sheets. Imports, copies and later operations
such as knitting can all produce a sheet. A closed shell only becomes material
when an operation turns it into a solid.

## Decision

Use the same body IDs, history, display attributes and face names (ADR 0003)
for both. A built shape containing faces and no solid is a surface body.
Derive this from topology after rebuild, including for imported shapes.
Store the recipe and body ID in the part file as usual. A separate flag could
disagree with the rebuilt shape after an edit or when opening an older file.

## Consequences

A feature can return a face, a shell or several sheets in a compound. Keep
solids separate from sheets when building a part. References and selections
can use either kind. Only solids contribute volume, mass or material for
booleans and mesh exports. Surface bodies retain area and can travel through
STEP and IGES. A later operation making a solid needs no change of file format.
