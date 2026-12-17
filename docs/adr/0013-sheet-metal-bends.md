# 0013. Sheet metal bends belong to the rebuilt sheet

- **Status:** Proposed
- **Date:** 2026-12-16

## Context

A bend has two cylindrical faces. Changing the thickness, cutting the sheet or moving the
body can replace those faces. Unfolding needs the current surfaces and the rule that located
the neutral layer.

## Decision

The first base flange owns one rule set and identifies the sheet body in each rebuild
snapshot. Later features inherit the rules. A local radius overrides the part radius only
on the affected feature. Store the sketches, named edge references and dimensions in the part.

Publish bends from the finished body. Match concentric inner and outer cylindrical faces a
thickness apart over the same sweep. Keep their persistent references (ADR 0003), axis,
starting radial direction, swept angle in radians, inside radius, thickness and K-factor.
The developed length is the angle times the sum of inside radius and K times thickness.

## Consequences

A rule edit rebuilds its dependants. Undo and opening a file recover the records from the
geometry. No separate list of bend coordinates can go stale. An operation which removes
a cylindrical skin also removes that bend from the list. Flat patterns can resolve both
skins and follow their tangent neighbours in the final solid.
