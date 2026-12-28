# 0023. Routing in a clean room

- **Status** Accepted

## Decision

The routing work stays under the project's MIT licence. The same restrictions
apply to every contributor and to any tool acting on a contributor's behalf.

Read our own plan, public descriptions of methods, research papers, published
format specifications and results of our own experiments. Do not search for,
open, read or use source, tests, patches or implementation notes derived from
programs under the GPL or a similar licence. In particular, never use another
router as a model, even when translating to a different language or changing
the names. Do not pass such material to a tool. If already familiar with an
implementation, choose an independent approach. Stop and flag any accidental
exposure before continuing work on the affected method.

For each method, put its origin next to the code or in a linked decision
record. Give author, title and publication link for a published idea, and
state what was used. For a trial of our own, record the construction,
assumptions, checks and measured limits so someone else can repeat it.
Distinguish trial dimensions from values for manufacturing.

Before BD5 starts, review relevant patents on interactive routing, including
obstacle displacement and restoring routes. Record the search terms, dates,
references and any questions to resolve before selecting the production
method. This early experiment does not settle those questions.

## First trial

The constraints come from ELECTRICAL.md sections 5.9 and 6 (BD0).
The displacement construction is an original experiment. See
[the trial notes](../../spikes/shove/README.md) for the method and evidence.

On a Core i7-8086K running Windows x64, the eight-track, two-via channel
took 3.2 µs median and 19 µs worst to propose a move. This met the 16.67 ms
budget for computation in the trial. Both locked scenes rolled back and
all 1,000 seeded moves and returns passed. General routing, rendering and
alternative paths around fixed obstacles are outside this result.
