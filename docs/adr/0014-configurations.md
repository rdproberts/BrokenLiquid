# 0014. Part configurations as sparse overrides

- **Status** Proposed
- **Date** 2026-12-17

## Context

A family of parts shares a feature history. Two occurrences of the same file can need different
sizes and different suppression states at the same time. Mates and dimensions must keep their
references when a size changes.

## Decision

Keep named rows in the part. An absent cell inherits the part value. Column names use existing
dimension slots and global variables, plus `suppress:Feature`, `material` and `property:Name`.
The panel and CSV use the same keys. A part without a table starts with an empty Default row.

Before comparing feature inputs, restore the part values hidden by the previous row and apply
the chosen row. Evaluate its expressions with the part equations in one dependency graph.
Keep the hidden values with the built model for switching and undo. Save the underlying inputs
and the table. Keep feature ids and the naming rules of ADR 0003 throughout.

A component or drawing view can name a row. An empty selection follows the part's active row.
Cache evaluated variants alongside their source part. A missing row produces a reference error.

## Consequences

The unchanged prefix of the history stays reusable. Suppressed features can leave broken picks,
which the normal mate and drawing rebuilds report. A file opened without choosing a row has
the same result it had before configurations were added.
