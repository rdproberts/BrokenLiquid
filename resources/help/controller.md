# A circuit board in its housing

[Start the tutorial](command:learn.controller) to work on a copy of a controller and a case.
The tutorial creates a fresh folder for each attempt. It opens the housing with the assembly in another tab.
Look through the open front to check the supports, then down on the roof to check both connectors.

**Preview.** These are trial dimensions. Check the actual part heights, the fit of the plugs and the
printed case before relying on the clearances.

## Choose a source

In an assembly use [Insert Board](command:board.insert) and give the new part its own file.
The first component is fixed. If you already have a housing, place the board with mates to its
plate and fixing holes. In an existing part use [Board from File](command:board.fromFile).

| Source | What comes through | What to check |
| --- | --- | --- |
| Open board file format | Outline, holes, slots, references, pin numbers and nets. Local STEP models if available, otherwise boxes around the pads. | Set each estimated height. A plug can extend beyond its pads. Vias are optional. |
| STEP | Exact plate and component solids when separate. Round holes found in the plate. | Choose the plate if asked. Review guessed references. Joined parts stay joined. Part colours are lost. There are no reliable nets. |
| IDF 3.0 | A board file and its component library. Package outlines and heights, holes, placements and restricted areas. | Keep both files together. Check the package shape and height. Use solid models for fine detail. |

Check which side of the board is up before you go on.

## Cut and support

1. Keep the assembly open and open the housing part. Select the flat outside face of the wall.
2. Choose [Connector Openings](command:board.openings), select both references and enter the clearance
   around each plug. In the tutorial, use **J1**, **J2** and **0.5 mm**. Check that both reach outside.
3. Clear the selection and choose [Bosses on Board Holes](command:board.bosses). Start with **H1** and
   **H2**. Check the automatically chosen base and the screw size. Save the housing.
4. Back in the assembly, run [Interference Detection](command:assembly.interference) with a positive
   clearance. The top of each post should touch the underside of the board. Investigate any overlap.
5. In the board part, use [Board Keep-outs](command:board.areas) with a closed sketch parallel to the
   plate. Try a height limit under a low lid. [Export Board as IDF](command:board.idf) writes a new pair.

## Review a change

For the tutorial only, copy **RevisionB.board_pcb** over **Controller.board_pcb** in the folder
shown in the first step. Use [Reload Board](command:board.reload). Review the list before applying.
The width increases from 60 to 62 mm. J1 moves 4 mm, H3 appears and R1 disappears. Check the moved
opening and the old supports. A new hole does not automatically need a new post.

Only open assemblies can report affected mates. Undo a reload in the board part. Save that part
and the housing to keep the result. To share just the geometry, [export the outline](command:board.outline)
from the board, a sketch or a flat face. Choose the origin and layer names. Read the DXF into a new
sketch in millimetres. The revised example should measure **62 × 40 mm** with three **3 mm** holes.

The [Python guide](help:python) includes an example you can run with a small IDF pair.

## Let the outline and the housing follow each other

Put the housing and the board into one assembly. Right-click the board in the tree and choose
**Edit Board in Assembly**. The housing stays in sight, faded, and its faces and edges can be picked.

- **Project Edges** takes the edges of the picked face into the outline. Pick the top of a post to
  get a hole where the post stands. **Offset Edges** keeps a distance: -0.5 mm stays half a
  millimetre inside the picked edges.
- **Edit Outline** opens the sketch with the housing behind it. Draw there what follows nothing.
- **Outline Links** lists which edge follows what. **Freeze** holds an edge where it is, and its
  neighbours still reach it. **Break** makes it an edge of your own.

Connector openings and bosses in the housing can follow the same board at the same time. Make the
housing 5 mm wider, and the outline, the openings and the bosses go along. Only a true circle is
refused, such as an outline that follows the opening made for one of its own connectors.

Parts and tracks never move by themselves. If the outline got smaller, the board in the assembly
says what is not wholly on it any more.

The links belong to one assembly. In another one that uses the same board, the tree says so.

## Check and hand out a board designed here

With a circuit open, [3D Check](command:board.fit) compares its parts with each other. Enter the
clearance they need. Add a housing (a part or a STEP file) to compare the board with it as well.
The housing must stand where it belongs in the board's own coordinates: the underside of the board
lies at height 0. The plate may rest on posts, so for the plate only an overlap counts.
What you found acceptable between two parts can be ignored with a reason. It is saved with the board.

[Solder Mask and Print](command:board.colors) chooses their colours, and whether the mask covers the vias or leaves
them free for probing and soldering. That is part of the files for the factory as well.

### The same part in the circuit, the layout and in 3D

Pick a part, a pin or a net in one of the three, and it is lit up in the other two when you go there. A net picked on
copper in 3D lights up on all pages it is on. What is drawn once in a block that is used twice is lit up twice on the board.

- **Go to** in the right-click menu opens the page, the layout, the 3D view or the parts list at what you picked. It is also
  there in an assembly or a part that the board is built into: click the part on the board, and go to its page.
- [Find on Board](command:board.find) (Ctrl+F) looks for a reference, a value, a net or a pin: `R12`, `10k`, `SDA`, `U1.5`.
  Enter goes to the next one.
- [Light Up Elsewhere](command:board.follow) switches this off and on. With [Bring into View](command:board.follow.bring) the
  other views also turn to the right page and place.

A part that is not on the board yet is only in the circuit. **Go to** says so.

## Connectors, cables and wiring

Parts called J, P, X, CN or CON, and parts whose footprint is a connector, offer their pins to cables. In an
assembly each pin has its place, its number and the signal it carries on the board. With a board open in 3D or
a part that holds a board from a file, [Board Connectors](command:board.connectors) lists them. Arrows show
which way their wires leave. Put right there what was worked out wrongly. It is saved once, with the board.

In a wiring project, **Add Board** takes the board as one device. Its pins are called `J1.3`, so a wire goes
from `A1.J1.3` to another pin, and the signal comes from the circuit. The project keeps what it read last and
opens without the board.

When the board changes, its device and pins are marked **out of date**. **Update from Board** lists which pins
carry another signal, have another number or are gone, with the wires on them. Look at those wires first: they
stay where they are. A pin that is gone stays in the project until no wire is left on it.

### What is wrong with the wiring?

[Check Wiring](command:electrical.check) lists beside the table what the wires join and should not: a supply
and ground, two voltages, two outputs, TX and TX. It also lists plugs that are counted from the wrong end, open pins
and loose wires, two wires in a terminal made for one, wires, bundles and bends that do not fit, and harnesses and boards
that have changed. Click a line to see its wires in the table or the diagram. **Show in 3D** marks them in the
linked assembly. The list follows every change.

Pins are judged by what they do. Where nobody has said that, the name of the signal counts: `GND`, `3V3`,
`UART_TX`. **Rules…** has the table of these words, how much each thing weighs and which pins may meet. **Ignore…**
asks for a reason and keeps it in the project. An empty list means that nothing of this was found, not that the wiring is
safe.

## Hand it out

[Export Board](command:board.export) writes the board with its parts as STEP, GLB, STL and other 3D formats.

- Leave the parts out for the bare plate, or only those below a height to keep the file small.
- **Include copper** adds the tracks, pads and areas as solids, named after their layer and net.
  This takes time and makes a large file. Leave it out unless someone needs the copper itself.
- STL has no colours. For a picture on a web page choose GLB.

### Files for the factory

A script writes what a factory makes the board from into a folder: a Gerber file for each layer, and the plated and
unplated holes. All of them count from one origin.

    board.fill_copper()
    board.export_layers("C:/boards/sensor")

- `names="endings"` calls them board.gtl, board.gbl and so on, which some factories ask for.
- Nothing is written when the outline is open, a copper area is out of date, or a hole is as large as its pad. The message
  says what to do.
- Print that would lie on solder openings or holes, or beside the board, is cut back.
- Before the files are put there, they are read back from the disk and compared with the layout. Should they differ, none is
  written.

### Are these the files of this board?

[Check Factory Files](command:board.files.check) compares files with the board that is open: those you wrote last month, or
those somebody sent you. Choose a ZIP file, or any one file of a folder for all in it. It compares the copper of every
layer, which pads are joined, the holes, the edge, the solder mask, the paste and the print. A placement file and a parts
list (CSV) are compared as well when they are there.

- Each difference stands in the list beside the layout, with its place and what to do about it. Red circles mark them all on
  the board. Click a line to go there.
- A picture that is mirrored, turned, moved or in the wrong file is told as that, and not as a thousand differences.
- After a change of the board, or with new files in the same folder, choose **Again**.
- In a script, use `board.check_files(folder)`. In a terminal, use `blcli check-files board.blpcb folder`.

No difference means that the files show this layout. It does not say that the board will work.

Preview: no board has been made from these files yet. Look at them before you order, for instance by opening the folder here.
