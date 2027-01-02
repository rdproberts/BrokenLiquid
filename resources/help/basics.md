# Getting started

BrokenLiquid makes **parts**, puts them together in **assemblies** and draws them on **drawings**. All
three are files on your PC: nothing is sent anywhere.

Would you rather do it than read about it? The tutorials stay beside the model and tick off what you
have done: [First Part](command:learn.part), [First Assembly](command:learn.assembly),
[First Drawing](command:learn.drawing).

## A part in five steps

1. [New Part](command:file.new.part), then the **Sketch** tab and [Sketch](command:sketch.sketch): pick
   *Front*, *Top* or *Right* in the tree, or a flat face of the part.
2. Draw the outline with [Line](command:sketch.line), [Rectangle](command:sketch.rectangle) or
   [Circle](command:sketch.circle). Blue lines can still be dragged; black ones are fixed by their
   dimensions and relations.
3. [Dimension](command:sketch.dimension): click a line and type its length. Click two things for the
   distance between them.
4. [Extrude](command:features.extrude): the sketch gets a depth. **Enter** is OK, **Esc** is Cancel.
5. Add more: [Hole](command:features.hole), [Fillet](command:features.fillet),
   [Shell](command:features.shell) and the others on the **Features** tab.

Double-click a feature in the tree to change it later. Everything after it follows.

## An assembly

Save the parts first. Then [New Assembly](command:file.new.assembly) and
[Insert Component](command:assembly.insert): the first part stays where it is, the others can be
dragged. [Mate](command:assembly.mate) joins them: pick a face of each, and the parts move together.
An assembly goes into another one the same way, as one solid lump. Right-click it and choose
**Flexible** when the parts inside it should still move.

## A drawing

With a saved part or assembly in front, [Make Drawing](command:file.makeDrawing) makes a sheet with
views and dimensions on its own. Move what you want elsewhere, add what is missing, then
export it as PDF, DXF or SVG, or print it.

## Finding things

- **Ctrl+K** searches every command. Type what you want to do.
- The [keyboard and mouse](help:keys) page lists what each key does.
- [Python](help:python) scripts can do all of this too.
- An AI assistant that speaks MCP can model here too: [Connect an AI Assistant](command:help.assistant)
  shows the settings to give it. While BrokenLiquid is open you see each step, and can undo it.

## Files from elsewhere

- STEP, IGES and BREP files open as parts: drop them on the window, or [Open](command:file.open) them.
- So do the STL, OBJ and 3MF files of 3D printing. Their triangles become bodies, solids where they
  close, and flat areas become single faces to sketch on.
- A DXF file opens as a sketch on the Front plane, ready to extrude. In a sketch,
  [Insert DXF](command:sketch.importDxf) adds one to what is there.

## Wiring diagram (Preview)

The **Wiring Diagram** tab of a wiring project draws what the connection table says: devices and
connectors as boxes with their pins, wires in their colours with number and size, cables as a frame
round their cores, splices as dots. A wire that goes on at another page says where; click it to go there.

- Drag a heading to move a box, a pin to the other side of its box, a wire number to another row.
  Right-click a box or a wire to move it to another page.
- Your arrangement stays when the table changes. What is new since then is marked **NEW** until you
  choose **Mark Reviewed**.
- **Draw Wire** and **Delete Wire** change the project itself, like a row in the table.
- **Export** writes a PDF with links and text you can search, or SVG and DXF files.

## Check a circuit (Preview)

[Check Circuit](command:board.check) lists what is joined or open and should not be, beside the
page of the circuit: two outputs on one wire, a supply pin nothing feeds, an open input, a name
with a slip in it, a part without a value, and more. The list follows every change.

- Click a line to go there. Below the list stands what to do about it.
- A pin that stays open on purpose gets a mark: **Mark as Not Connected**.
- **Ignore** keeps a line out of the count. Give the reason; it is saved in the file, and **Show
  ignored** brings it back into sight. When the same place gets worse, it counts again.
- **Rules** sets what is looked for, whether it is an error or a warning, and which kinds of pin
  may meet. What a pin does is set in its symbol.

A supply counts as fed by the output of a regulator, by a battery, and by any connector it is on,
since it may come in there. Fuses, coils, diodes, transistors, switches, jumpers and resistors of up
to 10 ohms let it through. Is yours fed in another way? Ignore the line and say how.

## Wiring files (Preview)

In a wiring project, choose **Wiring Files** under the connection table. Import recognises
a netlist by its contents. Select the parts to use as devices and the nets to wire. For a
net with three or more selected pins, check the suggested splice. Review the changes before
choosing **Import**. A repeated import matches wire numbers or, for a netlist, pairs of ends.
It leaves unrelated wires alone. **Undo** takes the whole import back.

Use **Export Wiring** to share a line harness (`.harness`) or harness YAML (`.yaml`). A netlist
(`.net`, `.signals` or `.blocks`) describes connectivity only. Keep the wiring project for
assembly links, locked wires, library data and routing. From a terminal use, for example,
`blcli convert lead.yaml lead.harness`. Conversion includes all parts and nets.

The line harness uses UTF-8. Start with `harness 1`. Each following line has a word and
a list of quoted strings. Use an empty string for an unknown value and `\n` inside a note
for a line break. A small lead might read

```text
harness 1
connector ["J1","Plug"]
pin ["J1","1","Out","","output"]
connector ["J2","Socket"]
pin ["J2","A","In","","input"]
wire ["W1","J1","1","J2","A","","BU","0.5 mm²","Data","","","",""]
```

A connector gives the tag and part number. A pin gives the tag, pin number, name, signal
and function. Declare splices and cables before their wires, as in `splice ["S1"]` and
`cable ["C1"]`. The wire fields in order are number, first tag and pin, second tag and pin,
type, colour, size, signal, cable, core mark, harness and note. Use `@S1` with an empty pin
for a splice. Leave both fields empty for an open end. For a cable use `core` in place of
`wire`, give the cable tag, and list the cores in order.

## Placement files and bottom angles

The placement table gives each component centre in millimetres from the chosen origin.
X runs right and Y runs up when you look down on the top of the board. The same coordinates
are used on both sides. Choose the columns and headings your assembler asks for.

For the angle, imagine a mark pointing from the centre of the package towards its first pin.
Here the mark points right at zero on the component face. Flip the board like a book to see
the underside. The left and right edges trade places. The centre coordinates in the file stay put.

```text
Bottom part       From top             Face on
                  (through board)      (looking up)
Zero                ←    0°              →    0°
Quarter turn        ↓   90°              ↓  270°
Eighth turn         ↙   45°              ↘  315°
Half turn           →  180°              ←  180°
```

**From top** uses the board rotation on both sides. **Face on** counts anticlockwise
looking straight at the component side. On the bottom, subtract the board rotation from
360° and write 0° for a full turn. Check the machine's zero direction against the footprint
before sending the file.

## When something goes wrong

- A red mark in the tree is a feature that did not build. Point at it to read why, or use
  [Rebuild Issues](command:evaluate.issues).
- **Ctrl+Z** takes back the last change, hundreds of steps far.
- A feature that takes long to build shows the busy pointer, and the title bar says so. Hold
  **Esc** to stop it: it shows as not built, and [Rebuild](command:edit.rebuild) tries again.
- Unsaved changes are kept every few minutes. After a crash, BrokenLiquid offers to bring them back.
