# 0018. The wiring project owns connections between devices

## Decision

A project can consist solely of a connection table. A drawing of that table
is a view. Store the physical wires, because two pins can share several wires,
a wire can have an open end, and cable cores, splices and harness membership
matter even when the resulting electrical signal is the same.

| Owner | Facts |
|---|---|
| Wiring project | Devices and their tags, locations, pins, wire numbers, ends, types and colours, cores, splices, harness membership and mapping to components |
| Assembly | The component occurrences, placements and structure |
| Connector part | Mechanical pin positions and directions |
| Harness part | Paths, branching in space and lengths |
| Board design | The circuit inside one board, copper, parts and outline |

Use persistent UUIDs for the project and its objects. References in the
project use ids, including the ordered wire ids of a cable. Keep one endpoint
on each side of a wire. Each names a pin or splice, or is explicitly open.
The wires of a splice follow from those ends. Do not store another list.
An assembly link has its file id and path. A device can point down a chain
of component ids from that root. No reverse assembly link is needed. A board
is one device with a source file link and a snapshot of its connector pins,
including the source pin key, signal and kind. Its internal nets do not join
external wires by spelling. A harness points to its part in the same way.

Store copies of the symbols and wire and cable types used in the project.
Read these values when opening, even when a library has changed. Refresh is
an explicit edit. The document layer owns the file container, undo stack
and any comparison with a newer source.

## Identity through edits

Signal membership is the connected components of pins, splices and wires.
Each wire joins its two non-empty ends. Open ends do not join one another.
Recompute on demand. Persist only explicit labels, each anchored to a pin,
splice or wire. Names never imply connectivity.

Use the oldest manual label in a group, then the oldest pin with a supplied
signal, then the oldest pin with a name. Otherwise use the oldest wire's
number or the isolated terminal's identifier. Within each list oldest means
first in insertion order. The oldest wire supplies the signal id where there
is one. With no wire use the terminal id. A merge leaves the other labels
intact so splitting again restores them. Removing an anchor removes its label.
Changing a wire end never transfers a pin label to another pin.

When splitting a wire, keep its id, number and core on the first length.
Append a new wire on the other side of the splice with the same type, colour
and harness, and the next number with the same letters in front. Deleting a device leaves its wires open and returns their ids.
A locked wire must be unlocked before either operation or an end change.
A refused edit leaves the original value untouched.

Tags share one namespace across devices, splices and cables. Wire numbers
have their own. Match without case and keep a high-water mark per prefix
so deleting or renaming the last member does not fill an old gap. The order
shown in a table never renumbers the stored objects.
