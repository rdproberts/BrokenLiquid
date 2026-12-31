# BrokenLiquid: electrical design

*Approved as a plan on 22 December 2026. Work started on 27 December 2026 on the branch `electrical`, beside the
first releases and not part of them. It works out track T2 of [LONG_TERM.md](LONG_TERM.md) in detail, and shares its route code with track T3 (pipes, tubes and
ducts).*

## The short version

- **What it is.** One program for the housing, the circuit board inside it, and the wiring between the
  boards: 3D model, circuit schematic, board layout, wiring diagram, harness, and the files to have all
  of it made.
- **For everyone.** BrokenLiquid is general software. If we can build something, it is in this plan; the labels say
  *when*, not *whether*. Four rows are left out, because we could not do them honestly
  ([section 3.20](#320-what-stays-out-and-why)).
- **Our own work, from the ground up**, circuit board design included: schematic, layout, 3D view, Gerber output.
- **The main idea.** Every fact has one home. The board's outline is *one* sketch, seen from the housing and
  from the layout. A connection is stored *once*, seen in the schematic, the table and the 3D harness. There
  is no "push to the other side" step that someone can forget.
- **The order.** Whatever other things stand on comes first: boards from other programs, then our own board design,
  then cables and harnesses. That is the first complete release. Then faster routing, machine schematics and panels,
  and after those everything marked *Later*: flexible boards, exchange formats, autorouter, simulation, buildings.
- **The size.** About six times Phase 8, and the first complete release is a bit under half of it (section 6).
- **Tested without outside testers.** There are none at this stage, so every step proves itself by checks a computer can
  do. What only a real board or a real harness can show is marked *Preview* until someone has made one (section 7).
- **What it is not.** A tool that certifies that a design is safe or complies with a standard.

**[Section 9](#9-decisions)** lists the decisions, and what was decided or assumed for each.

### Where to find the main parts

| Part | Where |
|---|---|
| 3D model of the housing and all its parts | BrokenLiquid as it is today |
| Components with symbol, footprint and 3D body in one; your own 3D part can be the body, or give the footprint | [LIB](#314-components-and-their-library-lib) |
| Circuit schematic | [CIR](#313-circuit-schematics-cir), on the editor of [SCH](#37-schematics-sch) |
| Board layout and its rules | [LAY](#315-board-layout-lay), [RUL](#316-design-rules-and-checks-rul) |
| 3D view of the board, and one outline shared with the housing | [MEC](#317-board-and-housing-together-mec) |
| Gerber, drill, placement and parts files | [FAB](#318-manufacturing-files-fab) |
| Wiring diagram | SCH-21, made from the connection list ([LST](#36-connection-list-lst)) |
| Cables and harnesses in 3D, and their drawings | [RTE](#34-routing-in-3d-rte), [HAR](#35-harnesses-and-their-drawings-har) |

## Contents

1. [Who it is for](#1-who-it-is-for)
2. [How this kind of software works](#2-how-this-kind-of-software-works)
3. [Capabilities, labelled](#3-capabilities-labelled)
4. [What we can build on, and what is missing](#4-what-we-can-build-on-and-what-is-missing)
5. [Architecture](#5-architecture)
6. [Implementation plan](#6-implementation-plan)
7. [Testing and budgets](#7-testing-and-budgets)
8. [Risks](#8-risks)
9. [Decisions](#9-decisions)
10. [Before work starts](#10-before-work-starts)
11. [Sources](#11-sources)

---

## 1. Who it is for

| | Person | What they need most | Served from |
|---|---|---|---|
| A | Puts a circuit board in a box: makers, product designers | The board in the assembly, holes and connectors that line up, a warning when the board changes | EL1 |
| B | Wires a machine, robot or vehicle: hobbyists, small shops, student teams | Wire lengths that are right the first time, a drawing to build the harness from, no swapped pins | EL2 to EL4 |
| C | Builds control panels: small automation shops | Schematic, wire numbers, terminal strips, rail and duct layout, parts list | EL5 to EL7 |
| D | Makes harnesses for others | Full-size boards, cut lists, exchange files | EL4, EL8 |
| E | Designs a circuit board and its housing together: makers, students, small product companies | Schematic, layout and housing that stay in step, and files a factory accepts | BD4 |

All of them are in the plan, and so are electricians and building planners, at the very end (EL10). Nobody comes first
because of who they are: the order follows what each step needs from the ones before it.

## 2. How this kind of software works

Electrical work around 3D CAD falls into six jobs. Most suites sell them separately, and the joins
between them are where the mistakes happen.

| Job | What it does | What goes wrong in practice |
|---|---|---|
| **Board design** | Circuit schematic, then parts and copper on the board, checked and sent out as Gerber files | The mechanical side sees the board late. Even inside one suite, the outline can be a copy that has to be pushed across, with one side locked |
| **Boards in the housing** | Brings a PCB into the assembly and sends the outline, holes and keep-outs back | The board is a dead STEP file: a new revision breaks every mate |
| **Routing** | Runs wires, cables and ribbons between connectors, through clips and ducts | Every connector must be prepared by hand first; library setup takes longer than the routing |
| **Harness documents** | Flattens the harness, with connector tables, cut lists and a full-size board to build on | The lengths come from someone's tape measure instead of the model |
| **Schematics** | Symbols, wires, numbers, cross references and reports | It lives in another program, and drifts away from the 3D model |
| **Panels** | Rails, ducts and devices on a mounting plate, wired and drilled | Needs a large parts library before the first panel can be drawn |

What this means for us:

1. **Preparing parts must be quick.** Downloaded STEP connectors have no idea where their pins are.
   Turning one into a usable part should take under a minute: pick the first pin, pick the last
   pin, type the count.
2. **Useful with no library at all.** A wire between two picked points has to work on day one.
3. **The table is a proper way in.** Many people have a spreadsheet of connections and will never draw
   a schematic. They should get the same harness and the same drawings.
4. **One outline, not two.** The board's outline, holes and connectors are what the housing and the board share. If
   each side keeps its own copy, they drift. This is where we can do better than what we have seen.
5. **A wrong board costs weeks.** A bad drawing can be printed again; a bad board has to be ordered again. The
   files are checked against the design before they leave the program.
6. **Changes are shown, never applied silently.** This is release rule 2 of PLAN.md §11.6, applied to
   wires: when a pin, a board or a length changes, the program lists what is different.

## 3. Capabilities, labelled

**Labels**

- **Must**: its step is not finished without it.
- **Should**: planned in the same step, and may follow in the next release.
- **Later**: planned, and done last. Most of these have steps of their own at the end.
- **No**: not possible for us to do honestly; the reason is given.

The rule for this plan, set on 22 December 2026: BrokenLiquid is for everyone, so **if we can build it, it is in the
plan**. The label says when, not whether.

Sizes are the usual ones (S: days to 2 weeks, M: 2 to 6 weeks, L: 1 to 3 months, XL: more). *Step* is
where it lands in [section 6](#6-implementation-plan). The IDs are for referring to them.

### 3.1 Boards in the assembly (PCB)

For boards made in any program. What only our own boards can do is in 3.17.

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| PCB-1 | Insert a board as one component: outline, thickness, holes and its parts, from the board file or STEP | Must | M | EL1 |
| PCB-2 | Reload when the board changes; mates to holes, connectors and faces stay, found by name (`J1`, `H3`) | Must | M | EL1 |
| PCB-3 | A list of what changed at a reload: moved, added, removed, outline different, and which mates are affected | Must | S | EL1 |
| PCB-4 | Send the outline, holes and cut-outs from the enclosure to the PCB program as DXF | Must | S | EL1 |
| PCB-5 | Simple boxes with heights for parts that have no 3D model | Must | S | EL1 |
| PCB-6 | Fit check: board parts against the enclosure, with a clearance distance, not only touching | Should | M | EL1 |
| PCB-7 | Keep-out and height-limit areas drawn in 3D and exported | Should | M | EL1 |
| PCB-8 | Cut-outs in the enclosure that follow the board's connectors (an in-context feature) | Should | M | EL1 |
| PCB-9 | Mounting bosses placed on the board's holes, using the existing Mounting Boss feature | Should | S | EL1 |
| PCB-10 | IDF 3.0 import and export, for PCB programs that offer nothing better | Should | M | EL1 |
| PCB-11 | Nets and pin names read from the board file, so its connectors know their signals | Should | S | EL3 |
| PCB-12 | IDX exchange: proposed changes that the other side accepts or rejects | Later | L | BD7 |
| PCB-13 | Copper, silkscreen and solder mask on boards from other programs, read from their Gerber files (our own boards have it: MEC-1) | Later | S | BD7 |
| PCB-14 | Flexible and rigid-flex boards: bend areas, stiffeners, shown flat and folded | Later | XL | BD6 |
| PCB-15 | Heat map of the board from the power each part gives off | Later | L | BD9 |
| PCB-16 | PCB layout and copper routing | *Moved* | - | 3.13 to 3.18 |

### 3.2 Connection points and electrical parts (CON)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| CON-1 | **Connection Point** feature in a part: place, direction, pin name, how far a wire runs straight | Must | M | EL2 |
| CON-2 | Rows and grids of points in one go: first pin, last pin, count, numbering pattern | Must | S | EL2 |
| CON-3 | Clip points: a wire passes through, with the largest bundle it holds | Must | S | EL2 |
| CON-4 | Works on imported STEP parts, and on a component without changing its file | Must | S | EL2 |
| CON-5 | Electrical data on a part: manufacturer, part number, pins with names and signals, mating part, terminals | Must | S | EL3 |
| CON-6 | Generated parts: pin headers, ring and spade terminals, ferrules, cable ties, P-clips, cable glands, grommets | Should | M | EL2 |
| CON-7 | "Find pins": suggests the points from repeated round or square faces | Should | M | EL2 |
| CON-8 | Mating pairs: put a plug on its socket, and its mates and pins come along | Should | S | EL3 |
| CON-9 | A folder-based library with search, that a team can share or keep in git | Should | M | EL3 |
| CON-10 | Backshells, seals and cavity plugs as accessories that follow their connector into the BOM | Later | S | EL4 |
| CON-11 | Prices and stock from parts suppliers, optional, with your own account key; everything works without it | Later | M | BD7 |

### 3.3 Wires and cables (WIR)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| WIR-1 | Wire types: size in mm² or AWG, outside diameter, colour (also two-colour), smallest bend radius | Must | S | EL2 |
| WIR-2 | Cable types: cores with colours and numbers, shield, jacket diameter | Must | S | EL2 |
| WIR-3 | A starter table of common hook-up wire and multicore cable, editable, as CSV | Must | S | EL2 |
| WIR-4 | Twisted pairs, shields and drain wires as part of a cable | Should | S | EL3 |
| WIR-5 | Colour rules: a preset or your own table gives a colour to each kind of circuit | Should | S | EL3 |
| WIR-6 | Ribbon and flat flexible cables, with folds | Should | L | EL8 |
| WIR-7 | Sleeving, tape, heat-shrink and conduit over part of a route, adding to its diameter and the BOM | Should | M | EL4 |
| WIR-8 | Bought cables with moulded ends and a fixed length, checked against the route | Should | S | EL3 |
| WIR-9 | Fibre, coax and hoses as other kinds of "cable" | Later | S | EL8 |
| WIR-10 | Braid over a bundle, and shields connected at one end or both | Should | S | EL8 |

### 3.4 Routing in 3D (RTE)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| RTE-1 | Route between two points, leaving each one straight and then following a smooth curve | Must | L | EL2 |
| RTE-2 | Through clips and free points that can be dragged; insert, delete and reorder them | Must | M | EL2 |
| RTE-3 | Straight runs with bends of a given radius, as well as smooth curves | Must | M | EL2 |
| RTE-4 | Length: along the curve, plus an allowance at each end, plus slack in percent, rounded up | Must | S | EL2 |
| RTE-5 | Bend radius check, shown on the route where it is too tight | Must | S | EL2 |
| RTE-6 | Routes follow when components move, and say so when they cannot | Must | M | EL2 |
| RTE-7 | Branches: several wires share a trunk and split off, and the trunk's diameter follows from what is in it | Must | L | EL3 |
| RTE-8 | Splices and junctions along a route | Must | M | EL3 |
| RTE-9 | Clash check of routes against parts, through the existing interference check | Should | S | EL2 |
| RTE-10 | Automatic routing along paths you lay out once (clips, ducts, guide lines), shortest way first | Should | M | EL3 |
| RTE-11 | Cables in a motion study: is the cable long enough, and bent too tightly, at any point of the movement | Should | M | EL4 |
| RTE-12 | Keeping apart: power and signal wires take different paths | Should | M | EL6 |
| RTE-13 | Duct and conduit fill, in percent of the cross-section | Should | S | EL7 |
| RTE-14 | Cable trays, trunking and conduit as routed parts | Later | L | EL8 |
| RTE-15 | Sag of a loose cable of known length under gravity | Later | M | EL8 |
| RTE-16 | Automatic routing through open space, around obstacles, without guides | Later | XL | EL8 |
| RTE-17 | Cable chains for moving machines: size, links and bend radius from what runs through them | Should | M | EL8 |

### 3.5 Harnesses and their drawings (HAR)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| HAR-1 | A harness as one item in the assembly and the BOM, with its own parts list | Must | M | EL3 |
| HAR-2 | Flattened harness: every branch laid out flat, still linked to the 3D route | Must | L | EL4 |
| HAR-3 | Two styles: to full size, or a compact diagram with the true lengths written on it | Must | M | EL4 |
| HAR-4 | Tidy up by dragging: turn and move branches; the arrangement survives changes | Must | M | EL4 |
| HAR-5 | Connector tables: pin, wire, colour, size, signal, where the other end goes | Must | S | EL4 |
| HAR-6 | Cut list: each wire with its number, type, colour, cut length and both ends | Must | S | EL4 |
| HAR-7 | Length dimensions between branches, connectors, clips and splices | Must | S | EL4 |
| HAR-8 | Balloons, and a parts list with wire counted by length | Must | S | EL4 |
| HAR-9 | Full-size board to build on, split over A4 or Letter pages with marks to line them up | Should | S | EL4 |
| HAR-10 | Connector faces drawn as seen from the wire side or the mating side, and labelled so | Should | M | EL4 |
| HAR-11 | Printed labels: wire numbers and connector names as CSV and as a sheet of labels | Should | S | EL6 |
| HAR-12 | One-click harness drawing, in the way Auto Drawing works for parts | Should | M | EL4 |
| HAR-13 | Harness variants through configurations | Later | M | EL8 |
| HAR-14 | Test table: which pins should show continuity | Later | S | EL6 |
| HAR-15 | Files for cutting and crimping machines | Later | M | EL8 |
| HAR-16 | Weight and cost of a harness, from its parts and wire lengths | Should | S | EL8 |
| HAR-17 | The building board as a real object: pegs, forks and connector holders to print or drill, placed from the flat layout | Later | M | EL8 |
| HAR-18 | **Read back and compare**: the harness is rebuilt from its printed tables alone and compared with the model | Must | S | EL4 |

### 3.6 Connection list (LST)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| LST-1 | An editable table: from device and pin, to device and pin, wire, colour, number, signal | Must | M | EL3 |
| LST-2 | CSV and clipboard in and out, with a column-matching step | Must | S | EL3 |
| LST-3 | Pick a row to light up the wire in 3D, and the other way round | Must | S | EL3 |
| LST-4 | Unrouted wires shown as straight lines, so what is left to do is visible | Must | S | EL3 |
| LST-5 | **Signal check between boards**: warns when a wire joins a supply on one board to ground on the other | Should | S | EL3 |
| LST-6 | Read and write a plain-text harness description that is easy to compare in version control | Should | S | EL3 |

### 3.7 Schematics (SCH)

Two kinds of schematic share one editor. Rows marked BD1 are that editor. The rest here is for machines and
control panels; what circuit boards need on top is in [3.13](#313-circuit-schematics-cir).

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| SCH-1 | Pages with a border and title block, using the sheet sizes and templates drawings have | Must | M | BD1 |
| SCH-2 | Place symbols; draw wires that snap to pins, turn square corners and stay attached when things move | Must | L | BD1 |
| SCH-3 | A symbol library in IEC and ANSI style: the same device, drawn either way | Must | L | EL5 |
| SCH-4 | Symbol editor: draw it, add pins and text fields; start from DXF or SVG | Must | M | BD1 |
| SCH-5 | Device tags by rule (`K1`, `-K1`, `=A1+C2-K1`), unique, renumbered on request | Must | M | EL5 |
| SCH-6 | Wire numbers by rule: in order, by page and column, or by net. Numbers can be locked | Must | M | EL5 |
| SCH-7 | Signals that continue on another page, with a link that jumps there | Must | S | BD1 |
| SCH-8 | One device drawn in several places (a relay's coil and contacts), with cross references that update | Must | M | EL5 |
| SCH-9 | Copy a circuit within or between projects, with new tags and numbers | Must | S | BD1 |
| SCH-10 | PDF with working links and bookmarks; SVG, DXF and PNG; printing | Must | S | BD1 |
| SCH-11 | Multi-wire lines (three phases in one go), ladder layouts with line numbers | Should | M | EL5 |
| SCH-12 | Cables drawn across wires, with their cores assigned | Should | S | EL6 |
| SCH-13 | Block and one-line diagrams that open into the detailed pages | Should | M | EL6 |
| SCH-14 | Saved circuits with values to fill in ("motor starter, 4 kW") | Should | M | EL6 |
| SCH-15 | Revisions: what changed between two versions, marked on the page | Should | M | EL9 |
| SCH-16 | Pneumatic and hydraulic symbols, and P&ID, on the same editor | Later | L | EL9 |
| SCH-17 | Texts in several languages | Later | M | EL9 |
| SCH-18 | Options and variants of a machine in one project | Later | L | EL9 |
| SCH-19 | Circuit simulation: steady state, frequency and over time, with our own solver | Later | XL | BD9 |
| SCH-20 | Several people in one project at the same moment | *Moved* | - | Not only an electrical question: track T9 of LONG_TERM.md. SCH-22 covers working in turns |
| SCH-21 | **Wiring diagram**: boards, connectors and devices as boxes with their pins, and the wires between them in their colours; made from the connection list, tidied up by dragging | Must | M | EL4 |
| SCH-22 | Two versions of a schematic or a board compared side by side, and merged change by change | Should | L | EL9 |

### 3.8 Schematic and 3D together (LNK)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| LNK-1 | A device in the schematic is linked to its component in the assembly | Must | M | EL6 |
| LNK-2 | Select in one, and it lights up in the other | Must | S | EL6 |
| LNK-3 | "Still to place": devices with no component, and components with no device | Must | S | EL6 |
| LNK-4 | Route everything the schematic connects, along the prepared paths | Must | M | EL6 |
| LNK-5 | True lengths come back to the wire list and the schematic | Must | S | EL6 |
| LNK-6 | One BOM for mechanical and electrical parts, or one each | Must | S | EL6 |

### 3.9 Terminals and controllers (TRM)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| TRM-1 | Terminal strips: terminals from the schematic collected in order, with inside and outside wires | Should | M | EL6 |
| TRM-2 | Terminal strip drawing and table | Should | M | EL6 |
| TRM-3 | Bridges, end plates and markers, counted in the BOM | Should | S | EL7 |
| TRM-4 | Controller inputs and outputs from a table: address, name, description, channel | Should | M | EL6 |
| TRM-5 | Draw the pages for a controller card from that table | Later | M | EL6 |
| TRM-6 | Exchange with controller programming tools | Later | L | EL9 |

### 3.10 Control panels (PNL)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| PNL-1 | Rails and wire duct: pick a size, drag the length | Should | M | EL7 |
| PNL-2 | Devices snap onto a rail and sit side by side, with spacing | Should | M | EL7 |
| PNL-3 | Generated placeholder devices from width, height, depth and pole count | Should | S | EL7 |
| PNL-4 | Drilling and cut-outs for the plate and door, as holes in the part, on a drawing and as DXF | Should | M | EL7 |
| PNL-5 | Wires routed through the ducts, with fill and lengths | Should | M | EL7 |
| PNL-6 | Clearance areas round devices, checked | Should | S | EL7 |
| PNL-7 | Panel drawing with device tags and a legend | Should | S | EL7 |
| PNL-8 | Enclosures as parametric parts: box, door, mounting plate, gland plate | Later | M | EL7 |
| PNL-9 | Heat estimate: the sum of the losses against the enclosure's surface | Later | S | EL7 |
| PNL-10 | Copper busbars with bends and holes | Later | M | EL9 |
| PNL-11 | Files for panel drilling and wire-making machines | Later | M | EL9 |
| PNL-12 | Nameplates and device labels to engrave or print | Should | S | EL9 |

### 3.11 Checks and calculators (CHK)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| CHK-1 | Connections: unconnected pins, wires with one end, two wires in one pin, duplicate tags and numbers | Must | M | EL3, EL5 |
| CHK-2 | Fit: wire too thick for its terminal, bundle too thick for its clip, bend too tight | Must | S | EL3 |
| CHK-3 | One list for all of it, next to Rebuild Issues, with "go to" and a reason to ignore one | Must | S | EL3 |
| CHK-4 | Signals: two supplies joined, an input nothing drives | Should | M | EL6 |
| CHK-5 | Voltage drop from length, size and current | Should | S | EL6 |
| CHK-6 | Current limits per wire size from a table the user supplies | Later | S | EL6 |
| CHK-7 | Arc flash studies, and proving that protection devices work together in a fault | **No** | - | People rely on these with their lives, and we cannot check our own answers. CHK-9 does the simple part |
| CHK-8 | "Complies with standard X" | **No** | - | Only a test house can say that. We give presets and checks |
| CHK-9 | Fuse or breaker against the wire it protects, from tables the user supplies, with the reasoning shown | Should | S | EL9 |
| CHK-10 | Load list: current per supply and per phase, and what is left | Should | S | EL9 |
| CHK-11 | Small calculators: voltage divider, LED resistor, wire size, battery life | Later | S | EL9 |

### 3.12 Files, scripting and reports (EXC)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| EXC-1 | Reports as tables on a page and as CSV: parts, wires, cables, terminals, connectors, devices | Must | M | EL3 to EL6 |
| EXC-2 | Python for all of it, `blcli` for reports and exports, and the assistant tools (`inspect` shows wires and nets) | Must | M | Every step |
| EXC-3 | STEP export with harnesses as solids or as centre lines | Must | S | EL2 |
| EXC-4 | Netlists read from schematics made in PCB programs | Should | S | EL3 |
| EXC-5 | VEC, the vehicle industry's open harness format (and KBL, the older one) | Later | L | EL8 |
| EXC-6 | STEP AP242 edition 4 with wire harness data | Later | XL | EL8 |
| EXC-7 | Closed, undocumented project files of other programs | **No** | - | No description to work from. Documented formats are in: EXC-8, EXC-9, EXC-10 |
| EXC-8 | Circuit boards and schematics saved in the documented text format of the widely used open-source PCB program, opened as editable designs | Should | L | BD4 |
| EXC-9 | Boards, schematics and libraries of a widely used older PCB program, whose XML format is documented | Should | L | BD7 |
| EXC-10 | Boards read from IPC-2581 and ODB++, for programs whose own files are closed | Later | L | BD7 |

### 3.13 Circuit schematics (CIR)

On top of the shared editor (the BD1 rows of 3.7).

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| CIR-1 | Parts with a reference, a value and a part number (`R1`, `10k`), numbered and renumbered by rule | Must | M | BD1 |
| CIR-2 | Nets with names: labels, supply and ground symbols, "not connected" marks | Must | M | BD1 |
| CIR-3 | Parts drawn in several pieces: four gates, or a controller split by function | Must | S | BD1 |
| CIR-4 | Buses: a group of signals drawn as one line | Should | S | BD1 |
| CIR-5 | Electrical check: two outputs joined, a supply pin nothing feeds, an open input, a net with one pin | Must | M | BD1 |
| CIR-6 | Blocks that open into a page of their own, and can be used several times | Should | L | BD1 |
| CIR-7 | Net classes (supply, signal, fast) set in the schematic and obeyed by the layout | Must | S | BD3 |
| CIR-8 | Parts list with values, makers' numbers, alternatives and "do not fit" | Must | S | BD1 |
| CIR-9 | Variants: the same board with different parts fitted | Later | M | BD6 |
| CIR-10 | Curves of a simulation: cursors, measurements, sums, saved with the design | Later | M | BD9 |
| CIR-11 | Part models read in the usual text form that chip makers publish | Later | M | BD9 |
| CIR-12 | Sweeps and tolerances: what happens when every resistor is 5% off | Later | M | BD9 |
| CIR-13 | A controller's pin list written as a code header or CSV, for its firmware | Later | S | BD6 |
| CIR-14 | Test points, and a list of nets that have none | Should | S | BD6 |

### 3.14 Components and their library (LIB)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| LIB-1 | A **component** ties symbol, footprint, 3D body and pin numbers together, and is picked as one thing | Must | M | BD2 |
| LIB-2 | Symbols for chips from a pasted pin table, arranged by side | Must | S | BD2 |
| LIB-3 | Footprint editor: pads of any shape, holes and slots, mask and paste openings, outline, pin 1 mark | Must | L | BD2 |
| LIB-4 | Footprints worked out from package dimensions: chip parts, small-outline, quad, no-lead and ball-grid packages, headers | Must | M | BD2 |
| LIB-5 | The 3D body made from the same dimensions | Must | M | BD2 |
| LIB-6 | **Your own 3D part as the body**: any BrokenLiquid part or STEP file, set on its footprint by picking two pins | Must | M | BD2 |
| LIB-7 | **Footprint from a 3D part**: pick the pins on the model, and pads of the right size and spacing appear | Should | M | BD2 |
| LIB-8 | A starter library of our own: about 100 common parts, each with symbol, footprint and body | Must | L | BD2 |
| LIB-9 | Library check: pins without pads, overlapping pads, no pin 1 mark, body not over its footprint | Should | S | BD2 |
| LIB-10 | Symbols and footprints read from the open text format that many part makers offer for download | Should | M | BD2 |
| LIB-11 | Designs keep their own copy of a component; "Update from library" lists what would change | Must | S | BD2 |
| LIB-12 | Your own parts table (CSV or a database file) behind the library: stock number, price, approved or not | Should | M | BD7 |
| LIB-13 | More generated parts: coils, crystals, switches, displays, terminal blocks, card slots | Should | M | BD6 |

### 3.15 Board layout (LAY)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| LAY-1 | Outline, holes and cut-outs are an ordinary sketch, with dimensions, relations and links to the housing | Must | M | BD3 |
| LAY-2 | Layers: one to eight of copper with their thicknesses, solder mask, silkscreen and paste | Must | M | BD3 |
| LAY-3 | Update from schematic: new, removed and changed parts and nets are listed, then applied | Must | M | BD3 |
| LAY-4 | Placing parts: move, turn, put on the other side, align, lock; open connections as thin lines | Must | M | BD3 |
| LAY-5 | Tracks drawn by hand, at 45 degrees, any angle or as arcs, that stop at the allowed distance | Must | L | BD3 |
| LAY-6 | Vias through the whole board, placed while drawing a track | Must | S | BD3 |
| LAY-7 | Copper areas that fill round everything else, with spokes to pads and loose islands removed | Must | L | BD3 |
| LAY-8 | Keep-out and height-limit areas, the same ones the 3D model shows | Must | S | BD3 |
| LAY-9 | Texts, logos and marks on silkscreen and copper | Must | S | BD3 |
| LAY-10 | Select in the schematic, the layout or 3D, and it lights up in the other two | Must | S | BD3 |
| LAY-11 | A track finds its own way round what is in front of it | Should | L | BD5 |
| LAY-12 | **Push and shove**: tracks and vias move aside for the one being drawn, and spring back | Should | XL | BD5 |
| LAY-13 | Pairs of tracks routed together (USB, Ethernet) | Should | L | BD5 |
| LAY-14 | Tracks brought to equal length with meanders | Should | M | BD5 |
| LAY-15 | Finishing touches: rows of vias along an edge, teardrops, short escapes from dense chips | Should | M | BD5 |
| LAY-16 | Changes made on the board go back to the schematic: new numbers, swapped pins | Should | M | BD5 |
| LAY-17 | Several boards on one panel, with break-off tabs or V-cuts | Should | M | BD6 |
| LAY-18 | Vias between some of the layers only | Later | M | BD6 |
| LAY-19 | Laying out one channel and repeating it for the others | Later | L | BD6 |
| LAY-20 | Autorouter | Later | XL | BD8 |
| LAY-21 | Track impedance and signal delay from the layer thicknesses | Later | L | BD6 |
| LAY-22 | Special copper: hatched areas, coils and antenna shapes from any sketch, plated edges and half-holes | Should | M | BD6 |
| LAY-23 | A first placement made automatically, to be improved by hand | Later | L | BD8 |
| LAY-24 | Voltage drop and crowded current in copper areas, as a colour map | Later | L | BD9 |
| LAY-25 | Filled, capped and back-drilled holes, and vias in pads | Later | S | BD6 |
| LAY-26 | Marks for making the board: alignment marks, tooling holes, dimensions, tables of layers and drills | Should | S | BD4 |

### 3.16 Design rules and checks (RUL)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| RUL-1 | Rules for distances, track widths, vias, holes and board edges, by net class and by layer | Must | M | BD3 |
| RUL-2 | Rule sets for board factories as text files, each with its source and date | Must | S | BD3 |
| RUL-3 | Checked while you draw and move, not only afterwards | Must | L | BD3 |
| RUL-4 | Full check: shorts, distances, open nets, holes and the copper round them, edges, thin mask, print on pads, parts that overlap | Must | L | BD3 |
| RUL-5 | Schematic and board compared: the same parts, the same nets | Must | S | BD3 |
| RUL-6 | 3D check: parts against each other and against the housing, with a clearance | Must | S | BD4 |
| RUL-7 | Rules of your own with conditions ("nets starting with `HV`: 3 mm from everything") | Should | M | BD5 |
| RUL-8 | Track width from current and temperature rise, with the formula and its source shown | Should | S | BD5 |
| RUL-9 | Distance along the surface, round slots, for mains voltage | Later | L | BD6 |
| RUL-10 | Advice for making and assembling: sharp copper corners, slivers, uneven copper, parts too close to solder or to the edge | Should | M | BD6 |

### 3.17 Board and housing together (MEC)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| MEC-1 | The board in 3D, live: shape, copper, solder mask, silkscreen and parts | Must | L | BD4 |
| MEC-2 | Our own board goes into an assembly like any part, with mates to its holes and connectors | Must | S | BD4 |
| MEC-3 | The outline and holes follow the housing, or the housing follows them; no push or export step | Must | M | BD4 |
| MEC-4 | **Both at once**: the outline follows the housing's walls *and* the housing's cut-outs follow the connectors. BrokenLiquid refuses this today (section 4) | Must | L | BD0 |
| MEC-5 | Move a connector in 3D, and it moves in the layout | Should | M | BD4 |
| MEC-6 | The layout shows the housing behind the board: walls, bosses, ribs and how much height there is | Should | M | BD4 |
| MEC-7 | STEP, GLB and STL of the finished board, with or without its copper | Must | S | BD4 |
| MEC-8 | The pins of the board's connectors are connection points for cables, signal names included | Must | S | EL3 |
| MEC-9 | **A housing from the board**: base, lid, bosses and openings in one click, as ordinary features to edit | Should | M | BD4 |
| MEC-10 | Generated parts round a board: heat sinks, spacers, light guides, battery holders | Should | M | BD6 |
| MEC-11 | Tools made from the board: solder stencil with its frame, assembly jig, test jig with probe holes | Later | M | BD6 |

### 3.18 Manufacturing files (FAB)

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| FAB-1 | Gerber files for every layer, following the current specification (with its X2 layer and net data) | Must | M | BD4 |
| FAB-2 | Drill files for plated and unplated holes and slots | Must | S | BD4 |
| FAB-3 | Gerber job file: layers, thicknesses, finish | Should | S | BD4 |
| FAB-4 | Placement file for assembly machines, for both sides | Must | S | BD4 |
| FAB-5 | Parts list with the columns assembly houses ask for | Must | S | BD4 |
| FAB-6 | **Read back and compare**: the files are read again and compared with the design before the export says "done" | Must | M | BD4 |
| FAB-7 | A viewer for Gerber and drill files from any program | Should | S | BD4 |
| FAB-8 | One button: checks, files, one ZIP, and a page that says what is in it and with which settings | Must | S | BD4 |
| FAB-9 | Netlist for testing the bare board (IPC-D-356) | Should | S | BD4 |
| FAB-10 | Assembly and fabrication drawings on a sheet, like any other drawing | Should | M | BD4 |
| FAB-11 | Home-made boards: toolpaths for milling the gaps, and true-size prints for etching | Later | M | BD6 |
| FAB-12 | IPC-2581 and ODB++, which put everything in one file | Later | L | BD7 |
| FAB-13 | Paying for boards from inside the program | **No** | - | Needs a contract with each factory. FAB-15 takes you to the order page |
| FAB-14 | Assembly guide as a web page that works offline: pick a part, see where it goes, tick it off | Should | M | BD6 |
| FAB-15 | One click to a factory's order page, with the ZIP ready to drop in; nothing is sent by us | Later | S | BD7 |

### 3.19 Buildings (BLD)

The page editor, symbols and wire tables already exist by this point. Floor plans come in as a background; drawing the
building itself stays with track T10.

| ID | Capability | Label | Size | Step |
|---|---|---|---|---|
| BLD-1 | A floor plan behind the page, to scale, from DXF, PDF or a picture | Later | M | EL10 |
| BLD-2 | Sockets, lights, switches and data points as symbols, each on a circuit | Later | M | EL10 |
| BLD-3 | Distribution board table and one-line diagram, made from those circuits | Later | M | EL10 |
| BLD-4 | Cable length and voltage drop for each circuit | Later | S | EL10 |
| BLD-5 | Conduit and tray, on the plan and in 3D | Later | L | EL10 |
| BLD-6 | Quantities: cable, conduit, boxes, devices | Later | S | EL10 |
| BLD-7 | Light level in a room from the lamp makers' data files | Later | M | EL10 |

**Totals:** 241 rows: 99 Must, 83 Should and 53 Later are planned (235), 4 are No, and 2 moved elsewhere.

### 3.20 What stays out, and why

Everything we can build is in. What is left out is what we could not do honestly:

| Left out | Why |
|---|---|
| Certificates and safety studies (CHK-7, CHK-8) | Wrong answers can kill, and only a qualified person or a test house can stand behind them |
| Closed file formats (EXC-7), paying inside the program (FAB-13) | They need a document or a contract that only another company can give |
| Fields: antennas, interference, very fast signals | A simulation question. Track T1 lists electromagnetics as research |
| Power networks, and the inside of chips | Other trades with their own mathematics. They share nothing with a 3D model |

## 4. What we can build on, and what is missing

Checked against the source on 22 December 2026.

| Need | There today | Missing |
|---|---|---|
| Boards | Gerber outlines and drill files into a sketch (`src/doc/Board.cpp`); STEP with colours and names | A board as one component that reloads. **Imported faces are named by their place in the shape**, so a changed STEP file can move a mate to the wrong face without anyone noticing: a board needs names of its own |
| Connector pins | Coordinate system features, points, axes; face and edge naming | A connection point feature, and mates to one |
| Route shapes | Pipe along a path, sweeps, curves; the kernel's length and curvature functions | **No 3D sketch.** Routes get their own path editor, which a 3D sketch can use later |
| Routes that follow components | Editing in context (ADR 0015), with links that can be frozen or broken | Links to connection points, and to parts *inside* a sub-assembly: a link names one component of the assembly today |
| Wires in the BOM | One item per file and configuration, with a whole-number quantity (`Bom.h`) | Items counted by length, and items that have no file |
| Harness drawings | Sheets, tables, balloons, notes, PDF, DXF and SVG; dimensions that stay attached | A view that shows a layout instead of a projection |
| Schematic pages | Sheet formats, title-block fields, layers, the painter and all exports (`Display.h`, `Output.h`) | The editor itself. `SheetView` is tied to drawings: its zoom, pan, pages and painting have to move into a shared base first |
| Generated parts | Screws, nuts and bearings from tables (`StandardParts.h`) | The same for headers, terminals, rails and ducts |
| Another document type | Part, assembly and drawing, as a fixed list used in 27 places in seven files | The document-type registry that ADR 0009 describes is not in the code yet |
| Add-ons | The files keep data of add-ons that are missing | The add-on host itself |
| Moving cables | Motion studies that record every component's position | Nothing else: the check can read the recording |
| Outline and housing that shape each other | Editing in context, sources updated before what depends on them | **Refused today as a circular reference.** The test compares whole files (`dependsOn` in `src/assembly/Context.cpp`), so a housing that shapes the board can take nothing back from it. It has to compare features: walls, then outline, then cut-outs is not a circle |
| Gerber files | Reading a board outline and drill files (`Board.cpp`) | Writing any of it, and reading pads, areas and the other layers |
| Copper geometry | Sketch curves, offsets and regions, made for tens or hundreds of curves | Joining, subtracting and growing many thousands of shapes, exactly and quickly |
| Drawing a large board | `SheetView` paints a page into a picture on the processor, and repaints it as it is zoomed | A view on the graphics card, for tens of thousands of tracks and pads |
| Parts of a board in 3D | Components of the same file share one built part | A document other than a part or an assembly that can be a component |

Five of these help beyond electrical work: BOM items by length (tube, profiles, tape), mates to
coordinate systems and points, the shared sheet view and its faster drawing (2D drafting, track T4), and
links in context that may go both ways between two parts.

## 5. Architecture

### 5.1 One list, several views

```
                       ┌────────────────────────────┐
   Connection table ◄──►                            ◄──► Schematic pages
                       │   Electrical project       │
   CSV, text, Python ◄─►   devices · pins · wires   ◄──► Reports, labels
                       │   cables · signals         │
                       └──────┬───────────────▲─────┘
                 what to route │               │ true lengths
                       ┌──────▼───────────────┴─────┐
                       │   Harness part             │──► Flattened drawing,
                       │   path · branches · sizes  │    cut list, BOM
                       └──────┬───────────────▲─────┘
                    a component│               │ where the pins are
                       ┌──────▼───────────────┴─────┐
                       │   Assembly                 │
                       │   connectors · boards      │
                       └────────────────────────────┘
```

A board design of our own (`.blpcb`, section 5.8) comes into this picture twice: as a component in the assembly, and as
a device in the electrical project.

Each fact has one home:

| Fact | Home |
|---|---|
| A circuit board: its circuit, parts, copper **and outline** | The board design (`.blpcb`) |
| What connects to what *between* boards and devices; tags, numbers, colours, wire types | The electrical project (`.blelec`) |
| Where a wire runs, and so how long it is | The harness, a part file in the assembly |
| Where the pins of a connector are | The connector's own part file |
| Which component is which device | The electrical project |

### 5.2 The electrical project: a new document, `.blelec`

- The same container as the other files (ADR 0008): a ZIP with JSON, or plain text for version control.
- **It works with no pages at all.** A project can be nothing but a connection table. Adding schematic
  pages later adds views of the same devices and wires.
- It points to its assembly by path and file id, as drawings do. The assembly knows nothing about it.
- A circuit board is one device in it. The device's pins are the pins of the board's connectors, with their
  signal names, read from the `.blpcb`. That is what makes the check between boards (LST-5) work without typing.
- The symbols and wire types it uses are copied into it, so it looks the same on another computer and
  after a library changes. "Update from library" is a command, never automatic.

```
Device      id, tag, part number, location, component (path of ids), pins
Pin         id, name, signal, kind (power, ground, input, output, passive, ...)
Wire        id, number, from pin, to pin, type, colour, locked
Cable       id, tag, type, cores (each a wire)
Splice      id, wires
Signal      worked out from pins and wires; keeps its name when it has one
Harness     id, name, wires, harness part file
Page        placed symbols, wire lines, page links, texts, tables
```

Wires are stored; signals are worked out from them. On a schematic page, a drawn line belongs to a
wire: moving the line never changes the connection, and deleting it asks when the wire is routed.

### 5.3 The harness: a part made in place

A harness is an ordinary `.blpart` with one new feature, **Route**. The other choice is an object that
only the assembly knows, like an exploded view.

A part wins because everything that works on components then works on harnesses unchanged: section
views, interference, STEP and GLB export, colours, hide and show, drawings, the BOM, the viewer. It
also opens by itself: like any part made in context (ADR 0015), it keeps the last known pin positions
and its own copy of the wires it carries, and shows when either is out of date.

**The Route feature** holds a graph: nodes (connection point, clip, junction, splice, free point) and
the segments between them, each smooth or straight with bends, with the wires that run through it.

- *Shape.* Each segment is a curve that leaves its ends in the given direction. Smooth segments are the
  gentlest curve through their points; straight ones get arcs of the bend radius. The solid is a tube.
  Drawing every wire in a bundle as its own solid is an option for pictures, off by default.
- *Diameter.* For small bundles, by packing the circles; for large ones, from the area of all wires times
  a filling factor. Published methods differ, so the factor is a setting that we check against measured
  bundles.
- *Bend radius.* A multiple of the diameter, set per wire or cable type. Published advice for fixed wiring
  ranges from about 4 to 10 times. We would start at 6 for fixed and 10 for moving cables, and say
  where the number comes from.
- *Naming.* Segments and ends get stable names (ADR 0003), so dimensions on the harness survive an edit.

### 5.4 Connection points

A new part feature, close to the coordinate system: origin, direction out of the connector, which way is
up, a straight length, and one or more pins. Clips use the same feature with two directions. Mates and
in-context links accept it as a target, which fixes the reference problem for downloaded parts: the
points stay where they were put, even when the STEP file behind them is replaced.

For a component whose file should not change (a supplier's part, a read-only library), the points can
sit in a small file beside it.

### 5.5 Boards

A **Board** feature reads a board and names everything by what it is: `top`, `bottom`, `outline.4`,
`H3`, `J1`. A reload matches by those names.

| Source | Gives | Order |
|---|---|---|
| The board file of the widely used open-source PCB program (documented text format) | Outline, thickness, holes, part positions and names, nets on every pad | First |
| STEP from any PCB program | Exact shapes, names if the exporter wrote them | First, together with the above |
| Gerber and drill files | Outline and holes | There today; feeds the same feature |
| IDF 3.0 (1996, two text files) | Outline, holes, keep-outs, part positions and heights | Second |
| IDX (XML messages; version 6 of its schema came out in December 2025) | Changes that are proposed and answered | BD7 |

These are for boards made elsewhere. We build the 3D board from the board file ourselves, so no other program has to be
installed. We never write to the user's board file: the outline goes back as DXF. Our own boards use the same Board
feature, and need none of this.

### 5.6 The flattened harness

The route is a graph, nearly always a tree. Flattening walks it from a chosen trunk and lays the
branches out in the plane, each segment at its true length (or shortened, with the length written on
it). Angles start from the 3D directions, then branches are spread until nothing overlaps. What the user
drags is stored per branch, so it survives a change of length. A loop is cut at one place and marked.

In a drawing this is a new kind of view, *Harness*, beside Model, Section and Detail. Its lines carry the
names of the segments they show, so dimensions and balloons attach as they do to parts today.

### 5.7 Schematic pages

- `SheetView` is split: a shared canvas (pages, zoom, pan, painting, selection) with drawings and
  schematics on top. Track T4 (2D drafting) and P&ID (step R4) would use the same canvas.
- Wires are square-cornered lines on a grid, attached to pins. Moving a symbol re-routes its wires
  with a path search of our own round the symbols.
- A symbol is a small JSON file: lines, arcs and texts, pins with a place and direction, and one drawing
  per style (IEC, ANSI). The sheet painter draws it, so every export works at once.
- **We draw our own symbols**, about 150 to begin with, each in both styles. The official IEC symbol
  database is a paid subscription, and reproducing from it needs written permission. Existing free
  collections come with conditions on redistribution. Drawing them is a few weeks of work and leaves no
  questions.

### 5.8 The board design: a new document, `.blpcb`

One file holds the circuit schematic, the layout and the components used. They change together, and they are sent to
someone as one thing. It is its own file, and not part of `.blelec`, because the same board goes into several
products and gets its own revisions.

```
Component   reference, value, part number, symbol, footprint, 3D body, pin-to-pad table
Net         id, name, class; worked out from the schematic
Outline     a sketch: edge, holes, cut-outs; may be linked to the housing
Stack       layers with material and thickness
Placement   component, position, angle, side, locked
Copper      tracks, vias, areas; each belongs to a net
Rules       distances, widths and sizes by class and layer
```

**The outline is a BrokenLiquid sketch.** It has dimensions and relations, and it can follow the housing like any sketch
made in context (ADR 0015). The layout draws that same sketch and edits it. There is no second copy, so there is
nothing to push, and neither side is locked.

**The board is a component.** An assembly accepts a `.blpcb` where it accepts a part. What it shows is the Board feature
of 5.5, fed from the design and not from a file: board, holes, copper as an option, and one shared body for all parts
of the same kind. Dragging a connector in 3D changes its placement in the layout.

**Out, then back.** Housing walls shape the outline, and connectors shape the housing's openings. For this the links in
context have to be ordered by feature and not by file. This is a change to a central part of the program, and it is
useful for any two parts that fit each other.

**The layout follows when it is asked to.** An edit of the circuit changes nothing on the board. The status bar says how many
differences there are, and Update from Schematic lists them, each with a box:

| Difference | What an update does |
|---|---|
| A new component | puts it beside the board, next to those it is drawn with |
| One that is gone | takes it off, with its tracks kept or taken; a locked one stays unless its own line is ticked |
| Another footprint | keeps place, side and angle; a track goes on to the pad with the same number, if there is room |
| Another value or reference | writes it on the board; numbering again moves nothing |
| Pins on another net | gives them that net, and to the copper that touches them |
| A net with another name | gives it that name, and the class that goes with it |
| Copper that joins pins of several nets, or whose net is gone | leaves it as it is and keeps it on the list until somebody decides |

Compare with Schematic shows the same list and changes nothing. The full check and the export ask it too.

**Names join, and nothing joins in silence.** A net gets its name from what stands on its wires and pins:

| On the page | Looks like | Joins |
|---|---|---|
| Label for all pages | a flag at the end of a wire, or on a pole above one that goes on | everything of its name, on all pages of the circuit or of the block it is in |
| Label for one page | the plain name along the wire | everything of its name on that page |
| Supply or ground symbol | the symbol with its name | everything of its name in the whole design, blocks too |
| Port of a block | a flag with a point at both ends | the pin of the block's box |

A label for one page keeps to itself even where other pages have labels of the same name for all pages. On one page,
though, one name is always one net: a label for all pages beside it takes it along. A net named for one page alone is
called by that page, `Page 1/SDA`. When a net has several names, one wins and the others are told as a problem: a
supply wins over a label, a name outside a block over one inside, one for all pages over one for its page alone, and
then the first in the alphabet.

A net keeps its id whatever it is called, so its copper, its class and the places of its parts stay. Every tool says
what it would join or part before the click, and Rename Net lists every place first.

A bus is a thick line with a name that stands for several signals. We write it our own way:

| Name | Signals, in this order |
|---|---|
| `D[0..7]` | D0, D1, ... D7 |
| `D[7..0]` | D7, D6, ... D0 |
| `D[0..3]_N` | D0_N, D1_N, D2_N, D3_N |
| `SDA,SCL` or `{SDA SCL}` | SDA, SCL |
| `I2C{SDA SCL}` | I2C.SDA, I2C.SCL |
| `MEM{A[0..15] WE}` | MEM.A0 ... MEM.A15, MEM.WE |

- The line itself connects nothing by touching. A wire that ends on it belongs to it by its own name, which has to be one of the
  signals; a wire without one is told as a problem.
- Two names on one bus join their signals one by one, the first with the first. With a different count the ones left over stay by
  themselves, and that is told too.
- A signal nobody uses is no net: it becomes one with its first pin or wire. The rename window lists them.
- Join Bus to Pins finds the pins that go with the first one by name, then by number, then by place. With fewer pins than signals the
  signals left over are listed; with more pins, it takes as many as there are signals, from the chosen one on. A pin that is in use
  or marked as not connected keeps what it has.

**Page marks say where a signal goes on.** `/3.B4` beside a name is page 3, field B4 of its border; on a sheet without
fields it is `/3`. They are worked out from the pages each time and are not in the file, so they follow whatever is
done to the pages. The number is the place of the page among all pages, as the title block says it.

- A name for all pages shows the page before it that has the signal and the page after it. That is two marks at most, and
  following one of them always leads to a name whose mark leads back. `+3` says that three more pages have it.
- The port of a block shows the box it comes out of first, and the box shows the first page of its block.
- Where a bus and its single signals are named on one page, the bus alone has marks.
- Supplies and names for one page have none.

**Copying a circuit** takes along everything it is made of: components with their own fields, symbols, footprints, 3D
bodies, and the pages of the blocks whose boxes are among it. Where it is put down, what is there already is used and
not brought again. Something else of the same name stays as it is, the copy brings its own under another name, and that is
said. Its signals keep their names, and so join those that are called the same, or get new ones: `SDA` becomes `SDA_2`,
`D[0..7]` becomes `D_2_[0..7]`. Supplies stay as they are either way.

### 5.9 From the ground up

Decided on 22 December 2026: we build it ourselves, as far as that is sensible. In practice:

| | |
|---|---|
| **Ours** | 2D copper geometry, the board view, both editors, routing, rule checks, components and library, every file writer and reader, the 3D board |
| **Used as today** | Qt for windows, the Open CASCADE kernel for solids. No new outside code is planned |
| **Not ours to invent** | File formats. Factories expect Gerber and drill files exactly as specified |
| **Kept out** | Source code of GPL programs. BrokenLiquid is MIT, and the well-known open-source push-and-shove router is GPL: its code may not be copied, translated or used as a pattern to follow. We work from published descriptions, format documents and our own trials. This holds for assistants that write code too |

**Copper geometry.** Positions are whole numbers of nanometres, so nothing drifts and equal means equal. It joins,
subtracts, grows and shrinks shapes, finds neighbours quickly, and measures distances. Copper areas, rule checks,
solder mask, routing and the read-back of Gerber files all stand on it, so it comes first and is tested hardest.

**Routing**, in the order it is built:

1. *Stop.* A track goes no nearer than the rules allow. Enough to finish a board (BD3).
2. *Walk round.* Each obstacle gets a contour at the allowed distance, and the track follows the shorter way round (BD5).
3. *Push and shove.* What is in the way becomes the thing that walks round, in a chain, with a limit on the depth.
   Nothing is changed for good until the click; if no answer is found in time, it falls back to walking round (BD5).
4. *Autorouter.* Built on the first three: it draws a rough path for every net, then pushes, removes and tries again
   (BD8).

**Rules.** While drawing, only what is near the pointer is checked. The full check runs in the background over the whole
board. Both use the same code, so they cannot give different answers.

**Values to start with.** 0.2 mm tracks and gaps, vias with 0.3 mm holes in 0.6 mm pads, 0.3 mm to the edge. One large
board factory publishes limits of 0.10 mm for tracks and gaps on ordinary two-layer boards, prefers via holes of
0.2 mm or more, and asks for 0.2 mm to a routed edge, so these leave room.

### 5.10 Manufacturing files

- **Gerber** follows revision 2026.05 of the specification, the newest when this was written. Its owner publishes it for
  anyone to read, keeps all rights to it, and asks programs that use the name to follow the latest revision and not to
  extend the format. We link to the document and do not copy from it.
- **Drill files** use XNC, a small, strict subset of the older drill format, so any factory's software can read it.
- **Read back and compare** (FAB-6). Our reader opens the files just written, rebuilds the copper of every layer, and
  compares it with the design: same area, same nets, same holes. A difference stops the export. The reader is written
  from the specification and shares no code with the writer, so that one mistake is not made twice. Before the first
  release, the files also go through the reference viewer the format's owner offers. Boards from other people, published
  together with their own Gerber files, are the strongest test: we read the board, write our files, and compare both sets.

### 5.11 The later steps, in short

| Step | How we would build it |
|---|---|
| Flexible boards (BD6) | Bend areas are bends of sheet metal, which exist today; the layout stays flat, the 3D model folds |
| Circuit simulation (BD9) | The standard method: one equation for each net, solved with Eigen, which we already use. Checked against circuits whose answer is known by hand |
| Heat and voltage drop (BD9) | A fine grid over the board, one solver for both. An estimate, and labelled as one |
| Autorouter (BD8) | On top of the routing of BD5. It never touches tracks that are locked |
| Compare and merge (EL9) | Both files are lists of things with ids, so differences are found by id and not by text |
| Buildings (EL10) | The page editor with a floor plan behind it, and other symbols |
| Prices, stock, order pages (BD7) | Off until the user turns them on; only part numbers are sent, and only to the supplier the user chose |

### 5.12 Where the code goes

```
src/planar/       Copper geometry in whole nanometres                              (no Qt Widgets)
src/board/        Board design: nets, components, placement, routing, rules        (no Qt Widgets)
src/fabrication/  Gerber, drill, placement and test files: writers and readers     (no Qt Widgets)
src/electrical/   Electrical project, signals, numbering, checks, reports, symbols (no Qt Widgets)
src/simulation/   Circuit, copper and heat solvers (BD9)                           (no Qt Widgets)
src/route/        Paths, bundles, lengths, flattening; shared with pipes and tubes (T3)
src/doc/          Connection Point, Board and Route features
src/assembly/     Mates and in-context links to points; links ordered by feature; BOM items by length
src/drawing/      Harness view
src/ui/           Electrical and Board tabs, table, schematic and layout views, symbol and footprint editors
```

**Core or add-on?** ADR 0009 made add-ons for modules that weigh hundreds of megabytes. We expect this one to weigh
a few, plus its component library, and it brings no outside programs. Recommendation: its own libraries, registered through the same
registries an add-on would use, built into the program, with the **Electrical** and **Board** tabs off
until someone turns them on or opens a file that needs them. If the add-on host arrives with simulation, it can move.

## 6. Implementation plan

Weeks are for one full-time developer, the scale PLAN.md §12 uses. They compare steps with each other;
they are not calendar time.

There are two tracks: **BD** is our own board design; **EL** is everything else.

The weeks are worked out from the size labels in section 3, in the proportion PLAN.md used for Phase 8: its items add
up to 75 to 239 weeks by label, and it was planned as 40 to 60. For XL, 13 to 26 weeks is assumed.

| Step | Name | Weeks | Needs | You can now |
|---|---|---|---|---|
| EL0 | Groundwork | 6 to 8 | - | (nothing new to see) |
| EL1 | Boards from other programs | 7 to 11 | EL0 | Keep a PCB and its enclosure in step |
| BD0 | Board groundwork | 7 to 10 | EL0 | Let two parts shape each other |
| BD1 | Circuit schematics | 11 to 17 | EL0 | Draw and check a circuit |
| BD2 | Components and library | 12 to 17 | BD1 | Make a part with symbol, footprint and 3D body |
| BD3 | Board layout | 16 to 24 | BD0, BD2 | Lay out a board and check it against the rules |
| BD4 | 3D and manufacturing | 14 to 23 | EL1, BD3 | Design housing and board together, and write the files to have the board made |
| BD5 | Faster routing | 16 to 20 | BD3 | Push tracks aside, route pairs, match lengths |
| BD6 | More kinds of board | 25 to 33 | BD4 | Flexible boards, panels, variants, special copper, tools for assembly |
| BD7 | Exchange and suppliers | 12 to 17 | BD4 | Open and write more formats; see prices and stock |
| BD8 | Automatic placing and routing | 9 to 10 | BD5 | Get a first version of a board by itself |
| BD9 | Simulation | 15 to 18 | BD4 | Try the circuit, the heat and the voltage drop before building it |
| | **Board design** | **137 to 189** | | |
| EL2 | Cables | 11 to 17 | EL0 | Run a cable through an assembly and get its length |
| EL3 | Connections and harnesses | 13 to 21 | EL2 | Turn a table of connections into a branched harness |
| EL4 | Harness drawings and wiring diagram | 11 to 17 | EL3, BD1 | Print the drawing to build the harness from |
| EL5 | Machine schematics | 7 to 9 | BD1 | Draw a multi-page machine schematic with wire numbers and cross references |
| EL6 | Schematic and 3D | 13 to 20 | EL3, EL5 | Route what the schematic says, and get lengths back |
| EL7 | Control panels | 7 to 11 | EL6 | Lay out, wire and drill a panel |
| EL8 | More for harnesses | 27 to 32 | EL4 | Ribbon cables, routing without guides, cable chains, vehicle formats, machine files |
| EL9 | More for machines and panels | 14 to 21 | EL7 | Revisions and merging, languages, options, fluid power, busbars, machine files |
| EL10 | Buildings | 7 to 10 | BD1 | Plan the electrics of a house on its floor plan |
| | **The rest** | **123 to 177** | | |
| | **Total** | **260 to 366** | | Phase 8 was planned as 40 to 60 |

**Order**

| | Steps | Weeks | Added up | At the end of it |
|---|---|---|---|---|
| 1 | EL0, EL1 | 13 to 19 | 13 to 19 | Boards from any program fit their housing. Can be a 1.x release |
| 2 | BD0 to BD4 | 60 to 91 | 73 to 110 | Our own boards, from schematic to factory files. Released as *Preview* |
| 3 | EL2 to EL4 | 35 to 55 | 108 to 165 | **Housing, boards and wiring in one program: the first complete release, and the first for outside testers** |
| 4 | BD5 | 16 to 20 | 124 to 185 | Larger boards are quick to route |
| 5 | EL5 to EL7 | 27 to 40 | 151 to 225 | Machines and control panels |
| 6 | BD6, BD7 | 37 to 50 | 188 to 275 | More kinds of board, more formats |
| 7 | EL8, EL9 | 41 to 53 | 229 to 328 | The rest for harnesses, machines and panels |
| 8 | BD8, BD9 | 24 to 28 | 253 to 356 | Autorouter and simulation |
| 9 | EL10 | 7 to 10 | 260 to 366 | Buildings |

After row 3 the order can change with every release: what testers miss most moves forward.

### EL0 Groundwork

Changes to what exists, each useful by itself, plus trials of the risky parts.

1. Document-type registry (ADR 0009), with parts, assemblies and drawings moved onto it.
2. BOM items by length, and items without a file.
3. Mates and in-context links that reach coordinate systems, and components inside sub-assemblies.
4. The shared sheet canvas split out of `SheetView`, with drawings working exactly as before.
5. **Trials** in `spikes/`, thrown away afterwards:
   - *Route shape*: a smooth curve through ten clips that keeps its bend radius; 200 wires re-routed fast enough.
   - *Flattening*: five real harness trees laid out with no overlaps.
   - *Board reload*: two revisions of a real board, with every mate still in place.
6. ADRs: the electrical project, the harness as a part, connection points, the Board feature.

*Done when:* all existing tests pass unchanged, no benchmark is slower than the release rules allow, and
the three trials have a written answer. If one fails, this plan is revised before EL1.

### EL1 Boards from other programs

PCB-1 to PCB-10. New: the Board feature, Insert Board, Reload with its list of changes, Export Board
Outline, clearance check, connector cut-outs.

*Done when:* a real board goes into a printed enclosure with its connectors through the walls; a new
revision with a moved connector, a new hole and one part removed reloads with every other mate intact;
and the changed outline goes back to the PCB program at the right size.

### BD0 Board groundwork

1. Copper geometry (5.9) in `src/planar/`.
2. A layer on the graphics card under the shared sheet view, which drawings may use later.
3. MEC-4: links in context ordered by feature.
4. **Trials** in `spikes/`:
   - *Copper*: a 100 × 100 mm area filled round 2,000 obstacles in under a tenth of a second, with the area right to
     one part in a million against a slow, simple calculation.
   - *Push and shove*: eight tracks and two vias pushed aside and back at 60 frames a second. This is the hardest part
     of the plan, so we find out early whether we can do it, even though it is built in BD5.
   - *View*: 100,000 tracks and pads, panned and zoomed at 60 frames a second on the reference laptop.
5. ADRs: the board design document, copper geometry, links ordered by feature, how we stay clear of GPL code.

*Done when:* the trials have a written answer; and in an assembly a lid follows a box while the box takes a cut-out from
the lid, with a true circle still refused.

### BD1 Circuit schematics

The shared editor: SCH-1, SCH-2, SCH-4, SCH-7, SCH-9, SCH-10. For circuits: CIR-1 to CIR-6, CIR-8.

*Done when:* the circuit of a small USB microcontroller board (about 40 parts) is drawn from nothing with symbols made in
the editor; the check finds each of ten mistakes put in on purpose; and the PDF has working links.

### BD2 Components and library

LIB-1 to LIB-11.

*Done when:* a connector modelled as a BrokenLiquid part gets its footprint from its own pins; a chip in a common package
goes from its data sheet to a finished component in five minutes; and the 40 parts of the BD1 circuit are all in the
library, each checked twice against its data sheet: once by working the footprint out from the package dimensions, and
once against the pads the maker recommends, typed in separately.

### BD3 Board layout

LAY-1 to LAY-10, CIR-7, RUL-1 to RUL-5. In this order: outline and layers; placing; tracks and vias; rules while drawing;
copper areas; full check.

*Done when:* the BD1 circuit is laid out on two layers with no open nets and no errors; a part added in the schematic
arrives on the board without disturbing the rest; and the full check agrees with a slow, simple one on 1,000 boards made
at random.

### BD4 3D and manufacturing

MEC-1 to MEC-3, MEC-5 to MEC-7, MEC-9, LAY-26, RUL-6, FAB-1 to FAB-10, EXC-8.

*Done when:* ten boards that other people published with their own Gerber files are opened and written out again, and our
copper, holes and masks match theirs, with every difference explained; our own USB board passes every check, the format
owner's viewer and the free online check of two board factories; and when its housing gets 5 mm wider, the outline, the
holes and the openings follow with no export in between.

> **Released as Preview.** The Board tab says "Preview" until one of our boards has been made, assembled and switched on.
> That takes one person and one order, at any time after this step, and does not hold up the next one.

### BD5 Faster routing

LAY-11 to LAY-16, RUL-7, RUL-8.

*Done when:* a four-layer board with a USB pair and a memory chip is routed, with the pair and the matched lengths within
their rules; and 10,000 recorded and random routing moves leave no broken rule, no lost connection and no frame slower
than the budget.

### BD6 More kinds of board

PCB-14, LAY-17 to LAY-19, LAY-21, LAY-22, LAY-25, RUL-9, RUL-10, CIR-9, CIR-13, CIR-14, LIB-13, MEC-10, MEC-11, FAB-11,
FAB-14.

*Done when:* a folded board with two stiff ends fits a curved housing; a panel of six boards is written and read back; and a
stencil and a test jig for the USB board come out of the program ready to print.

### BD7 Exchange and suppliers

PCB-12, PCB-13, EXC-9, EXC-10, FAB-12, FAB-15, LIB-12, CON-11.

*Done when:* published boards in each format are opened and compared with their own Gerber files; the test files the
IPC-2581 group publishes are read without errors; and with the network unplugged everything else works as before.

### BD8 Automatic placing and routing

LAY-20, LAY-23.

*Done when:* twenty published two-layer boards are routed again from nothing, at least 95% of the connections are made, and
the rule check finds nothing.

### BD9 Simulation

SCH-19, CIR-10 to CIR-12, PCB-15, LAY-24.

*Done when:* thirty circuits with known answers (filters, supplies, amplifiers, oscillators) come out within 1%; and the heat
and voltage drop of simple shapes match the textbook formulas within 5%.

### EL2 Cables

CON-1 to CON-4, CON-6, CON-7, WIR-1 to WIR-3, RTE-1 to RTE-6, RTE-9, EXC-3. New: Connection Point,
Clip Point, Route Cable, the wire types table, generated clips and terminals.

*Done when:* a downloaded STEP connector is made usable in under a minute; a cable runs through five clips
in the bench vice or a robot arm and follows when a part moves; its length matches worked-out answers for lines, arcs
and helices to 0.1%; and it is in the BOM by length. How a real cable differs from a perfect curve is what the slack
setting is for; one piece of wire and a ruler can check it at any time.

### EL3 Connections and harnesses

The `.blelec` document without pages: LST-1 to LST-6, CON-5, CON-8, CON-9, WIR-4, WIR-5, WIR-8, RTE-7,
RTE-8, RTE-10, HAR-1, PCB-11, MEC-8, CHK-1 to CHK-3, EXC-1, EXC-4.

*Done when:* a 40-wire CSV file becomes a harness with three branches and a splice; changing a wire size in
the table changes the trunk's diameter in 3D; and swapping supply and ground between two boards gives
a warning.

### EL4 Harness drawings and wiring diagram

HAR-2 to HAR-10, HAR-12, HAR-18, CON-10, WIR-7, RTE-11, SCH-21.

*Done when:* a script that gets only the printed tables and dimensions rebuilds the acceptance harness, and every wire,
pin and length is the same as in the model; the full-size pages, put together, measure right to 0.5 mm; and the wiring
diagram of the same harness appears in one click, with every wire in its colour.

> **The first complete release.** Housing, boards and wiring work together. This is where outside testers come in. The
> Harness tools stay *Preview* until someone has built one harness from its drawing.

### EL5 Machine schematics

SCH-3, SCH-5, SCH-6, SCH-8, SCH-11, and the page part of CHK-1, on the editor from BD1. In this order: device tags and wire
numbers; cross references; the IEC and ANSI library.

*Done when:* a five-page motor control schematic with relays, a controller and terminals is drawn from
nothing, renumbered, and exported as a PDF whose cross references work as links; and the same
project switches between IEC and ANSI symbols.

### EL6 Schematic and 3D

LNK-1 to LNK-6, SCH-12 to SCH-14, TRM-1, TRM-2, TRM-4, TRM-5, RTE-12, CHK-4 to CHK-6, HAR-11, HAR-14.

*Done when:* the EL5 schematic is linked to an assembly, everything is routed in one go, and a wire added
in the schematic shows up as "not routed" in 3D and disappears from that list when it is.

### EL7 Control panels

PNL-1 to PNL-9, TRM-3, RTE-13.

*Done when:* a 24 V panel with a supply, breakers, a controller, eight relays and 40 terminals is laid
out, wired through its ducts and drilled, with a panel drawing, a wire list and a DXF of the plate.

### EL8 More for harnesses

WIR-6, WIR-9, WIR-10, RTE-14 to RTE-17, HAR-13, HAR-15 to HAR-17, EXC-5, EXC-6.

*Done when:* a ribbon cable folds through a hinge; a cable finds its own way through a crowded box without touching
anything; and a harness written in each exchange format is read back the same.

### EL9 More for machines and panels

SCH-15 to SCH-18, SCH-22, TRM-6, PNL-10 to PNL-12, CHK-9 to CHK-11.

*Done when:* two people's changes to the EL5 schematic are merged with one conflict shown; the same project prints in two
languages and in two variants; and a hydraulic circuit is drawn with the same editor.

### EL10 Buildings

BLD-1 to BLD-7.

*Done when:* a three-room flat is planned on its floor plan, with circuits, distribution board, cable lengths and a list of
what to buy.

### In every step

Python, `blcli` and assistant tools for what was built (principle 5 of PLAN.md); icons and Learn pages;
saved files added to the "old files keep working" set; benchmark scenarios; no new dependency without an ADR.

```python
import brokenliquid as bl

robot = bl.open("arm.blasm")
elec = bl.new_electrical(robot)
elec.import_connections("wiring.csv")          # from, to, wire, colour, signal
harness = elec.harness("W1", clips=robot.clips(), slack=3)
for wire in harness.wires:
    print(wire.number, wire.colour, round(wire.cut_length))
bl.harness_drawing(harness, sheet="A3").export("W1.pdf")
```

```python
box = bl.open("housing.blasm")
board = bl.open("sensor.blpcb")
board.update_from_schematic()
board.fill_copper()
problems = board.check(rules="two-layer")       # an empty list when all is well
if not problems:
    board.export_fabrication("sensor-rev-b.zip") # Gerber, drill, placement, parts; read back and compared
print(box.interference(clearance=0.5))
```

*(Sketches of how it should feel, not a final API.)*

## 7. Testing and budgets

**Acceptance models**, each built through the window, Python and the assistant tools, as in Phase 8:

1. A controller board in a printed enclosure, in two revisions.
2. A harness between two boards and a motor: eight-way connectors, a splice, three clips, two branches.
3. A cable along a moving two-joint arm.
4. A five-page motor control schematic.
5. A 24 V control panel.
6. A two-layer USB microcontroller board of about 40 parts, in a housing.
7. A four-layer board with a USB pair and matched memory tracks (BD5).
8. A folded flexible board (BD6), a flat of three rooms (EL10).

**Testing without outside testers.** Nobody but the owner and the program itself can test before the first complete release.
So each step has to prove itself:

| Usually a person says | Instead |
|---|---|
| "The files are right" | Read back by a separate reader; compared with published boards and *their* files; opened in the format owner's viewer and in the free online checks that board factories offer, which need no order |
| "The footprint fits the part" | Worked out twice, from dimensions and from the maker's drawing. A part shows "not built yet" until someone reports that it was |
| "I could build this harness" | A script builds it from the printed tables alone (HAR-18) |
| "The check finds my mistakes" | Mistakes put in on purpose, by the thousand, and a slow, simple check to compare with |
| "It is easy to use" | Common tasks recorded through the real window, with clicks and seconds counted, and compared from release to release. This is the weakest replacement, and the first thing to ask real testers about |
| "It works on my computer" | The same tests on every platform we build for |

What stays open is marked **Preview** in the program, with one line that says why: boards until one is made and switched on,
harnesses until one is built, panels until one is wired. Three real objects, one each, by anyone.

**Kinds of test**

- *Geometry against known answers*: lengths and radii of lines, arcs and helices; bundles of 1 to 7 equal
  wires, whose exact diameters are known.
- *Signals and numbering*: small circuits with the expected result written down, plus random edits, after
  which signals worked out again from nothing must match.
- *Damaged files*: the existing fuzz tests extended to board files, IDF, CSV and `.blelec`.
- *Golden drawings*: the flattened harness and the schematic pages as SVG.
- *Copper geometry*: random shapes joined, cut and grown, with areas compared with a slow, simple method; and the same
  answer on every platform, to the last digit.
- *Rules*: the quick check against one that compares everything with everything, on boards made at random, and on
  boards with known mistakes.
- *Gerber*: written, read back and compared, for every board in the tests.
- *Simulation*: circuits, heat and voltage drop with answers known from textbooks.
- *Reality*: one board, one harness and one panel, whenever someone makes them. They lift the Preview mark; they do not
  hold up the work.

**Proposed budgets** (reference laptop, to be confirmed by the trials in EL0)

| What | Budget |
|---|---|
| Dragging a clip on a 40-wire harness | 30 frames a second or better |
| A 200-wire harness rebuilt after a component moved | 1 s |
| Reloading a board with 500 parts | 5 s, with progress |
| Moving a symbol on a full page | 60 frames a second |
| Signals and checks for 5,000 wires after an edit | 100 ms |
| Opening a 100-page project | 2 s |
| Panning and zooming a board with 100,000 tracks and pads | 60 frames a second |
| Drawing a track with rules checked, or pushing others aside | 60 frames a second |
| Filling all copper areas of a 500-part, four-layer board | 1 s |
| Full rule check of that board | 5 s, in the background |
| Its manufacturing files, written, read back and compared | 10 s, with progress |
| Start-up and memory when the Electrical and Board tabs are off | No measurable change |

## 8. Risks

| Risk | What it would do | What we do about it |
|---|---|---|
| Someone trusts a wrong wiring drawing and is hurt or damages equipment | The worst outcome here | Checks explain themselves and never claim compliance; tables say where they come from; nothing out of date can be printed without saying so on the page; no protection or short-circuit calculations |
| A board comes back from the factory wrong | Money and weeks lost, and nobody trusts us again | Read back and compare; rule sets with their sources; published boards as a comparison; the format owner's viewer as a second opinion; "Preview" until one of ours has been made |
| Push and shove turns out too hard | BD5 fails after a lot of work | A trial in BD0; boards can be finished without it; walking round is the fallback |
| Building everything ourselves takes years | The plan stalls half-way | Every step is useful alone; a complete release after less than half; everything marked *Later* comes after it |
| GPL code finds its way in | BrokenLiquid could no longer be MIT | The rule in 5.9, written down as an ADR and checked in review |
| Someone holds a patent on a routing method | Having to remove it | Look before BD5 starts; note where each method comes from |
| A wrong footprint in our library | Boards that cannot be soldered | Worked out from dimensions, checked by the program (LIB-9) and a second time against the maker's own drawing; a mark on parts nobody has built yet |
| Changing how links in context are ordered breaks existing assemblies | Old files open differently | The existing tests unchanged, saved files opened and compared, a true circle still refused |
| A reloaded board or connector loses its references | Mates move to the wrong hole | Names by meaning, connection points independent of the STEP file, a list of changes, never a silent repair |
| Lengths that are wrong | Harnesses that do not fit | Slack and end allowances visible and on by default; lengths checked against exact answers |
| Smooth curves that wobble or loop | Ugly, wrong lengths | The trial in EL0; "straight with bends" as the fallback |
| The library never becomes big enough | Nobody can start | Quick preparation of downloaded parts; generated parts; useful without any library |
| Nobody but us tests until the first complete release | Clumsy tools and wrong habits are found late, when they are expensive | The checks of section 7; *Preview* releases that anyone may try after EL1 and BD4; order open to change afterwards |
| "Everything" means nothing gets finished | Many half-done tools | One step at a time, each with its "done when"; nothing marked *Later* starts before the first complete release |
| A simulation or heat map is believed too much | Parts burn although the picture was green | Assumptions shown next to every result, as LONG_TERM.md asks of all analysis; tested against known answers |
| The two editors grow without end | BD1 and BD3 swallow everything | The Must lists are the limit for the first version; the rest has its own steps |
| Copyright in symbols and standards | Having to withdraw a library | Own drawings; no tables copied from standards; presets that users can edit; check once more before release |
| Several files that must agree | "Which one is right?" | One home for each fact (§5.1); out-of-date is always shown; updating is one command |
| Too wide a scope before 1.0 is out | 1.0 is delayed | It grows on a branch of its own, and joins a release only when the owner says so |

## 9. Decisions

All of these can still be changed. *Decided* came from the owner; *assumed* is the recommendation, taken because nothing
spoke against it.

| # | Question | Answer | |
|---|---|---|---|
| | Circuit board design in the plan, built from the ground up? | Yes | Decided |
| | How much goes in? | Everything we can build | Decided |
| 1 | Who do we build for first? | Everyone. The order follows what needs what | Decided |
| 2 | Board design first, or cables and harnesses first? | Board design: its schematic editor is needed by the wiring diagram, machines and buildings. Cables first would give a finished product after 48 to 74 weeks instead of 108 to 165, but without boards | Assumed |
| 3 | When does it start? | On 27 December 2026, on the branch `electrical`. It is released after 1.0; EL1 can be a 1.x release | Decided |
| 4 | A file of its own for the electrical project? | Yes, `.blelec` | Assumed |
| 5 | Is a harness a part file? | Yes | Assumed |
| 6 | Core or add-on? | Built in, with the tabs off by default | Assumed |
| 7 | Symbols in both IEC and ANSI? | Yes, for circuits and machines | Decided (everyone) |
| 8 | Which board formats? | All that are documented: the open-source one and STEP first (EL1, BD4), then IDF, the older XML format, IPC-2581 and ODB++ (BD7) | Decided (everything) |
| 9 | Do tubes and pipes (T3 step R1) follow EL2? | Yes, the route code is shared | Assumed |
| 10 | How deep on controllers and terminals? | All of 3.9, in EL6, EL7 and EL9 | Decided (everything) |
| 11 | Schematic and layout in one file, one file per board? | Yes, `.blpcb` | Assumed |
| 12 | Push and shove before the first release? | No. The first complete release has routing by hand; BD5 follows straight after | Assumed |
| 13 | How large a library? | About 100 common parts at first, plus generated packages and imports. It grows with every release | Assumed |
| 14 | If our copper geometry fails its trial? | Try once more; then ask the owner about one small library with an MIT-like licence | Assumed |
| 15 | Circuit simulation? | In the plan: BD9, our own | Decided (everything) |

**Needed from outside the program, but not yet**

- One circuit board ordered and assembled, one harness and one panel built, to lift the *Preview* marks.
- Outside testers, from the first complete release on.
- Whether to buy the standards we refer to (IEC 60204-1, IEC 81346, NFPA 79, IPC/WHMA-A-620). The colour, numbering
  and bend presets here come from secondary sources, and those disagree in places.
- A look at the terms of ODB++, IPC-2581 and IDX before BD7, and at whether `.blelec` or `.blpcb` clashes with any common
  program.

## 10. Before work starts

LONG_TERM.md and PLAN.md agree with this plan since 22 December 2026. What is left:

1. The order against v1.x, v2 and the other tracks of LONG_TERM.md (stress analysis, pipes, machining) is settled: at
   this size they compete for the same time.
2. The ADRs of EL0 are written before its code, and those of BD0 before its code: 0016 copper geometry, 0017 the board
   design, 0018 the electrical project, 0019 connection points, 0020 the Board feature, 0021 the harness as a part,
   0022 links ordered by feature, 0023 how routing stays clear of GPL code.

## 11. Sources

Read in December 2026. Where only a secondary source was available, the text above says "about" or leaves the
value as a setting.

**Formats**

- [Gerber specifications: layer format 2026.05, job file 2020.08, XNC drill format 2021.11](https://www.ucamco.com/en/gerber/downloads). Section 1.4 of the layer format has the terms for programs that use it
- [IDF, an overview](https://en.wikipedia.org/wiki/Intermediate_Data_Format). The version 3.0 text (October 1996) is public; read it before writing the importer
- [ECAD/MCAD Collaboration Implementor Forum (IDX)](https://www.prostep.org/en/projects/ecad/mcad-collaboration-implementor-forum). The terms for using the schema were not found and need checking
- [Vehicle Electric Container (VEC) 2.2 schemas and guidelines](https://ecad-wiki.prostep.org/specifications/vec/)
- [KBL specification](https://ecad-wiki.prostep.org/specifications/kbl/)
- [STEP AP242 edition 4 wire harness tutorial, December 2025](https://www.mbx-if.org/home/wp-content/uploads/2025/12/AP242_Electrical_Wire_Harness_Tutorial_Slides.pdf)

**Standards and symbols**

- [IEC 60617, graphical symbols database](https://webstore.iec.ch/en/publication/2723) and [IEC copyright terms](https://webstore.iec.ch/en/copyright)
- [IEC 81346-1:2022, reference designations](https://webstore.iec.ch/en/publication/64021) and [IEC 81346-2:2019, letter codes](https://webstore.iec.ch/en/publication/29181)
- [IEC 60228:2023, conductor sizes](https://www.boutique.afnor.org/en-gb/standard/iec-602282023/conductors-of-insulated-cables/xs144728/355252)
- [Wire colours in control panels, a comparison](https://www.iewc.com/resources/technical-guide/control-panel-wiring-color-codes-and-standards)
- [IPC/WHMA-A-620F, contents](https://www.electronics.org/TOC/IPC-WHMA-A-620F-TOC.pdf)
- [Wire duct fill of 50%, from a duct maker citing NFPA 79](https://zoro.com/static/cms/enhanced_pdf/Panduit%20Sales%20Corp_c5117ab70a7736dc4f5213eb0dab7ba4340d69ee.pdf)

**Methods**

- [Bend radius, fixed and moving](https://www.telewiretech.com/blogs/technical-resources/the-ultimate-guide-to-calculating-cable-bend-radius-static-vs-dynamic-limitations)
- Bundles of few wires: H. Wang, W. Huang, Q. Zhang, D. Xu, "An improved algorithm for the packing of unequal circles within a
  larger containing circle", European Journal of Operational Research 141 (2002), 440-453; [the same method for equal
  circles, free to read](https://arxiv.org/abs/1611.02323). It lets overlapping circles push each other apart.
  [US 7,480,594](https://patents.google.com/patent/US7480594B2/en) takes a circle out and puts it into a gap, which is not
  what we do
- [Bundles of many wires: a maker's table of factors](https://draft.glenair.com/circular-connector-backshells-and-accessories/reference-guide/wire-bundle-diameter-calculator.pdf)

**Board making**

- [IPC-2581 consortium](https://www.ipc2581.com/): publishes test files. The terms for writing the format were not found and need checking
- Free online checks of Gerber files, by two factories: [one](https://dfm.jlcpcb.com), [two](https://www.nextpcb.com/dfm-tool)
- [Limits of one large board factory](https://jlcpcb.com/capabilities/pcb-capabilities): tracks, gaps, vias and edges. Every factory has its own list; rule sets name theirs
