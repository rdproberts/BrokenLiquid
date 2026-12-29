# 0021. A harness is a part made in place

## Decision

Keep a harness in an ordinary part with one Route feature. A component then
has the usual section, interference, exchange, drawing, visibility and bill
of materials behaviour. It can also open alone.

Route stores a graph with permanent node and segment ids. A node is a pin,
clip, splice, junction or free point. It holds its link in context when there
is one, and the last position, direction and straight exit length. A segment
holds its ordered endpoints and guides, curve style, requested radius and
the wire ids that use it. Retain the wire definitions needed to open alone
as a snapshot and show when these or linked positions are stale. An edit
keeps surviving ids. A split gives a new id to the new length.

Use the feature key and segment id for the swept wall. An end gets its node
id and segment id. Distinguish multiple wall pieces by the bounding guide ids
and their role (run, bend or exit), never a display sample number. Optional
individual wire bodies add the wire id. Keep a node reference for each clip
and pin. Later operations carry these names by their construction history
as in ADR 0003. The solid and names belong to the part feature. This trial
builds only its centreline.

## Geometry

Work in millimetres. The directions at the two pins point from the pin into
the route. Convert the last one to the direction of travel. A clip direction
is in travel order. Preserve straight leads before fitting the rest. Round
a straight route by tangent circular arcs. Free corners are the intersections
of the construction lines. A directed clip lies on the actual path.

For a smooth route, interpolate the guides with a common tangent at each join.
Choose handles by bending and total turn with a penalty for exceeding curvature.
Keep the controls progressing along the chord where the directions allow it.
The turn of the inscribed guide polygon is a lower bound. Across a directed
guide count the angles to and from its tangent separately. Report the excess
and the worst radius, even where a requested bend cannot fit. A local fit
cannot prove that no other route exists. A straight route with bends remains
available when an interpolating curve is unsuitable.

A single cubic comes to a point where a pin faces away from where the wire
goes, which is common at connectors, however much room there is. Where the
cubic is tighter than the requested radius (or than a fiftieth of the chord),
use two circular bends with a straight run between them. The run is a common
tangent of both circles, found by working out each end from the other until
neither moves. A bend may turn by up to 270 degrees. Without room for the
radius take the widest one that fits, unless the cubic is wider still. In a
trial of 5,000 random routes with a requested 8 mm this took the number
of tight ones from 3,043 to 105. The shape changes from one form to the other
at the limit, so a pin turned slowly can make the wire settle anew there.

In the straight style a pin facing away gets two corners. A pin that looks
straight at the next one still gets a corner of its own where the next one
has any, as the run arrives from that corner and not from the pin.

## Accuracy and trial

Line and arc lengths are analytic. For cubics integrate speed with adaptive
parabolic quadrature, with a local error target of 1e-9 times the chord.
The tests require relative errors below 0.1% for length, including a two-turn
helix with 48 spans per turn. The fitted helix's minimum radius must be
within 0.2 mm of 30 + 16/30 mm. For nearest points and peak curvature,
split the derivative polynomial at its own extrema and bisect roots to
within 2^-44 of a span parameter. This is a numerical target for ordinary
input, with no bound on the conditioning of nearly coincident points.
The spatial tests allow 0.0001 mm on distance and 0.001 mm on radius
against a dense independent search. Drawing subdivisions use the requested
chord tolerance in mm, bounded by arc sag or the cubic control polygon.

In `spikes/route-shape/Trial.h` a ten-clip run has two directed pins and
straight exits of 10 and 12 mm. The 25 mm requested bend is a test input.
Moving clip five sideways by 6 mm changed the smallest radius from 129.111
to 40.752 mm. Turn was 1.108 radians against a lower bound of 1.096 before
the move, and 1.779 against 1.486 after it. All clips were hit. On an
i7-8086K in the local development build, the MovedWires correctness test
refit and checked 200 displaced wires in 65 ms, inside the 1 s target.
This covers the centreline only. It excludes sweeps, interference and display.

Smooth is suitable for this trial. Use straight runs with bends where the
smooth result has too much turn. The local search is no proof of global
optimality or clearance. It reports tight bends so the user can move a
guide. The test suite also checks 100 seeded runs for forward progress and
sensitivity to a 0.001 mm edit. It does not cover arbitrary guide orders
that force a route back across an earlier span.
