# Push and shove in a channel

This BD0 trial asks one question. Can a pointer move a chain of eight connected
tracks and two vias and put everything back within a 16.67 ms step? It also
tries a denser bus, a fixed obstacle, a corner and a chain ending at a lock.

![At rest, moving and blocked](channel.svg)

## Method

This is an independent experiment under [ADR 0023](../../docs/adr/0023-routing-clean-room.md).
It uses the initial widths and clearance from section 5.9 of the electrical plan.
The layout dimensions, movement range and depth limit are choices for this trial.

Keep the tracks in left to right order. Give each a vertical middle run and
two fixed ends. Where an end is offset, join it to the middle with a 45 degree
lead. Moving the middle costs exactly that much vertical room at the end.
A via is a disc on the middle run and travels with its connection.

For every pointer sample, start with the last clicked geometry. Route from the
origin to the pointer with a diagonal and one straight run. Pass the rightmost
edge of that new track to the first neighbour. Leave a gap and half the width
of the neighbour, then move its middle to the right if necessary. Pass the new
edge on until a track already fits. Allow for the widest part of a route even
when the pointer is above its via. This conservative choice makes it possible
to jump across the whole channel between samples without skipping a track.

A lock, an exhausted lead or the depth limit discards the entire proposal.
The limit is 40 tracks and the test also forces a stop at seven. A legal click
accepts the whole proposal. Recomputing from the unchanged start means that
backing up releases pressure in exactly the reverse order. No displacement
history is needed.

## Checks

The fast rule only applies in these ordered channels. The pitch leaves space
between the parallel diagonal leads even at the narrowest spacing. A separate
slow check looks at every pair of different routes after each step, including
the new drawing. It checks segment crossings and the four endpoint distances
between capsules, treating a via as a zero-length capsule. It checks the lead
directions, continuity, terminals, via contact, locks and full rollback. Every
frame on the return journey must equal its outbound counterpart.

Run the spike_shove target through CTest. Each of five scenes has 121 samples
out and back and 200 additional random pointer positions, each followed by a
return. Seeds are 23000 through 23004. There are also checks for the depth
limit, exhausted space, a click and a rejected click.

## Result

Yes for this channel. In the eight-track scene all eight tracks and both
vias moved, the endpoints stayed put and all samples matched on the return
journey. All 1,000 random moves and their returns passed the independent
check. The 32-track scene also moved the entire bus.

One CTest run on a Core i7-8086K at 4 GHz, Windows x64, RelWithDebInfo.
Times include copying the saved geometry and proposing a step. They exclude
the independent check, input and rendering.

| Scene | Median (µs) | Worst (µs) | Refused out of 121 |
|---|---:|---:|---:|
| Eight tracks, two vias | 3.2 | 19.0 | 0 |
| Dense bus, 32 tracks | 10.9 | 67.8 | 0 |
| Fixed via on the first track | 2.0 | 18.9 | 103 |
| Corner | 3.5 | 24.1 | 0 |
| Sixth track locked | 3.2 | 16.0 | 77 |

Every proposal fit within 16.67 ms. The two fixed cases stopped short of
the goal as expected and left no partial edits. This supports building a
bounded interactive router. Finding a legal route around fixed copper in a
general layout remains unproven.

## Scope

The experiment handles a single stroke in an ordered channel. The leads may
change length but their ends cannot move. A wider via reserves more room than
necessary. The corner is a pre-existing 45 degree bend on the outside track.
There is no search for alternative paths, no arbitrary fan-out and no change
of layer. A refusal leaves the drawing at its saved state.

For BD5, use a neighbourhood index and a local copy of the affected connections.
Find the shortest legal detour around each obstruction, propagate changes from
both terminals of a moved via and recheck all affected layers. Bound both depth
and elapsed time. When either runs out, keep the existing copper fixed and
try walking the new route round it. Retain the slow independent checker for
tests on small layouts and review patents before starting that work.
