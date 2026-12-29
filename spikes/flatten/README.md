# Harness flattening trial

## Result

The five full-size harnesses below laid out without overlap. The independent
all-pairs test also passed 500 seeded trees of 4 to 21 nodes and one harness
with 200 connectors. Each full-size length was checked to 0.001 mm. A repeat
run made five byte-identical SVG files in this build. These are original test
designs. The pin rows show the space reserved for a table.

| Drawing | Connectors | What to inspect |
|---|---:|---|
| [Instrument lead](lead.svg) | 2 | Both clips change the direction of the trunk. |
| [Short drops](stubs.svg) | 6 | Two short drops sit next to a 450 mm run. |
| [Splice fan](fan.svg) | 11 | Four branches leave the splice in the same direction in space. They spread around the four tables. |
| [Return loop](loop.svg) | 10 | The two A marks are the halves of one 140 mm return. |
| [Terminal bank](bank.svg) | 40 | Check the two rows of plugs all the way along the trunk. |

The full-size line lengths run from node centre to node centre. A connector
table covers its end of the line. The drawing keeps one rectangle for both.
The 1 mm default gap is an adjustable drawing choice. It says nothing about
physical clearance. The SVG page is full size in mm. Print at actual size
to keep that scale. A line's title gives its segment id and full length.

## Method and limits

Start from the chosen trunk, then place saved branches before new ones.
Use the angle between the incoming and outgoing directions in space. The
dominant component of the cross product gives the side. Search both ways
in 10-degree steps around that starting angle. Test line widths, envelopes
and cut marks, stepping back to an earlier choice on a conflict. Sleeves
meet at a common node and must fan out by at least 20 degrees. These are
layout choices, independent of any wire standard. Each extra edge gets
one cut. Keep a held angle and optional fractional bend by segment id.

For a compact page, shorten each length L to log(1 + kL) / k. This is
increasing for positive lengths. Raise k in steps and test the extents
of the whole layout, keeping the table sizes. The short-drop drawing fit
a 270 by 165 mm page in the test, preserving the length order. The output
retains the true lengths for labels. No text measurement or leader routing
is in this trial.

The bounded search can miss a solution between angle steps or run out of
choices, especially on a crowded page. It reports failure and leaves the
saved arrangement alone. There is no claim that every graph can fit. The
tests compare all pairs using a separate intersection and distance check.
They also cover a saved bend, a length change, a new branch, impossible
locks and a page smaller than one connector.

## Repeating the trial

Build the `spike_flatten` target and run `build/dev-local/bin/spike_flatten.exe spikes/flatten`
from the workspace root. This overwrites the five drawings. The numerical
checks are the `RouteFlatten.*` tests.
