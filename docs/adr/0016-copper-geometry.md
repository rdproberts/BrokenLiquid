# 0016. Copper areas on the nanometre grid

- **Status** Accepted (trial passed)

## Decision

Use planar::Point throughout. The working square extends from −1,000 to +1,000 mm on both
axes, including any clearance and the width of the tracks. This allows a board up to two
metres across. Reject larger coordinates before arithmetic. The determinant of two edge
directions is bounded by 8 × 10¹⁸. Products involving an intersection numerator and a
coordinate and sums of signed areas use two 64-bit limbs. There is no machine-dependent
extended precision in a side test. Where a quotient or a square root is needed, floating
point may guess it, and exact products correct the guess.

Use a sweep to split the segments and select the boundary of the result. The published
starting point is F. Martínez, A. J. Rueda and F. R. Feito,
[A new algorithm for computing Boolean operations on polygons](https://www.sciencedirect.com/science/article/pii/S0098300408002793).
Our sweep keeps the active edges in horizontal bands and compares those that share one.
It handles coincident spans by inserting their ends. The winding is counted with a ray
once for each connected piece and carried from span to span round the corners from there.
A span stays only when the Boolean result differs on its two sides. Raw contours use
parity, so retracing a contour cancels it. A batch of already formed areas uses nonzero
winding for union.

## Finite precision

A rounded crossing bends its edges, and a bent edge can cross others again. Splitting
until nothing crosses does end, but not soon: between two nearly parallel edges the
crossing can creep along by a nanometre at a time. We tried it first: a limit of 31
rounds failed for one random outline in a few hundred, and without a limit some took
minutes. So we round by grid cells, after J. D. Hobby,
[Practical segment intersection with finite precision output](https://www.sciencedirect.com/science/article/pii/S0925772199000218):

- A crossing goes to the middle of the cell it lies in. A cell includes its lower and left
  sides only, so every place belongs to one cell.
- Every edge that runs through this cell is bent to its middle as well.
- An edge bent like this also goes to the corners whose cells it runs through, and takes
  along whatever else runs through those.

Bent edges then meet at corners only, however close they were, so nothing is repeated and
no construction is refused. Edges move by less than a nanometre and never change sides:
an area between them may vanish, but it does not turn over. The last rule differs from
the paper, which bends edges to every corner they pass. We leave edges without a crossing
alone, so that cleaning a clean area changes nothing. Features thinner than a grid cell may
disappear. This is a grid model, not an exact representation of arbitrary rational polygons.

Trace edges with copper to the left. Exteriors are counterclockwise and holes clockwise.
Separate loops touching at a point, drop straight-through vertices and zero area loops,
start each ring at its least vertex and sort the rings. There is no repeated closing
vertex in storage. Area comparison then compares ordinary lists of points.

## Curves and offsets

Store chords. Split circular sweeps by bisecting their directions with integer arithmetic,
until a chord stays within 500 nm of the circle, direction normalisation and rounding
included. A disk of 1 mm radius has 128 corners. This is a modelling tolerance, not a
manufacturing clearance. Track widths are given by their half width, so both sides use
the same radius.

An offset moves every edge and goes on to the next one round the corner or, on the inner
side of a corner, back through it. The result is where this path has a positive winding.
Round offsets use the same polygonal disk both ways. Move each edge by the disk vertex
furthest along its normal, then follow the disk between these vertices at outside corners. This avoids losing area from mismatched chords on sloping sides.
Square corners extend the sides up to four radii and fall back to a cut beyond that
limit to avoid long spikes. Cut corners use the chord. Distances reported in nm can use
floating point after exact tests for contact and containment.

## Copper trial

Use a 100 mm square with 2,000 obstacles that may overlap, in two mixes: rectangles only,
and rectangles, rounded rectangles, disks and tracks in turn, up to 2 mm across. Check the
remaining area against separate slow calculations: for rectangles an exact sum over the
strips between successive obstacle sides, for the mix the free length along 200,000 lines.
The targets are under 100 ms and a relative error of at most one part in a million.

Both hold with room to spare (`spikes/copper`, best of five on a Core i7-8086K, Windows
x64, MSVC 14.44, RelWithDebInfo):

| Obstacles | Time | Relative error |
|---|---|---|
| Rectangles | 10 ms | 0 |
| Mixed, about 130,000 corners | 72 ms | 1.4 × 10⁻⁷, that of the slow sum |

Two thousand disks of 0.3 to 2 mm, the worst case with 217,000 corners, take 125 ms.
Joining 10,000 track outlines takes 94 ms.
