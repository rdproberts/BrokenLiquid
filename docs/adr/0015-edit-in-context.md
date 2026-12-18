# 0015. Editing a part in its assembly

- **Status** Proposed
- **Date** 2026-12-18

## Context

A lid can follow the rim of another component. Opening the lid alone must not need the
assembly, change its shape or start opening more files.

## Decision

Keep links on the consuming part, keyed by its feature id, assembly file id and the two
occurrences in that assembly. Store the source file id and the face or edge names of ADR 0003.
Use the assembly placements to express source geometry in the edited part's coordinates.

Keep the last sketch plane, fixed projected curves and limiting surface in the part file.
Outside its assembly the part builds from those inputs and reports its links out of context.
Inside it, refresh sources before dependants after placement, refusing cycles. Keep the last
geometry and explain missing references. Only an explicit save writes a changed part file.

Freezing skips updates. Breaking drops the link and leaves ordinary geometry. Both edits
are part transactions, so undo can restore a link.

## Consequences

Assembly rebuild needs no background file writes. A part used twice has one design context,
identified by the original occurrence. Projected curves keep their sketch ids so subsequent
features can keep their references.
