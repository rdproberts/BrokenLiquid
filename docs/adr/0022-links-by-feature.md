# 0022. Links by feature

- **Status:** Accepted
- **Date:** 2026-12-29

## Decision

A part has an ordered history. Its sketch support, projections and extrusion limits take their
inputs from the assembly. Each needs the source up to the feature that made the selected geometry.
A plane or datum has an id. A face has its maker's key and an edge needs both its faces. Use the
later maker for a set. A nested assembly is already built. Where the maker is unknown use the whole
source. Another occurrence of the very same file still cannot supply a link back to itself.

Split each history just before features with live inputs. Each run needs its predecessor and the
runs that supply its first feature. Walk these prerequisites first. Meeting a run still on the
walk means a true circle. Report the features on that walk before accepting a link or change of
history. Only a circle that goes through the edited part and was not there before is refused:
files edited apart can bring one with them, and the edit may be what mends it. A standard plane of
a component needs none of its features. Frozen links take no part. A suppressed maker cannot supply replacement geometry.

Prefer a finished source whenever that adds no circle, so that a whole face still includes holes
made later. Otherwise take the run containing the maker. For example the box walls supply the lid
before the lid supplies the opening in the box. Use a stable order for that choice.

Build only as far as another part needs, then resume from the saved result of the last feature.
A part with one uninterrupted history takes one pass. Each distinct intermediate result needed
by another part can add one stop, with no feature built twice. Keep intermediate results private.
Reuse unchanged parts when their inputs and relative placements still match. The mate solver keeps
its existing rule for parts held by their first sketch.

A file opened alone still shows the last saved plane, projected curves and limiting surface.
Opening the assembly reconnects the live links. A broken link keeps the last geometry with a
diagnostic. Breaking deliberately keeps that geometry without the link. No file format change.
