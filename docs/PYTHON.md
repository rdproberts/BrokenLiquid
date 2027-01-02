# BrokenLiquid from Python

BrokenLiquid has its own Python (3.14) with the standard library: there is nothing to install, and
a Python on the PC is neither used nor changed. Scripts can make and change parts, assemblies and
drawings, read them, and write every format the app can.

There are four ways to use it:

- **Tools > Python Console** (Ctrl+`): type statements that work on the open documents. Up and Down
  go through what was typed before, Tab completes names.
- **Tools > Run Script**: runs a `.py` file. Everything it changes in a document is one undo step.
  Hold Esc to stop it.
- **Plugins**: scripts with their own entries in the Tools menu ([below](#plugins)).
- **Without the window**: `blcli run script.py` ([below](#without-the-window)).

## A first script

```python
import brokenliquid as bl

part = bl.new_part(units="mm")
sk = part.sketch(on="Front")
rect = sk.rectangle_center((0, 0), width=100, height=60)
base = part.extrude(sk, depth=20)
part.fillet(base.edges(parallel_to="Z"), radius=5)
part.hole(face=base.end_cap, kind="counterbore", size="M6",
          positions=[(-35, -20), (35, -20), (-35, 20), (35, 20)])
part.material = "Aluminium 6061"
part.save("plate.blpart")

drawing = bl.auto_drawing(part, standard="ISO", sheet="A3")
drawing.export("plate.pdf")
```

## What to know

- **Numbers are millimetres and degrees**, whatever units the document shows. Text can have its own
  unit: `depth="0.5in"`, `angle="90deg"`.
- **What cannot be done raises `bl.Error`** with the reason, and changes nothing. A feature that does
  not build is not added. A value of the wrong kind (text where a face is needed) raises `TypeError`.
- **Files** are relative to the script's folder (in the console, to the folder of the file opened
  last; with `blcli`, to the folder it was started in). `os.chdir()` changes it.
- `part`, `feature`, `face` and the others stand for things in the document. They go on working while
  the document changes, until the thing itself is deleted. A **face or edge** is the one there was when
  it was asked for: after a feature changed the part, ask again before reading its size.

### Blocking out a part

```python
block = bl.new_part()
foot = block.box(60, 40, 8)
block.cylinder(12, 6, on=foot.end_cap, at=(15, 0))
block.cylinder(6, 18, at=(15, 0), cut=True)
block.set_value("Box1.Width", 75)
block.spring(16, 2, pitch=5, turns=6.5, at=(-15, 0), merge=False)
```

Primitives join bodies they touch. Use `merge=False` for a separate body or `cut=True` to remove
material. The point `at=(x, y)` uses the same axes as a sketch on `on`. It locates the centre of
the base, the spring axis at the first turn, or the centre of a sphere or torus. The default
is the origin of the Front plane. The angle turns the feature about the plane normal.

A pipe normally follows its path in place. Pass a sketch, a model edge or a list of joined
edges. For example, `part.pipe(path, 12, wall=2)` makes a tube with an 8 mm bore. To move the
start, give a plane and point. The angle then turns the path about its new start.

### Picking faces and edges

`faces()` and `edges()` of a part, body, feature or component take filters, which can be combined:

| Filter | Keeps |
| --- | --- |
| `type="plane"` | faces by kind: `plane`, `cylinder`, `cone`, `sphere`, `torus` ...; edges: `line`, `circle`, `arc` ... |
| `normal="+Z"` | flat faces that look this way (`"X"`, `"-Y"` or three numbers) |
| `parallel_to="Z"` | straight edges along it; round faces with their axis along it |
| `radius=5`, `diameter=10` | round ones of this size |

```python
top = part.faces(normal="+Z")[0]
part.fillet(part.edges(type="circle", radius=3.3), radius=0.5)
part.chamfer(base.edges(parallel_to="X"), 1)
nearest = part.face_at((0, 0, 100))
```

`feature.end_cap` and `feature.start_cap` are the two ends of an extrude.

A component sits somewhere in its assembly, turned one way or another, so it matters whose coordinates
are meant:

| Of a component | Coordinates |
| --- | --- |
| the filters of `faces()` and `edges()`, the point given to `face_at()` and `edge_at()` | its part's own |
| `position`, `matrix`, the points and directions given to `rotate()` and `drag()` | the assembly's |
| `center`, `normal`, `axis`, `start`, `middle` and `end` of its faces and edges | the assembly's, where the component was when they were asked for |

`component.to_part(point)` and `component.to_assembly(point)` change one into the other, and with
`direction=True` a direction: `lid.face_at(lid.to_part(hole.center))`.

### Sketches

```python
sk = part.sketch(on="Top")              # or "Front", "Right", a flat face, a plane feature
a = sk.line((0, 0), (40, 0))
b = sk.line(a.end, (40, 25))            # starting from a point joins them
sk.horizontal(a)
sk.vertical(b)
sk.dimension(a, 40)
width = sk.dimension(b, "1in")
width.value = 30                        # dimensions can be changed later
```

On a flat face, (0, 0) is the part's origin dropped straight onto the face, and y is up as far as the
face allows. The positions of `part.hole()` count from there too.

### How near is joined

- **Ends of curves** in a sketch count as joined when they are nearer than a millionth of the sketch's size
  (0.0001 mm in one of 100 mm), so rounding does not open an outline. `sketch.add_found_relations(within=0.05)`
  joins ends that are further apart and keeps them together.
- **Sheets** are knit when no gap between them is wider than `tolerance`: `part.knit_surface(sheets,
  tolerance=0.001)` closes one of exactly 0.001 mm too. If one is wider, the error says how wide it is.
- **Meshes** follow a shape within `tolerance` or `quality`. An STL or GLB file holds only about seven digits, so
  far from the origin its points move visibly: a warning says so, and `part.export("far.stl", at_origin=True)` writes
  the model at the origin. The result tells by how much it was moved.

### Values and equations

```python
part.values                             # {'Extrude1.Depth': 20.0, 'Sketch3.D1': 40.0, ...}
part.set_value("Extrude1.Depth", 25)
part.equations = {"Width": "60mm", "Extrude1.Depth": "Width / 3", width.name: "Width / 2"}
```

The names are those `part.values` lists; a dimension tells its own as `name` (a hole makes a sketch
of its own, so the numbers are not always the ones you might count).

So a family of parts is a loop:

```python
import brokenliquid as bl

part = bl.open("bracket.blpart")
for width in (40, 60, 80):
    part.set_value("Sketch1.D1", width)
    part.export(f"bracket-{width}.step")
part.close()
```

### Connection points

Where wires go into a connector, and which pin is which. Give the first pin, the pin in the far corner and how many there
are:

```python
plug = bl.new_part()
plug.box(20.32, 5.08, 8.5)
plug.connection_point((-8.89, -1.27, 8.5), "Z", last=(8.89, 1.27, 8.5), per_row=8, rows=2, numbering="zigzag",
                      pins=["GND", "5V"], name="J1")
for pin in plug.connections[0].pins:
    print(pin.number, pin.name, pin.position)
```

A place can also be a face, an edge or a reference point; the direction in which wires leave then comes from the face or
edge. `numbering` is `"rows"` (row by row), `"zigzag"` (from row to row)
or `"around"` (there and back, like a chip). On a body that was read from a file the places are kept as numbers, so the
maker's next version does not lose them; `follow=True` ties them to the faces. `clip_point()` says where wires pass
through a clip. In an assembly `component.coordinate_system("J1")` gives a connection point to `mate()`.

### Assemblies

```python
assembly = bl.new_assembly()
base = assembly.insert("base.blpart")               # the first one is fixed
pin = assembly.insert("pin.blpart", at=(0, 0, 80))
assembly.mate("concentric", base.faces(radius=5)[0], pin.faces(type="cylinder")[0])
assembly.mate("coincident", base.faces(normal="+Z")[0], pin.faces(normal="-Z")[0])
pin.rotate((0, 0, 1), 30)                           # mated: it turns as far as its mates let it
print(pin.freedom, assembly.interferences())
for row in assembly.bom():
    print(row["quantity"], row["part_number"], row["mass"])
row = assembly.linear_pattern(pin, base.faces(normal="+X")[0], 4, 25)  # four pins, 25 mm apart
assembly.mirror(pin, "Right")                                          # and one across the Right plane
row.count = 6                                                          # the copies follow
row.skip = [2]                                                         # all but the third pin
hole = base.faces(type="cylinder", radius=3.3)[0]
screw = assembly.insert_standard("socket head", hole=hole)            # M6, sized and mated in
assembly.insert_standard("ISO 4032", hole=hole, near=(0, 0, -100))     # its nut, on the far side
assembly.insert_standard("ISO 15", "608")                              # a bearing, not yet placed
apart = assembly.exploded_view([(pin, base.faces(normal="+Z")[0], 60)])  # the pin lifted out
apart.add_step(screw, "Right", 40)                                     # then the screw to the side
assembly.collapse()                                                    # apart.explode() shows it again
```

An assembly uses files: save a part before inserting it. `assembly.insert_many("bolt.blpart", places)`
inserts hundreds as fast as one. A pattern's copies are components too
(`component.pattern` says which pattern makes one); they follow what they copy and are changed
through the pattern. An exploded view only moves where components are shown: their positions and
mates stay, and a drawing can show it (`drawing.view(file, exploded=True)`). Standard parts
(`bl.standard_parts()` lists them) are made as part files in "Standard Parts" beside the assembly.

Some mates make components move together: `mate("gear", first, second, (20, 40))` turns two axes
at the ratio of their pitch diameters, `"rack_pinion"` moves a straight edge as a pinion turns,
`"screw"` moves a nut along by its pitch a turn, and `"hinge"` keeps two round faces on one axis.
`"slot"` keeps a pin in a straight slot, between its ends, from the pin and any face of the slot,
and `"cam"` keeps a follower (a point, ball, roller or round edge) on the outline of a cam, from
one of the cam's faces. Distance, angle and hinge mates take `limits=(smallest, largest)` instead
of one value. A hinge's angle is how far its second face has turned from the first, counted against the
clock when the first face's axis points at you. Gears follow a component that is turned or dragged (`component.rotate(...)`,
`component.drag(grab, to)`): a change of position made directly sets them where they stand.

`export()` and `share()` tell what they wrote: `assembly.export("pump.3mf")["bodies"]` counts the bodies in the
file, and `hidden` and `suppressed` the components that were left out. With `exploded=True` the components are
written where the exploded view shows them.

An assembly or a drawing needs the files it uses. `assembly.files()` lists them, with what is missing, not saved
or outside its folder, and `assembly.package("pump.zip")` copies it with all of them, ready to pass on. In the
window that is **File > Save Copy with All Files**.

### Circuit boards (preview)

`bl.new_board()` makes a circuit board: pages with symbols, and the nets that follow from what is drawn. It is a preview, and
later versions may not open its files.

```python
board = bl.new_board()
page = board.page(1)
r1 = page.place("resistor", at=(50, 80), value="10k")          # R1
r2 = page.place("resistor", at=(90, 80), value="4k7")          # R2
page.wire(r1.pins["2"], r2.pins["1"])
page.label("MID", at=r1.pins["2"])
page.supply("GND", at=r2.pins["2"], symbol="ground")
print(board.net("MID").pins, board.open_pins)
board.save("divider.blpcb")
```

Places are millimetres from the page's lower left corner and are rounded to the grid of 2.54 mm that symbols stand on.
`bl.standard_symbols()` lists the symbols.

The same board has a layout. A component needs a footprint before it can be placed; tracks, vias and areas belong to a net.
Nothing checks distances yet, and areas are not filled yet.

```python
board.add_footprint({"name": "0603", "pads": [
    {"number": "1", "shape": "rectangle", "at": [-0.8, 0], "size": [0.8, 0.9]},
    {"number": "2", "shape": "rectangle", "at": [0.8, 0], "size": [0.8, 0.9]}]})
for part in board.components:
    part.footprint = "0603"
one = board.place("R1", at=(10, 10))
two = board.place("R2", at=(20, 10), angle=90, side="bottom")
print([(o.net, o.length) for o in board.open_connections])     # what still has to be joined
start, end = one.pads[1].at, two.pads[0].at
board.track("MID", [start, (15, 10), end], width=0.3)
board.via("MID", at=end)                                       # to the other side, where R2 is
print(len(board.open_connections))
```

Places on the board are millimetres from an origin of your choice, X to the right and Y up, seen from above on both sides.

`board.solid` is the board in 3D as a part, to measure and to picture. A saved board goes into an assembly as a part does, and
`board_faces()` finds what to mate to by name: `"top"`, `"bottom"`, a hole, or a part by its reference. When the board is saved
again, what is mated to it follows.

```python
board.set_rectangle(40, 30, hole=3.2, inset=4)
board.save("card.blpcb")
box = bl.new_assembly()
card = box.insert(board)
print(len(board.solid.bodies), card.board_faces("H1")[0].center)
print([row["note"] for row in box.bom(board_parts=True)])      # the board, and what is fitted on it
```

## A circuit board in its housing

Use **Insert Board** for an external file. The assembly holds one component with a linked part.
Here the example makes a small IDF pair so it runs without a download. The connector reaches through
the upper wall. Both the clearance and the screw size are trial choices to check on real parts.

```python
import brokenliquid as bl

source = bl.new_part()
plate = source.board([(1, 0, 0), (2, 60, 0), (3, 60, 40), (4, 0, 40)], 1.6,
                     holes=[("H1", 6, 6, 3), ("H2", 54, 34, 3)],
                     placements=[dict(reference="J1", at=(16, 20), height=11,
                                      box=((-4, -2), (4, 2)))])
plate.export_idf("trial.emn")
shell = bl.new_part()
shell.box(72, 50, 20, at=(30, 20))
shell.shell(shell.faces(normal="+Y"), 2)
shell.save("housing.blpart")
case = bl.new_assembly()
support = case.insert(shell, fixed=True)
card = case.insert_board("trial.emn", at=(0, 0, 9), fixed=True)
edit = case.edit_part(support)
wall = max(shell.faces(normal="+Z"), key=lambda f: f.center[2])
cut = shell.openings(card, ["J1"], wall=wall, clearance=0.5)
posts = shell.bosses_on(card)
edit.finish()
case.rebuild()
assert len(posts.board_places) == 2 and cut.state == "ok"
print(case.interference(clearance=0.2, components=support))
print(card.changes())
card.board_part.export_board_outline(card.board_part.features[0], "plate.dxf")
```

When the source changes, inspect `card.changes()` before calling `card.reload()`. Rebuild the
assembly and check the fit. Undo in `card.board_part`, or save that part and the housing to keep
the revision. The **Learn** tutorial uses two revisions and checks the DXF in a new sketch.

## Without the window

`blcli.exe` is next to `BrokenLiquid.exe`. It never shows a window, so it also runs on a schedule or a
build server.

```
blcli run script.py [arguments]
blcli run --param width=40 --param name=lid script.py
blcli convert in.step out.stl --quality fine
blcli convert bracket.blpart bracket-wide.step --param "Width=60"
blcli convert bracket.blpart bracket-text.blpart --text
blcli convert arm.blasm arm.urdf
blcli drawing part.blpart part.pdf --standard ISO --sheet A3
blcli massprops part.blpart
blcli info part.blpart
blcli info pump.blasm --self-contained
```

`--param name=value` before the script of `run` gives it `bl.params`, a dict of the values: whole numbers
as `int`, other numbers as `float`, the rest as text. So one script makes a family of parts:
`width = bl.params.get("width", 40)`. With `convert`, `massprops` and `info`, `--param` changes a value
of the part before anything else, as **Tools > Equations** would: a global variable (`Width=60`) or a
feature's dimension (`Extrude1.Depth=1 in`). The file itself is not changed.

An assembly converted to `.urdf` is ready for robot simulators: a link for each visible component with
its mass and inertia (1 g/cm³ for parts without a material), meshes in a folder beside the file, and a
joint for each pair of components the mates join. The joint is what those mates leave free: a turn
about a concentric axis, a slide, a plane to slide on, nothing (fixed), or anything for a component no
mate holds. What URDF cannot say is printed as a note; in Python, `assembly.export("arm.urdf")` gives
the notes as warnings. **File > Export** offers it for assemblies too.

`--text` writes a `.blpart` or `.blpcb` as plain text: one JSON document that version control can compare line by
line. It opens like any other, and saving keeps the form it has; in the window **Save As** offers both,
and in Python `doc.save(path, text=True)` (or `False` to pack it again).

The exit code is 0 when it worked, 1 when it did not, 2 for a command line it does not understand, and
for `info` 3 when something in the file does not build (with `--self-contained` also when it uses a file outside
its folder; without it such files are only listed). `BrokenLiquid.exe --headless script.py` runs a
script the same way.

`blcli mcp` is a server for AI assistants that speak the Model Context Protocol (MCP): they run Python
in this module through it, and look at what they made. Help > Connect an AI Assistant shows the
settings to give the assistant's app. While BrokenLiquid is open, the assistant works in its window.

## Plugins

A plugin is a folder in `%APPDATA%\BrokenLiquid\plugins` (**Tools > Plugins > Open Plugins Folder**;
with the portable version in `userdata\config\plugins`). It has a `plugin.toml` that says what it adds:

```toml
name = "Gears"
version = "1.0"
description = "Spur gears from module and tooth count"
brokenliquid = "1.0"          # the oldest version it works with (optional)

[[commands]]
id = "spur"
text = "Spur Gear"
tip = "Make a spur gear as a new part"
call = "main:spur_gear"       # the file main.py beside it, and the function in it
shortcut = "Ctrl+Alt+G"       # optional; ignored if something else has it
```

and the Python files, `main.py` here:

```python
import brokenliquid as bl

def spur_gear():
    part = bl.new_part()
    ...
```

A new plugin does not run until you allow it: **Tools > Plugins** has "Gears: Allow to Run…", which
shows what it adds, its files and a SHA-256 hash of them. Once allowed, its commands are under
**Tools > Plugins** and in the command search (Ctrl+K). If any of its files change (an update, or your
own edits while you write it), it asks again before the next run. Files are read when a command first
runs, and again when they changed; after changing `plugin.toml`, use **Look for Plugins Again**. A
plugin with a mistake says so in the menu and the console, and does not disturb the rest.

Modules for all scripts go into `%APPDATA%\BrokenLiquid\python`. Pure Python packages can be put there
with any Python: `pip install --target "%APPDATA%\BrokenLiquid\python" <package>`.

**A script or plugin can do anything you can do on this PC.** Only run ones you trust.

## Reference

<!-- Written by scripts/python_reference.py: do not edit from here on. -->

### Functions of the module

- `active()`: The document in front; None if there is none.
- `add_library(folder, name="") -> Library`: Adds a folder of components to the list, and returns it. A folder that is none yet becomes an empty one with this name. It is found again when it is moved nearby.
- `appearance_presets() -> dict`: Built-in and user appearances by name.
- `auto_drawing(source, standard='ISO', sheet=None) -> Drawing`: A finished drawing of a saved part or assembly.
- `bus_signals(name) -> list[str]`: The signals a bus's name stands for: D[0..7] is D0 to D7, D[7..0] the same from the other end, I2C{SDA SCL} is I2C.SDA and I2C.SCL, and commas put several together. Any other name stands for itself.
- `commands() -> list`: The ids run_command() takes.
- `documents() -> list`: Every open document.
- `electrical_parts() -> list`: Electrical standard parts and their presets in order. Sizes are in mm and wire areas in mm². The source names the catalogue dimensions. Other values are estimates for layout.
- `find_parts(text, most=20) -> list[LibraryPart]`: Components in which every word is found, the best first. Words are parts of names, makers' numbers, sizes and values: "10k 0603" finds resistors of that size, and placing one gives it the value 10k.
- `gerber(paths) -> GerberView`: Read a file, folder, ZIP or list of Gerber and drill files as a GerberView.
- `has_window() -> bool`: False in a headless run.
- `import_assembly(path, folder=None)`: Opens a STEP file as an assembly: a part file for each part it has, in `folder` (a new one beside it if left out), an assembly file for each sub-assembly, and one that puts them all where the STEP file does. Components keep the names they have there. bl.open() makes one part of it, with a body for each.
- `import_parts(files) -> list[LibraryPart]`: Read symbols, footprints and accompanying STEP files from one path, a list of paths or a ZIP. Returns unsaved LibraryPart objects. Check omitted and library_checks before saving. Files keep their owners' terms.
- `libraries() -> list[Library]`: The libraries of components: the program's own, yours, and those that were added.
- `library_part(name) -> LibraryPart`: A copy of the component with this name, from the first library that has it: yours, those that were added, the program's.
- `materials() -> dict`: The material library: {name: density in g/cm³}.
- `model_pins(file) -> dict`: Measures planar pin ends in a saved part or STEP file. Groups give zero-based end indices and pin numbers.
- `new_assembly(units=None)`: A new assembly.
- `new_board(units=None)`: A new circuit board (a preview: its file format may still change).
- `new_drawing(standard='ISO', sheet=None) -> Drawing`: A new drawing with an empty sheet. `standard`: "ISO" or "ANSI"; `sheet`: "A3", "ANSI B" ...
- `new_electrical(assembly=None) -> Electrical`: A new wiring project, optionally linked to a saved assembly or its file path.
- `new_part(units=None)`: A new part. `units`: "mm", "cm", "m" or "in" (what it shows; scripts always use mm).
- `open(path)`: Opens a .blpart, .blasm, .bldraw, .blpcb, .blelec, STEP, IGES, BREP, STL, OBJ or 3MF file; a DXF file as a part with the drawing in Sketch1 on the Front plane. A STEP assembly comes in as one part with a body for each component; see import_assembly().
- `run_command(id)`: Runs a command of the window, such as "view.fit"; commands() lists them.
- `save_appearance(name, value)`: Save a named appearance in the local preset library.
- `selection() -> list`: The faces and edges picked in the active document.
- `set_supplies(supplies: list[tuple[str, str]] | None)`: Keeps another list of supplies: (name, symbol) for each, in this order. None: the usual ones again.
- `slicers() -> list[str]`: Names of the programs this computer opens 3MF files with, for send_to_slicer(). Those that call themselves slicers come first; others can be viewers or anything else that was chosen for such a file once. An empty name selects the system default.
- `standard_parts() -> list`: The standard parts Assembly.insert_standard() makes: a list of {"standard", "name", "sizes", "has_length"}.
- `standard_symbols() -> dict`: The symbols for circuits that come with the program: their names and titles.
- `starter_packages() -> list[str]`: Names of built-in packages for LibraryPart.add_footprint(package=...). Check dimensions and pin order against your device.
- `status(text)`: Shows a text in the status bar.
- `supplies() -> list[tuple[str, str]]`: Your list of supplies to place: (name, symbol).
- `supply_symbols() -> dict`: The symbols a supply can have, those of your libraries among them: their names and titles.
- `symbol_from_pins(name, pins: collections.abc.Iterable, *, prefix='U', supply_apart=False)`: Makes a symbol from the pins of a data sheet, and returns it as a dictionary like a symbol file. Each pin is (number, name, kind, unit) or a dictionary with these keys; kind and unit may be left out, and a number may be a range such as "1-8". Supplies go to the top, grounds to the bottom, inputs to the left and outputs to the right, buses together. page.place() takes it, and LibraryPart(name, symbol=...).save() keeps it in a library. supply_apart: the supply and ground pins become a unit of their own, to be placed apart from the others.

### Document

An open part, assembly, drawing, circuit board or wiring project.

- `changed_on_disk`: Whether its file was written by something else since it was opened or saved here. save() then needs another name, or replace=True.
- `modified`
- `open`
- `path`: Its file; None before the first save.
- `scene` (can be set): Part or assembly settings. Assign any of environment (engineering, studio, outdoor, dark), ground, lights (list of dicts with type, color, position, direction, intensity and angle), cameras (name, eye, target, up, perspective, fov and scale) and camera (active name). Angles in degrees, positions in mm.
- `title`
- `units`: The length unit it shows: "mm", "cm", "m" or "in".
- `activate()`: Brings it to the front: active() gives it, and the window or an assistant's picture shows it.
- `close()`: Closes it. What was not saved is lost.
- `files() -> list`: The part and assembly files an assembly or a drawing is made of, those of its sub-assemblies too: a list of {"path", "used_by", "times", "missing", "outside": not in its own folder or below, "instead": why another file is used than the one it names, "unsaved": open here with changes that are not saved, "shown": "saved" or "edited", which of the two it shows}.
- `package(target) -> str`: Copies its saved file with every file it uses to a new folder, or into a .zip file: they use each other there and need nothing else. Files from outside its folder go to "Other Files". Returns the path of the copy. A missing file is an error.
- `rebuild()`: Builds everything again from scratch.
- `redo()`
- `render(path, width=1920, height=1080, samples=64, transparent=False, *, fit='view')`: Trace the current part or assembly view to PNG. Requires an open 3D window with ray tracing. An image of another shape than the window has all that the window shows (fit="view"), the whole model from that side ("model"), or the window's height and what goes beside it ("crop").
- `save(path=None, *, text=None, replace=False)`: Saves it, to `path` from now on if that is given. A part, circuit board or wiring project with text=True is written as plain text for version control (under the same kind of name); text=False goes back to the packed form. When the file was changed by something else since it was opened here (changed_on_disk), it is written over only with replace=True.
- `undo()`

### Part (also everything of Document)

A part document.

- `active_configuration` (can be set): Read or switch the current configuration by name.
- `bodies`
- `bounds`: ((xmin, ymin, zmin), (xmax, ymax, zmax)) of every body.
- `color` (can be set)
- `configurations`: A copy of the table, keyed by configuration name, with cell values as text.
- `connections`: The connection points and clips, with their pins worked out. Those of a circuit board are its connectors, by their references, with the signals of the board.
- `electrical` (can be set): Electrical data as a dictionary. Assign a copy with maker, number, description, kind (plug, socket, terminal or cable), series, mating_number, wire_sizes, terminals and accessories (lists of strings), and wires_per_pin. point selects a connection feature. pins uses the same labels as set_pins. separate=True writes beside a saved part or STEP file.
- `equations` (can be set): Variables and equations: {"Width": "40mm", "Sketch1.D1": "Width / 2"}. Set a whole new one to change them.
- `errors`: What did not build, and the equations and the configuration that do not work out, as texts.
- `external_references`: Links with id, feature, component, path of occurrence ids, assembly id, geometry, curve ids (curves), offset in mm, state and frozen.
- `features`: The history, in order.
- `harness_items`: Parts inside this harness, from its saved table snapshot. Cable length uses the longest core.
- `material` (can be set): A name from materials(), or (name, density in g/cm³).
- `properties` (can be set): The part's properties as a dictionary. Set a whole new one to change them. Set 'BOM Length' to a length with units or 'cut list' to count stock by length.
- `sketches`
- `values`: Every value that can be set: {"Extrude1.Depth": 20.0, "Sketch1.D1": 40.0 ...}
- `volume`: Of every body, mm³.
- `add_configuration(name, overrides: dict={}, *, check=True)`: Add a row. Keys are dimensions (numeric lengths in mm), variables, suppress:Feature, material or property:Name. For example, add_configuration('Short', {'Box1.Width': 20, 'suppress:Hole1': True}). It is built once, with a warning if something in it fails; check=False leaves that until it is chosen.
- `add_sheet_rule(material, thickness, radius, k_factor, *, relief='rectangle', relief_width=None, relief_depth=None, replace=False)`: Save a local material rule with rectangle, round or tear relief for future parts. replace=True changes the one there is for that material and thickness.
- `align_point_cloud(pairs: collections.abc.Iterable=(), iterations=30) -> dict`: Fit at least three (scan XYZ, part XYZ) pairs in mm and refine against visible faces. Omit pairs to refine the current pose. Use zero iterations for the picked fit alone. Returns how well it lies: rms, mean and max in mm of up to 10,000 points without the outliers (left out of the fit), and whether it settled. Warns when the sizes or the distances say that it cannot be right.
- `appearance(target=None)`: The appearance assigned here, or None if inherited.
- `axis(ref, plane2=None, name="") -> Feature`: An axis from an edge or face, or where two planes cross.
- `base_flange(sketch: Sketch, thickness=1.0, radius=None, *, k_factor=None, material="", depth=20.0, side='outside', relief="", relief_width=None, relief_depth=None, name="") -> Feature`: Create the sheet from a closed outline or extrude an open profile by depth. Side is outside, inside or centre. A material and thickness select a preset from sheet_rules(); a radius, K-factor or relief given with them goes before it. Without a preset the radius is 1 mm, the K-factor 0.42 and the relief a rectangle.
- `bend_table() -> list`: Rows of the flat pattern's bend table in degrees and mm, with model-space bend lines.
- `board(outline: list, thickness, *, holes: list=(), placements: list=(), cutouts: list=(), areas: list=(), models: dict={}, replace: Feature | None=None, name="") -> Feature`: Make a Board feature in millimetres, or update one with replace=feature. Give the outline and each cut-out as a closed walk of (edge_id, x, y) starts. Append a point (x, y) on an arc to its start. Keep edge ids unique across walks. Holes are (name, x, y, diameter[, plated]). Each placement is a dict with reference, at=(x,y), box=((xmin,ymin),(xmax,ymax)) and height. Optional keys are value, angle in degrees, bottom, pins=[(number, signal, (x,y))] and body, a key in models mapping names to local solid bodies in place of boxes. An area has a boundary walk, optional bottom and optional height for a height limit. Omit height for a keep-out.
- `board_faces(name, **filters) -> list[Face]`: The faces of a circuit board by name: "top", "bottom", a hole such as "H1" or "J1.2", or a part by its reference, "J1". Filters as for faces().
- `board_from_file(path, *, parts=True, minimum_height=0.0, bottom_up=False, heights: dict={}, models=None, height=2.0, vias=False, plate=0, library=None) -> Feature`: Read an open board file, a STEP board or a pair of IDF files into a linked feature. For STEP, plate=0 detects the plate or reports the candidate solid numbers. Pass one to choose it. Check board_parts for guessed references. For IDF give the .emn or .bdf, and library=the .emp or .ldf if it lies elsewhere. Set parts=False for the plate alone. For an open board file give a STEP models folder and estimated box heights in mm by footprint kind. height is the fallback estimate. vias=True drills them too.
- `bosses_on(board, holes: list[str]=(), *, base: Face | None=None, diameter=8.0, size='M3', keep_missing=False, replace: Feature | None=None) -> Feature`: Add mounting bosses up to the board underside at named holes (default all fixing holes). Omit base for the nearest parallel support below the first hole. Check the trial diameter and screw size.
- `boundary_surface(curves: list, *, tangent=None, ends='nearest', name="") -> Feature`: Span two rails or a loop of two to four curves from sketches or edges. Pass adjacent faces for tangency. Two open rails are joined at the ends that are nearest, which a change of size can swap: ends="same" joins start to start and "opposite" start to end, by the way they were drawn, whatever the sizes.
- `box(width, depth, height, *, on='Front', at=None, angle=0.0, reverse=False, cut=False, merge=True, name="") -> Feature`: A box centred on its base. Give the centre as (x, y) on a plane or flat face. Turn by angle in degrees.
- `break_reference(id)`: Keep the geometry and remove its link to the assembly.
- `chamfer(edges, distance, distance2=None, angle=None, *, flip=False, name="") -> Feature`: Bevels edges, all edges of faces, or of what features made. With one distance both sides are cut back as far. With distance2 the second face is cut back by it, and with angle (degrees, measured from the first face) by what the angle makes. The first face is the flat one where the other is not, and otherwise the one that most of the edges given run round (give a face instead of its edges to choose it); flip=True swaps the two.
- `circular_pattern(what, axis, count, angle=360.0, *, skip: list[int]=[], name="") -> Feature`: Copies round an axis, evenly all the way round, or over `angle` with the last one at its end. A fillet or chamfer among the features is put on the same edges of each copy. skip lists the numbers of copies to leave out; the original is 0.
- `clip_point(at, direction=None, *, up=None, largest=None, straight=5.0, follow=None, name="", separate=False) -> Feature`: Says where wires pass through a clip. largest is the thickest bundle it holds: the diameter of the round face or edge given, unless you say another. separate=True saves the clip outside the source file.
- `combine(target: Body, tools, op='add', *, keep_tools=False, name="") -> Feature`: Joins the bodies `tools` to the body `target` (op="add"), cuts them out of it ("subtract") or keeps what they have in common ("common"). The tools go, unless keep_tools=True.
- `compare_point_cloud(*, signed=False) -> dict`: Distances to the visible faces in scan order, their max, mean and rms in mm, and the farthest point outside the part and inside it. signed=True makes the distances inside negative.
- `cone(bottom_diameter, height, top_diameter=0.0, *, on='Front', at=None, angle=0.0, reverse=False, cut=False, merge=True, name="") -> Feature`: A cone from the base centre. Leave top_diameter at zero for a point.
- `connection_point(at, direction=None, *, up=None, last=None, per_row=None, rows=1, numbering='rows', first_number=1, pins=None, straight=5.0, follow=None, name="", separate=False, allowance=0.0) -> Feature`: The allowance adds insertion length beyond the pin. Says where wires go into a connector, at a face, an edge, a reference point or (x, y, z). direction is the way they leave (from the face or edge if not given), up squares the pins up. For more pins give the one in the far corner as last, how many a row has and how many rows: numbering="rows" counts row by row, "zigzag" from row to row, "around" there and back like a chip. pins is a list with the name of each, or dicts with number, name and signal. straight is how far a wire runs straight before it bends. follow=False keeps the numbers when the model changes; that is what happens on a body from a file unless follow=True. separate=True saves the points outside the source file.
- `convert_sheet(fixed, rips=None, *, thickness=1.0, radius=1.0, k_factor=0.42, gap=0.5, name="") -> Feature`: Convert a uniform thin solid. Pick a flat base and the square wall corners to rip.
- `coordinate_system(origin=None, x='X', z='Z', name="") -> Feature`: A coordinate system at a reference point or the part origin, with X and Z given by axes.
- `curvature(face: Face, u, v) -> dict`: Principal, mean and Gaussian curvature at surface parameters u and v. Convex is positive.
- `curvature_comb(edge: Edge, samples=32) -> list`: Pairs of points (mm) and curvature vectors (1/mm) at equal distances along an edge.
- `curvature_map(shape, kind='mean') -> dict`: Sample mean, gaussian, minimum or maximum curvature on a face or body. Returns min, max, mean and rms.
- `cut(sketch: Sketch, depth=None, *, reverse=False, mid_plane=False, up_to=None, thin=None, thin_side='both', cap_ends=False, name="") -> Feature`: Cuts through everything unless given a depth or limit. Use thin, thin_side and cap_ends as in extrude.
- `cut_list() -> list`: Group structural members by section, stock length in mm and end angles from square in degrees. 'cuts' says how the two ends lie to each other: 'parallel' (the piece is a parallelogram), 'opposed' (a trapezium), 'turned' (cut over different sides), 'one end' or 'square'; 'across 40' is the size of the section that the angle is seen on, and the second hand of a piece that has two is 'mirrored'.
- `cylinder(diameter, height, *, on='Front', at=None, angle=0.0, reverse=False, cut=False, merge=True, name="") -> Feature`: A cylinder from the base centre along the plane normal. Use reverse=True to go into a face.
- `delete_configuration(name)`: Remove a row. Deleting the active row activates the first remaining row.
- `delete_faces(faces, *, heal=True, name="") -> Feature`: Remove a detail and heal its neighbours. Use heal=False to leave an open surface body.
- `delete_section(name)`: Remove a saved section as one undo step.
- `deviation(source: Body, target: Body, *, signed=False) -> dict`: Sample the distance from source to the surface of target in mm. Returns min, max, area-weighted mean and rms. signed=True makes what lies inside the target negative, so min is the deepest and max the proudest place.
- `dogbones(faces, tool_diameter, *, name="") -> Feature`: Relieve the inside corners a round milling tool leaves rounded: every inside corner of the face's body that runs square to the face (the side the tool comes from) gets a hole of the tool's diameter through it, so square-cornered parts fit.
- `dome(faces, height, *, continuous=False, name="") -> Feature`: Raise an elliptical cap on one flat face or a list of faces. A negative height makes a dent. Use continuous=True for a smooth join to upright flat or cylindrical sides.
- `draft(faces, neutral: Face, angle, *, reverse=False, name="") -> Feature`: Tilts faces about where they meet the neutral face.
- `draft_analysis(body: Body, pull='Z', angle=3.0) -> dict`: Group face names by draft in degrees along an axis, direction, plane normal or flat face normal.
- `edge_at(point) -> Edge`: The edge nearest to a point.
- `edge_flange(edges, length, angle=90.0, *, position='bend_outside', radius=0.0, reverse=False, start=0.0, end=0.0, gap=0.5, name="") -> Feature`: Bend one or more edges and add a straight length. Use inside, outside or bend_outside. Zero radius follows the base rules. Start and end offsets leave reliefs.
- `edges(**filters) -> list[Edge]`: Edges of every body. Filters: type="line", parallel_to="Z", radius=, diameter=.
- `emboss(sketch: Sketch, face: Face, height=1.0, *, name="") -> Feature`: Raise a sketch's closed shapes and text from a face: a flat face parallel to the sketch, or a cylinder whose axis lies along the sketch plane, round which they wrap on the side the sketch's normal points to.
- `end_cap(member: Body, thickness, *, start=False, inset=0.0, chamfer=0.0, name="") -> Feature`: Cap an open end of a hollow member with a separate plate: a tube, a pipe or a section drawn with an opening. `inset`, less than the wall, is measured from the outside edges; `chamfer` cuts square corners.
- `engrave(sketch: Sketch, face: Face, depth=0.5, *, name="") -> Feature`: Cut a sketch's closed shapes and text into a face, flat or cylindrical, as for emboss.
- `export(path, quality="", tolerance=None, *, at_origin=False) -> dict`: Writes the visible bodies as .step, .iges, .brep, .stl, .obj, .glb or .3mf. `quality` of a mesh: "coarse", "normal", "fine", which go with the part's size; or `tolerance`: how many mm it may be from the shape at the most. at_origin=True moves it to the origin, for a mesh of a part far from it. Returns what was written: {"path", "bodies", "shapes": different ones among them, "triangles" of a mesh, "moved": (x, y, z) with at_origin}.
- `export_board_outline(source, path, *, origin=None, layers=None)`: Export a sketch, flat face or board as true-size DXF. Set origin=(x,y) in mm from the sketch or board origin or the projected face's lower left. layers names the outline, cut-outs, holes and keep-outs in order.
- `export_configurations(path)`: Write the configuration table to CSV. Blank cells inherit the part value.
- `export_flat(path)`: Write a full-size DXF in mm on OUTLINE, BEND_UP, BEND_DOWN and GRAIN layers.
- `extend_surface(edges, distance, *, linear=False, name="") -> Feature`: Extend free edges of one sheet along its surface or in straight tangent lines.
- `extrude(sketch: Sketch, depth=None, *, cut=False, mid_plane=False, reverse=False, depth2=None, draft=None, merge=True, up_to=None, thin=None, thin_side='both', cap_ends=False, name="") -> Feature`: Extrudes a sketch. Use depth2 for the other direction or up_to for a face or plane. Set thin to the total wall thickness. thin_side='both' centres it, 'first' grows right along an open chain or outside a loop, 'second' grows left or inside. cap_ends closes both ends of a closed profile with the same thickness.
- `extruded_surface(sketch: Sketch, depth=None, *, depth2=0.0, reverse=False, up_to=None, name="") -> Feature`: Extrude an open or closed chain by depth or up to a face. depth2 extends the opposite side.
- `face_at(point) -> Face`: The face nearest to a point.
- `face_fillet(faces1, faces2, radius, *, end_radius=None, setback=None, name="") -> Feature`: Rounds where faces of the first set meet faces of the second (a face or a list on each side).
- `faces(**filters) -> list[Face]`: Faces of every body. Filters: type="plane", normal="+Z", parallel_to="X" (their axis), radius=, diameter=.
- `feature(name) -> Feature`
- `fillet(edges, radius, *, end_radius=None, setback=None, name="") -> Feature`: Rounds edges, all edges of faces, or of what features made. With end_radius the radius goes from radius at the start of each chain of edges to end_radius at its end, slowly at first and at last. With setback, each corner where three or more of the edges meet is cut back that far from its vertex and closed by one smooth patch.
- `find_pins() -> list`: Suggest groups of pin faces or holes. Each dictionary gives the index, positions, direction, size and pitch in mm. Does not add points. Ask again after changing the shape.
- `flat_pattern(fixed=None, *, grain=0.0, name="") -> Feature`: Develop a blank without changing the folded body. Hold a planar face or the largest flat face. Grain is in degrees from the blank's X direction.
- `fold(*, name="") -> Feature`: Restore the open bends, carrying cuts back around them.
- `freeze_all_references(freeze=True)`: Freeze all links or pass False to resume updates.
- `freeze_reference(id, freeze=True)`: Hold one link at its last geometry. Pass False to update again.
- `gusset(first: Body, second: Body, size, thickness, *, position=0.0, clip=0.0, name="") -> Feature`: Add a triangular gusset between two members. Clip both tips for a polygon.
- `helix(sketch: Sketch, pitch=None, turns=None, height=None, *, taper=0.0, start_angle=0.0, clockwise=False, reverse=False, name="") -> Feature`: A helix starting on the one circle of the sketch and rising along its normal (below it with reverse=True). Give two of pitch, turns and height. taper in degrees widens it as it rises; start_angle turns its start round from the sketch's x axis; clockwise=True makes it left-handed. A path for sweeps and pipes.
- `hem(edges, length=6.0, *, kind='open', angle=None, radius=None, reverse=False, gap=None, name="") -> Feature`: Turn back free edges. An open hem leaves a gap between the two layers (twice the bend radius), a closed one lies flat, a teardrop leaves a gap at its tip (0.5 mm) and a rolled one turns by an angle (270 degrees).
- `hole(face=None, positions=None, *, sketch=None, kind='simple', size=None, diameter=None, depth=None, inch=False, name="") -> Feature`: Holes at positions (x, y) on a face, or at the points of a sketch. `kind`: "simple", "counterbore", "countersink" or "tapped"; `size`: "M6", "1/4" ..., and for a tapped hole also "M10x1.25", "3/8-24 UNF" or "G1/4" (a pipe port); `diameter`: of a simple hole without a size, and with a size of the hole below a counterbore or countersink or before tapping, where it is not to be the table's; through everything without a depth. Circles in a sketch that has points are not drilled.
- `import_board(outline, drills=None) -> Sketch`: Import the selected Gerber outline layer and optional Excellon drills as a front-plane sketch.
- `import_configurations(path)`: Replace the table from a CSV file as spreadsheets write it, with commas, semicolons or tabs. The first column is Configuration.
- `insert(path)`: Adds the bodies of a STEP, IGES, BREP, STL, OBJ or 3MF file.
- `insert_point_cloud(path) -> int`: Replace the reference scan with XYZ, PLY or ASCII PCD points in mm. Return the point count. XYZ accepts a header such as x y z nx ny nz r g b with byte colours.
- `intersection_curve(faces, other, *, name="") -> Feature`: Where faces meet a plane ("Front", "Top", "Right" or a plane feature) or other faces: the curves along it.
- `jog(line: Sketch, height, angle=90.0, *, fixed_other=False, reverse=False, radius=0.0, name="") -> Feature`: Offset the sheet by height with two opposite bends along a sketch line.
- `joint(first: Body, second: Body, *, fingers=5, clearance=0.0, flip=False, name="") -> Feature`: Join two plates that run into each other: where they overlap is cut into fingers that go to one plate and the other in turn. A finger joint at a corner; tabs and slots where one plate's edge runs into the other. The end fingers stay on the first plate (the second with flip=True). Each slot is `clearance` longer than its finger.
- `knit_surface(bodies: list, *, tolerance=0.001, solid=False, name="") -> Feature`: Join sheets that meet within the gap tolerance. Use solid=True to require a closed solid.
- `linear_pattern(what, direction, spacing, count, *, direction2=None, spacing2=None, count2=None, reverse=False, reverse2=False, skip: list[int]=[], name="") -> Feature`: Copies features or bodies (None: every body) in rows. A fillet or chamfer among the features is put on the same edges of each copy. count2 (default 2) rows along direction2. skip lists the numbers of copies to leave out, counted from the original (0) along the first direction, then row by row.
- `lip_groove(face: Face, edges, width, height, *, mate=None, clearance=0.2, outside=False, groove_only=False, name="") -> Feature`: Raise a lip along joined edges and optionally cut the mating body. The outside lip is flush, the inside lip inset by one width. Use groove_only on a single body to cut into the face.
- `loft(profiles: list[Sketch], *, rails: list=(), cut=False, ruled=False, merge=True, name="") -> Feature`: A solid through the closed contours of the sketches in order, with smooth sides or, with ruled, flat ones. Between them the sides follow the rails: sketches or curves that touch every profile.
- `lofted_surface(profiles: list, *, rails: list=(), ruled=False, name="") -> Feature`: Loft a sheet through sketches or model edges in order. Use ruled=True for straight spans. Between the profiles the sheet follows the rails: sketches or curves that touch every one.
- `mass_properties() -> dict`: {"volume": mm³, "area": mm², "mass": g (None without a material), "center": (x, y, z), "inertia": three rows of the tensor about the center along the axes, g·mm² (None without a material)} of the visible bodies, as in assemblies and parts lists.
- `minimum_distance(first, second) -> dict`: Minimum distance and closest points first and second on bodies, faces or edges, in mm.
- `mirror(plane, features=None, *, bodies=None, merge=True, name="") -> Feature`: Mirrors features, or bodies (every body without either).
- `mitre_flange(profile: Sketch, edges, *, gap=0.5, radius=0.0, reverse=False, name="") -> Feature`: Carry straight sketch legs along adjoining edges, mitring the corners. Sketch X points out from the edge, Y towards the selected skin.
- `mounting_boss(face: Face, positions=None, *, sketch=None, size='M3', pin=False, diameter=8.0, height=8.0, draft=1.0, fillet=0.5, pin_height=3.0, ribs=0, rib_thickness=1.0, rib_height=4.0, rib_length=5.0, to_walls=False, direction=0.0, name="") -> Feature`: Add drafted bosses at face positions or sketch points. Size selects a clearance hole or nominal pin. Ribs run radially from direction in degrees, by rib_length or to the first wall.
- `move(bodies, by=(0, 0, 0), *, axis='Z', angle=0.0, copy=False, name="") -> Feature`: Turns bodies about an axis, then moves them; copy=True leaves the originals.
- `move_faces(faces, by: list=(0, 0, 0), *, axis='Z', angle=0.0, name="") -> Feature`: Turn faces about the given axis in degrees, then translate by (dx, dy, dz).
- `offset_faces(faces, distance, *, name="") -> Feature`: Offset faces along their outward normals. A positive offset shrinks a bore.
- `offset_surface(faces, distance=0.0, *, reverse=False, name="") -> Feature`: Copy one or more faces at a signed distance along their normals. Zero makes an independent copy.
- `openings(board, connectors: list[str], *, wall: Face, clearance=0.3, shape='rectangle', radius=0.0, step=0.0, chamfer=0.0, direction='auto', keep_missing=True, replace: Feature | None=None) -> Feature`: Cut a housing wall for board component references. Pick the outside face. Use rectangle, round (around the projected profile) or outline. Auto uses the local axis nearest the wall normal. Give the corner radius for rectangles and an optional equal-width outside step or chamfer. Pass replace to revise the list. Check feature.message for missing or short connectors.
- `patch_surface(edges, *, tangent=None, points: list=(), guides: list=(), name="") -> Feature`: Fill a loop of edges. Supply tangent faces, points (XYZ triples in mm or reference points) and guide sketches.
- `pattern(what, *, path=None, fill=None, count=None, spacing=None, turn=False, reverse=False, layout='square', angle=None, margin=None, skip: list[int]=[], merge=True, name="") -> Feature`: Copy features or bodies along a path sketch or connected model edges. The original is at station zero. Give count (default 3) and optionally spacing, otherwise use the whole path. Use turn=True to follow its tangent. Or fill a flat face or closed sketch with features on a 'square' or 'staggered' grid or 'rings' centred on the seed. Set spacing (default 10 mm), angle, boundary margin and optionally a count limit. Count includes the original, skip lists copy numbers starting at 1. Use merge=False for separate body copies.
- `pipe(path, outer_diameter, wall=0.0, *, on=None, at=None, angle=0.0, cut=False, merge=True, name="") -> Feature`: A pipe along a sketch, a curve (such as a helix), an edge or a chain of edges. Zero wall makes a rod. Give on or at to relocate its start.
- `planar_surface(boundary, *, name="") -> Feature`: Make a planar surface from a closed sketch or a loop of model edges.
- `plane(base, distance=None, *, axis=None, angle=None, flip=False, name="") -> Feature`: A plane at a distance from another, or turned from it about an axis (45 degrees without an angle).
- `profiles() -> list[str]`: Names of the built-in metric and inch structural sections.
- `project_curve(sketch: Sketch, faces, *, name="") -> Feature`: The sketch's curves projected along its normal (both ways) onto a face or faces: curves lying on them.
- `push_pull(face, distance, *, tangent=True, name="") -> Feature`: Move a planar face along its normal. Positive extends the solid, negative shortens it. Rounds that run smoothly into the face go with it; tangent=False moves the face alone.
- `reference_point(at, name="") -> Feature`: A reference point at (x, y, z) in mm, independent of imported faces.
- `remove_sheet_rule(material, thickness)`: Remove a rule add_sheet_rule() saved. Parts made with it keep their sizes.
- `rename_variable(name, to)`: Gives a variable of `equations` another name, in the equations and configurations that use it too.
- `replace_face(faces, target, *, name="") -> Feature`: Extend or trim the neighbouring faces to another face, plane or single-face surface body.
- `revolve(sketch: Sketch, axis=None, angle=360.0, *, cut=False, mid_plane=False, reverse=False, merge=True, thin=None, thin_side='both', cap_ends=False, name="") -> Feature`: Turns a sketch about a line, axis or edge. Defaults to the first construction line. Use thin and thin_side as in extrude. cap_ends closes both ends of a partial turn of a closed loop.
- `revolved_surface(sketch: Sketch, axis=None, angle=360.0, *, reverse=False, name="") -> Feature`: Revolve a sketch about a line or axis, by default the sketch centreline. The angle is in degrees.
- `rib(sketch: Sketch, thickness, *, side='both', normal=False, reverse=False, draft=0.0, name="") -> Feature`: Grow an open chain of lines or arcs to the body. Growth is to the right of the chord from start to end, or along the sketch normal with normal=True. Reverse flips growth. Use side='first', 'second' or 'both' (centred). Draft widens both sides towards the body in degrees.
- `route(from_, to, wire, through: collections.abc.Iterable=(), smooth=True, bend_radius=0.0, *, individual=False, colour="", replace: Feature | None=None, name="") -> Feature`: Sweep a wire or cable between connection points. Give a feature or name, (feature, pin number), or (component, name, pin number) for another part in the assembly. Through points are clips or (component, clip name). Free (x, y, z) points work anywhere. Give a library name such as 'UL 1007 24 AWG' or a list for a bundle. individual=True draws separate wires. colour can be RD or GNYE, for example. smooth=False rounds straight runs. bend_radius in mm can increase the fixed bend from the data sheet. Tight bends give a warning. Pass replace=feature to edit.
- `route_along(paths=None, slack=3.0, *, wires=None, rules: dict={}, penalty=None, reach=None, replace_manual=False, preview=False, feature=None) -> dict`: Route harness wires through stretches (start, end, diameter limit) or dictionaries with name, diameter, use and either from/to, line or sketch. Ends are points or local clips. None reuses saved paths. Use normal, preferred, locked or forbidden on stretches or in rules keyed by wire number or zero-based index. wires selects a subset. penalty is the relative cost outside, reach the longest approach in mm, slack a percentage. Hand routes need replace_manual=True. Returns lengths and diameters in mm. preview=True checks the proposal without changing the part.
- `ruled_surface(edges, length, *, direction=None, face=None, tangent=False, reverse=False, name="") -> Feature`: Extend edges along a direction (default Z) or normal to a face. Use tangent=True along the face.
- `save_profile(sketch: Sketch, file)`: Save a closed section sketch as a .blprofile file. Its origin locates the section.
- `save_section(name, on='Front', offset=0.0, *, flip=False, cap=True)`: Save or update a named section at a plane or flat face with a signed offset in mm.
- `scale(bodies, factor, *, about='origin', name="") -> Feature`: Scale one or more bodies by a positive factor or (fx, fy, fz). Use about='origin', 'centre' for each body's centre of mass, a reference point or (x, y, z). Drive Factor or FactorX, FactorY and FactorZ with equations or set_value.
- `section_views() -> dict`: Saved section settings keyed by name.
- `send_to_slicer(handler="")`: Open the visible bodies as a temporary 3MF in a registered handler or the system default.
- `set_appearance(value, target=None)`: Apply a preset name or a dict of color (#rrggbb), metalness, roughness, transparency, refraction and emission to the part, a body or a face. None clears the override.
- `set_configuration(name, overrides: dict, *, check=True)`: Replace the overrides of a row. Omitted cells inherit the part values. `check` as in add_configuration().
- `set_cut_defaults(**filters)`: Set harness overrides for start, end, slack percent, step or moving. None restores inheritance.
- `set_pins(connection: Feature, pins)`: Names the pins of a connection point again, as pins does in connection_point().
- `set_value(name, value)`: Changes one of `values`: set_value("Extrude1.Depth", 25); or a variable of `equations`: set_value("Width", 80).
- `share(path) -> dict`: Save visible bodies and appearances in a local .blview file for the browser. Returns what is in it: {"path", "bodies", "shapes": different ones among them}.
- `sheet_bends() -> list`: Current bend face names, axes, angles in degrees, dimensions in mm and K-factors.
- `sheet_corner(edges, kind='open', gap=0.5, *, name="") -> Feature`: Trim or extend two free wall ends for an open, butt_first, butt_second or overlap corner.
- `sheet_rules() -> list`: Built-in and user rules by material and thickness; user is True for those add_sheet_rule() added.
- `shell(open_faces, thickness, *, outward=False, name="") -> Feature`: Hollows the body, open at the faces given.
- `show_section(name=None) -> dict`: Return a saved section and show it in the window. Omit the name to clear the cut.
- `sketch(on='Front', name="") -> Sketch`: A new sketch on "Front", "Top", "Right", a plane feature or a flat face.
- `sketched_bend(line: Sketch, angle, *, fixed_other=False, reverse=False, radius=0.0, name="") -> Feature`: Bend across a straight sketch line. Set fixed_other to keep the opposite side fixed.
- `snap_hook(face: Face, at, direction=0.0, *, length=12.0, width=5.0, root_thickness=2.0, tip_thickness=1.0, catch_depth=1.5, catch_angle=45.0, name="") -> Feature`: Place a tapered hook at (x, y) on a flat face. Direction is the catch angle from the face X axis in degrees. Catch_angle is the entry ramp angle above the face.
- `snap_hook_groove(hook: Feature, body: Body, clearance=0.2, *, name="") -> Feature`: Cut a pocket around the hook in a mating body. Clearance is measured normal to its sides.
- `sphere(diameter, *, on='Front', at=None, angle=0.0, cut=False, merge=True, name="") -> Feature`: A sphere centred at (x, y) on a plane or flat face.
- `spiral(sketch: Sketch, pitch, turns, *, start_angle=0.0, clockwise=False, name="") -> Feature`: A flat spiral in the sketch's plane starting on its one circle, each turn pitch further out (inwards for a negative pitch). A path for sweeps and pipes.
- `split_body(bodies, cutter, *, keep=None, name="") -> Feature`: Split a body or list of bodies with a plane, flat face or sketch extended both ways. Keep all pieces or give one-based numbers in keep, in body order then along the plane normal or sketch X and Y. Bodies the cutter misses are unchanged.
- `split_faces(faces, cutter, *, name="") -> Feature`: Divide a face or list of faces by a plane or a sketch projected along its normal. The body stays in one piece.
- `spring(coil_diameter, wire_diameter, pitch, turns, *, left_hand=False, on='Front', at=None, angle=0.0, reverse=False, cut=False, merge=True, name="") -> Feature`: A helical spring. Measure coil_diameter to the wire centre. Turns may be fractional.
- `structural_member(paths, profile, *, corner='mitre', gap=0.0, angle=0.0, at: list=(0, 0), rounded=True, name="") -> Feature`: Make one member per line or arc of one or more sketches. Use a profile name or file. Straight corners take mitre, first or second through, or separate. Locate at a section point and turn in degrees. Tubes and rolled sections have the rounded corners they have in reality; rounded=False makes them sharp.
- `sweep(profile: Sketch, path, *, cut=False, keep_normal=False, merge=True, name="") -> Feature`: Sweeps the closed contours of the profile sketch along a path: a sketch, or a curve such as a helix. The profile turns with the path, about the axis of a helix, and meets in a mitre at corners; keep_normal=True keeps it as it was drawn.
- `swept_surface(profile: Sketch, path, *, keep_normal=False, name="") -> Feature`: Sweep a profile sketch along a sketch, a curve or joined model edges. keep_normal fixes its orientation.
- `tab(sketch: Sketch, *, reverse=False, name="") -> Feature`: Join a closed outline to the sheet, one thickness along the sketch normal or its reverse.
- `thicken_surface(body: Body, thickness, *, reverse=False, both=False, merge=False, cut=False, name="") -> Feature`: Turn a sheet into a solid. Reverse the side or split the total thickness equally on both sides. By default make a new body. Use merge or cut to change the solids it touches.
- `thread(face: Face, size=None, *, diameter=None, pitch=None, length=None, offset=0.0, clearance=0.0, left_hand=False, flip=False, name="") -> Feature`: A modelled thread on a shaft or in a hole: its cylindrical face. size is a standard one ("M6", "M10x1.25", "1/4-20", "3/8-24 UNF", "G1/4"), as for hole(); without it, the metric size that suits the face, or a custom diameter and pitch. It starts at one end of the face (the other with flip=True), offset from it, and runs its whole length or length: out of an end with nothing beyond it, and up to a shoulder, the floor of a hole or its own end elsewhere. clearance adds play for 3D printing.
- `torus(ring_diameter, tube_diameter, *, on='Front', at=None, angle=0.0, cut=False, merge=True, name="") -> Feature`: A torus centred on the plane. Measure ring_diameter through the centres of the tube.
- `trim_extend(member: Body, to, *, start=False, gap=0.0, name="") -> Feature`: Trim or extend the end of a straight member to another member or flat face, leaving a weld gap.
- `trim_surface(body: Body, cutter, pieces: list[int]=[1], *, remove=False, name="") -> Feature`: Trim a sheet with a plane, sketch or body. Keep numbered pieces (from 1) or remove them. Plane cuts count from the negative side, sketch cuts along sketch X then Y, body cuts along Z then X and Y.
- `unfold(bends: list[int]=[], *, fixed=None, name="") -> Feature`: Open numbered bends to work on the sheet. The default opens all bends.
- `untrim_surface(face: Face, *, holes_only=False, name="") -> Feature`: Restore the face bounds or just fill inner holes. A face of a solid makes a new sheet.
- `use_pin_group(index, *, omit: list[int]=[], reverse=False, numbering='rows', first_number=1, separate=False, name="") -> Feature`: Accept a find_pins() group. omit lists zero-based indices in positions. reverse flips the wire direction. Use separate=True to keep the points beside the source part or STEP file, or in your folder if read-only.
- `web(sketch: Sketch, thickness, *, side='both', normal=False, reverse=False, draft=0.0, name="") -> Feature`: Bridge two walls with a rib. Put the open sketch ends on the walls. Growth stops at the floor or at the end of the shorter wall. The options are the same as for rib.

### Sketch

A sketch of a part. Coordinates are in the sketch, from its origin.

- `curves`
- `dimensions`
- `name` (can be set)
- `origin`: The sketch's origin, a fixed point.
- `patterns`
- `points`: The points drawn on their own.
- `status`: "fully defined", "under defined" or "over defined".
- `texts`
- `visible` (can be set)
- `add_found_relations(within=0.0, coincident=True, horizontal=True, vertical=True, tangent=True, concentric=True) -> int`: Adds the relations the whole sketch's geometry already has: ends and points that meet, level and upright lines, lines and arcs that join smoothly, circles and arcs round one centre. within: how far off (mm) they may be and still be related. Relations the sketch has or that follow from the others are left out. Returns how many were added.
- `arc(center, start, end, construction=False) -> Entity`: Counter-clockwise from start to end.
- `circle(center, radius=None, diameter=None, construction=False) -> Entity`
- `circular_pattern(items, count=6, center=None, angle=360.0) -> Pattern`: Copies of items (curves and sketch points) round center (the origin by default; a point, (x, y) or a circle, arc or ellipse, its centre): count places, the seed's counted, over angle degrees counter-clockwise (negative: clockwise). 360 spaces them evenly round; less puts the last one at the end. Each copy follows its seed.
- `coincident(point: Entity, other: Entity)`: Holds a point on another point or on a curve.
- `collinear(*args)`
- `concentric(*args)`
- `conic(start, apex, end, rho=0.5, construction=False) -> Entity`: A conic from start to end, tangent there to the lines to apex. rho, between 0 and 1, is how far it swells towards the apex: below 0.5 a piece of an ellipse, 0.5 a parabola, above a piece of a hyperbola. Points that are sketch points are joined to them.
- `curvature(*args)`
- `delete(*args)`: Deletes entities, patterns, texts and dimensions of the sketch, or lists of them, all in one step: the part is built again once, and undo brings all of it back.
- `dimension(a: Entity, b=None, value=None, direction="") -> Dimension`: dimension(line, 40), dimension(circle, 10) (its diameter), dimension(a, b, 25): a distance, or the angle between two lines. Without a value it takes what is there.
- `ellipse(center, major, minor, start=None, end=None, construction=False) -> Entity`: An ellipse round center. major is where one half axis ends, (x, y) or a point; minor is the length of the other, at right angles to it. With start and end, only the part counter-clockwise from start to end, each put where the ray from the centre through it meets the ellipse. Points that are sketch points are joined to them.
- `equal(*args)`
- `export(path, *, construction=False)`: Saves the sketch's curves as a DXF or SVG file (by the suffix), in millimetres; construction geometry too with construction=True.
- `fillet(corner: Entity, radius) -> Entity`: Rounds the corner of two lines, two arcs or one of each, given an end point there.
- `fix(*args)`: Holds points or curves where they are.
- `horizontal(*args)`: Lines, or two points.
- `import_dxf(path) -> list[Entity]`: Adds the lines, arcs, circles, ellipses and splines of a DXF file, in millimetres, at the sketch's origin. Ends that meet are joined; a warning says what was left out (text, hatches, dimensions). Returns the new entities.
- `import_svg(path) -> list[Entity]`: Adds the paths, lines, rectangles, circles, ellipses and polygons of an SVG drawing at its true size (pixels at 96 to the inch), y up, its origin at the sketch's. Arcs stay arcs, Bezier curves become splines, and ends that meet are joined. Text and pictures are left out, with a warning. Returns the new entities.
- `line(start, end, construction=False) -> Entity`: From place to place: (x, y), or a point of the sketch, such as the end of another line, to be joined to.
- `linear_pattern(items, spacing, count=3, direction=0.0, spacing2=None, count2=1, direction2=90.0) -> Pattern`: Copies of items (curves and sketch points) in a row: count places (the seed's counted) spacing apart along direction, a line to follow or an angle in degrees. count2 rows of them stack spacing2 apart along direction2. Each copy follows its seed, so dimensions of the seed change them all.
- `midpoint(*args)`
- `mirror(items: list[Entity], axis: Entity) -> list[Entity]`
- `offset(curves: list[Entity], distance) -> list[Entity]`
- `parallel(*args)`
- `perpendicular(*args)`
- `point(at, construction=False) -> Entity`
- `polygon(center, vertex, sides) -> list[Entity]`: A regular polygon. Returns its sides, then its construction circle.
- `polyline(points: list, closed=False, construction=False) -> list[Entity]`: Lines from point to point, joined at their ends.
- `rectangle(corner, opposite, construction=False) -> Rectangle`
- `rectangle_center(center, width, height, construction=False) -> Rectangle`
- `slot(center1, center2, width) -> list[Entity]`: A straight slot. Returns its two arcs, its two lines and its centreline.
- `spline(points: list, through=True, degree=3, closed=False, start_tangent=None, end_tangent=None, construction=False) -> Entity`: A smooth curve through the points, or with through=False one drawn towards them as control points (it starts and ends at the first and last). Degree 3 or 5 through points, 2 to 5 by control points. start_tangent and end_tangent, directions (dx, dy), set the way it leaves its start and reaches its end, with tangent handles there. Points that are sketch points are joined to them.
- `symmetric(*args)`
- `tangent(*args)`
- `text(words, at=None, along=None, height=None, font="", bold=False, italic=False, angle=None, align='left', flip=False, construction=False) -> Text`: Words whose letters are closed curves from an installed font, ready to extrude or cut. Give at, where the first line starts ((x, y) or a point, joined to it), or along, a line or an arc to follow: a line from its start with the letters on its left, an arc clockwise from its end with the letters outside (flip: the other way, inside). height (default 5 mm) is how tall capitals stand; angle, degrees, which way the lines run; align "left", "centre" or "right". An empty font, or one not installed, gives the nearest the computer has.
- `vertical(*args)`: Lines, or two points.

### Entity

A point, line, circle, arc, spline, ellipse or conic of a sketch.

- `center`
- `construction` (can be set): Construction geometry helps to place things; features leave it out.
- `end`
- `length`
- `name`
- `points`: A curve's own points: a spline's control points or the points it passes through, in order; a line's ends; a circle's centre; an arc's centre, start and end; an ellipse's centre, the ends of its major and minor half axes, then its start and end if it is partial; a conic's start, apex and end.
- `radius`
- `rho` (can be set): How far a conic swells towards its apex, between 0 and 1: below 0.5 a piece of an ellipse, 0.5 a parabola, above a piece of a hyperbola.
- `start`
- `type`
- `xy`: Where a point is in the sketch.
- `delete()`
- `handle(at='start') -> Entity`: The tangent handle at the start or end of a spline through points, made if it has none: a point that sets the direction the curve leaves (or reaches) that end in, and how far it carries on that way.

### Dimension

A dimension of a sketch.

- `name`: What equations call it: "Sketch1.D1".
- `value` (can be set): mm or degrees. Changing it changes the part.

### Rectangle

The four lines of a rectangle.

- `bottom`
- `height`: The line to dimension for the height.
- `left`
- `lines`
- `right`
- `top`
- `width`: The line to dimension for the width.

### Feature

An entry of a part's history.

- `board_areas`: Area kind, side, maximum height in mm and whether the area follows a local sketch.
- `board_connectors`: The connectors of a board from a file, as Board.connectors has them for a board design.
- `board_messages`: The most recent board reload's list of changes.
- `board_parts`: Board placements with reference, guessed, value, kind, at, angle, bottom, height, model and (number, net) pins.
- `board_places`: Connector centres or boss tops in housing coordinates (mm), including missing references.
- `board_status`: A missing or newer board file, empty if there is no warning.
- `cut_length`: Sum of individually rounded cut lengths in mm.
- `cuts`: Per-wire lengths, effective allowances, slack, rounding and bend checks in mm. Zero required means unknown; tight says whether a bend is under it or under the bend radius of the run.
- `end_cap`: The face at the far end of an extrude.
- `length`: Total wire length along the curves in mm, counting every wire in a bundle.
- `message`: What is wrong, if something is.
- `name` (can be set)
- `route_length`: Total centreline length in mm, or None without a built route.
- `route_nodes`: Guides in index order, with persistent IDs, positions in mm and splice details.
- `route_segments`: Segments with persistent IDs, zero-based node and wire indices, diameter and centreline length in mm.
- `route_stale`: True if a saved wire size, fixed bend or source differs from the library.
- `route_wires`: Wire and cable names saved with the route.
- `show_board_areas` (can be set): Show area blocks in 3D. Hidden areas still export.
- `start_cap`: The face an extrude starts with.
- `state`: "ok", "warning", "error", "suppressed" or "rolled back".
- `suppressed` (can be set)
- `tightest`: Smallest bend radius in mm, or None for a straight run or missing route.
- `type`
- `wire_paths`: Each wire's ordered path, centreline length and estimated maximum error in mm for a fixed offset within each bundle. Excludes twisting, slack and changes of place.
- `add_board_area(sketch: Sketch, kind='no_parts', *, bottom=False, height=None)`: Use a closed sketch parallel to the board. Choose no_parts, no_copper, no_holes (through both sides) or height with height=the maximum in mm. Set bottom=True for the underside.
- `add_route_wire(name, start, end, via: list[int]=[])`: Add a library wire between node indices along existing segments, optionally choosing the segment indices in order. A new point or pin as end creates a branch.
- `change_route_wire(wire, name)`: Change a wire from the library, keeping its identity and path.
- `changes() -> list[str]`: Review a linked board's changes and lost references without changing the part.
- `delete()`: Deletes it (a feature's sketches stay).
- `edges(**filters) -> list[Edge]`: The edges of the faces it made; filters as for Part.edges().
- `export_idf(path, *, thou=False)`: Save a board and its companion library as .emn/.emp or .bdf/.ldf. Set thou=True for thousandths of an inch.
- `faces(**filters) -> list[Face]`: The faces it made; filters as for Part.faces().
- `join_runs(keep, remove)`: Combine runs with the same ends, retaining the first path.
- `reload() -> list[str]`: Read the board file again as one undoable part edit and return the changes.
- `remove_board_area(index)`: Remove a local area by its zero-based index in board_areas. Keep its sketch.
- `remove_splice(node)`: Remove a splice and restore the through wires.
- `route_branch(segment, fraction, wire, to)`: Divert a bundled wire to a new pin or point from a fraction of the segment. Indices start at zero.
- `route_junction(segment, fraction)`: Split a segment at a fraction of its length, keeping the wires continuous.
- `route_splice(segment, fraction, kind, length)`: End the wires and start new ones across a splice of length in mm.
- `separate_run(segment, wire, via)`: Take a wire out of a shared run via a point or clip.
- `set_board_connector(reference, out)`: out: "up" away from the board, or "+X", "-X", "+Y", "-Y" as seen from above; True or False for whether it is a connector at all; None to go by its reference, its footprint and its body again.
- `set_cut(wire=0, **filters)`: Set start and end allowances, slack percent, step and moving on one wire (zero-based). None clears an override. Add both ends, then slack, then round up.
- `slide_junction(node, segment, fraction)`: Move a junction a fraction of the way along an adjoining segment.

### Body

A solid or surface body of a part.

- `area`: mm²
- `bounds`: ((xmin, ymin, zmin), (xmax, ymax, zmax))
- `color` (can be set): "#RRGGBB", (r, g, b) from 0 to 1, or None for the part's own.
- `is_surface`: True for a sheet with area and no volume.
- `length`: Member cut length in mm, or None for other bodies.
- `name` (can be set)
- `profile`: Member section name, empty for other bodies.
- `visible` (can be set)
- `volume`: mm³
- `edges(**filters) -> list[Edge]`: Filters as for Part.edges().
- `faces(**filters) -> list[Face]`: Filters as for Part.faces().

### Face

A face of a body. Give it to sketch(), shell(), hole() ...

- `area`: mm²
- `axis`: (point, direction) of round and flat faces.
- `center`: Its middle: in the part's coordinates; a component's face in the assembly's, where it was when you asked for it.
- `name`: The name that finds it again after a rebuild.
- `normal`: The way a flat face looks (out of the body); None for curved faces.
- `radius`: Of cylinders and spheres, mm; None for others.
- `type`: "plane", "cylinder", "cone", "sphere", "torus", "freeform" ...
- `edges(**filters) -> list[bl::python::PyEdge]`: The edges round it; the same filters as Part.edges().
- `export_outline(path)`: Saves the edges of a flat face, its holes included, as a DXF or SVG file in millimetres for a laser or router: seen from outside, along its longest straight edge, the lower left corner at 0, 0.

### Edge

An edge of a body. Give it to fillet(), chamfer(), a pattern ...

- `center`: Of circles and arcs; None for others.
- `end`
- `length`: mm
- `middle`
- `name`: The name that finds it again after a rebuild.
- `radius`: Of circles and arcs, mm; None for others.
- `start`
- `type`: "line", "circle", "arc", "ellipse", "spline" ...

### Assembly (also everything of Document)

An assembly document.

- `bom_items`: The items entered without a component file, before grouping. Lengths are in mm.
- `components`
- `explode_lines`: The explode lines of the exploded view shown, as (from, to) points.
- `exploded`: The exploded view shown, or None.
- `exploded_views`: Its exploded views.
- `mates`
- `motion_studies`: Motion studies in this assembly, including saved recordings.
- `origin`
- `patterns`: Its component patterns and mirrors. Their copies are in `components` too, after the others.
- `properties` (can be set)
- `bom(parts_only=False, weigh=True, board_parts=False) -> list`: The bill of materials: a list of dictionaries (the mass of one in g, None without a material or with weigh=False). Each configuration of a part has its own row. Quantity is in pieces or mm as given by unit. Cuts are individual lengths in mm. A circuit board is one row; board_parts=True lists parts only, and what is fitted on each board after it, with the references in the note.
- `circular_pattern(components, axis, count, angle=None, *, reverse=False, skip=(), name="") -> ComponentPattern`: Copies round an axis (a cylindrical face, a circular edge or a straight edge), `angle` degrees apart; evenly all the way round without one. `skip` as in linear_pattern().
- `collapse()`: Shows every component where its mates put it.
- `component(name) -> Component`
- `edit_board(component) -> PartEdit`: Edit a board outline in this assembly. The PartEdit holds its form. Save the board to keep changes.
- `edit_part(component) -> PartEdit`: Edit a component in place. The returned PartEdit holds the part and its assembly.
- `exploded_view(steps=(), *, name="") -> ExplodedView`: A new exploded view, shown: `steps` are (components, along, distance), each moving a component or a list of them along a straight edge, an axis, a flat face's normal or "X", "Y", "Z" ("-X": the other way), as in steps=[(lid, "Y", 40), ([screw, washer], "Y", 80)]. More can be added with add_step().
- `export(path, quality="", tolerance=None, *, exploded=False, at_origin=False, board_parts=True, copper=False, plated=True, min_height=0.0) -> dict`: For boards, board_parts, copper, plated and min_height work as in Board.export for 3D files. Writes what is visible as .step, .iges, .brep, .stl, .obj, .glb or .3mf; or as .urdf for robot simulators, with a link for each component, joints from the mates and the meshes in a folder beside it (warnings say what it could not keep). Components are where their mates put them; with exploded=True where the exploded view shown has them. at_origin=True moves the whole to the origin, for a mesh of a model far from it. Returns what was written: {"path", "bodies", "shapes": different ones among them, "triangles" of a mesh, "positions": "assembled" or "exploded", "moved": (x, y, z) with at_origin, "components", "hidden" and "suppressed": left out}.
- `ignore_interference(first: Component, second: Component, reason | None, *, paths: tuple[str, str]=('', ''), overlap=False)`: Ignore for the given reason that two parts are close, or restore the pair with None. They are found again when they overlap, unless overlap=True says that is meant too. For sub-assemblies pass paths from the interference result. This does not change motion checks.
- `insert(source, at=None, fixed=None) -> Component`: Adds a saved part or assembly (a document or a file name). The first one is fixed. insert_many() is quicker for more than a few.
- `insert_board(path, at=None, fixed=None, *, parts=True, minimum_height=0.0, bottom_up=False, heights: dict={}, models=None, height=2.0, vias=False, output=None, plate=0, library=None) -> Component`: Insert a linked board as a component. Writes a new .blpart beside the board or at output. Placement and fixing follow insert(). Other options follow Part.board_from_file().
- `insert_electrical(kind, preset=0, *, rows=None, count=None, angled=False, sizes: dict={}, at=None, fixed=None) -> Component`: Insert an editable electrical standard part. Pick a kind and zero-based preset from electrical_parts(). Override dimensions with sizes, e.g. {'Pitch': 2.54}. Count is pins per row. Headers and sockets also take rows and angled. The generated part has Fitting dimensions and a connection or clip point.
- `insert_many(source, places, *, fixed=None) -> list[Component]`: Adds a component at each of `places` in one step: points, or three rows of four numbers as Component.matrix gives. `source` is a document or file name for all of them, or a list with one for each place. Returns them in order.
- `insert_standard(standard, size=None, length=None, *, hole=None, near=None, at=None, fixed=None, thread=False, if_changed='use') -> Component`: Adds a standard part ("ISO 4762", "socket head" ...: see brokenliquid.standard_parts()), made as a part file in "Standard Parts" beside the assembly. Given the round face of a hole in a component, it is sized for the hole (unless `size` and `length` say otherwise) and mated into it from the end nearest `near`, or the upper end (a countersunk screw: the end that is countersunk). Where plates are stacked there, a screw goes in from the outside of them all, whichever hole is given. thread=True models the thread instead of a plain shank. When that file is there and was changed since it was made, it is used with a warning; if_changed="new" makes another beside it, and "replace" makes it again, for every assembly that uses it.
- `interference(*, clearance=0.0, components=None, show_ignored=False, threaded=False, harnesses_only=False) -> list`: With harnesses_only, compare only pairs involving a route, excluding its connections and clips. Find overlaps and, for a positive clearance, contacts and smaller gaps. Give components to compare them against the rest of the visible assembly. Each result gives components, inner parts and paths, volume in mm³, distance in mm, closest points in assembly coordinates (None for overlaps) and any ignored reason.
- `interferences(*, threaded=False, details=False, harnesses_only=False) -> list`: Use harnesses_only to check routes against other parts, excluding their connections and clips. Where components run into each other: (component, component, mm³), the largest first. The parts of sub-assemblies are compared one by one, with each other too: two of one sub-assembly are given as that sub-assembly twice. details=True gives dictionaries that name the parts: {"components", "parts": ("arm<1>/bolt<2>", ...), "volume", "clashes": [{"volume", "center", "size"} of each place they overlap]}. A screw in a tapped hole or nut of its size shares the volume of the thread with it: such threaded fits are left out unless threaded=True.
- `linear_pattern(components, along, count, spacing, *, reverse=False, skip=(), name="") -> ComponentPattern`: Copies of a component (or a list of them) in a row along a straight edge, a flat face's normal or "X", "Y", "Z", `spacing` apart. The copies follow what they copy; they can be mated to, but not moved on their own. `skip` lists copies to leave out: 1 is the first after the original.
- `mass_properties() -> dict`: {"volume": mm³, "area": mm², "mass": g (None if a part has no material), "center": (x, y, z), "inertia": three rows of the tensor about the centre of mass along the axes, g·mm² (None as the mass), "hidden": how many components are hidden}. Hidden components count, as in the parts list; suppressed ones do not.
- `mate(type, first, second, value=None, *, flip=None, aligned=None, name="", limits=None) -> Mate`: Joins two faces, edges or planes: "coincident", "parallel", "perpendicular", "tangent", "concentric", "distance", "angle" or "lock"; or turns and moves them together: "gear" (value: the two pitch diameters), "rack_pinion" (the pinion's pitch diameter), "screw" (the pitch) or "hinge"; or guides one along another: "slot" (a pin and a face of a straight slot) or "cam" (a face of a cam and a follower: a point, ball, roller or round edge). A distance or angle mate has a value (mate("distance", a, b, 5)) or, with a hinge, keeps within `limits`, (smallest, largest). The components move the least they can.
- `mirror(components, plane, *, name="") -> ComponentPattern`: A copy of each component on the other side of a plane (a flat face or a plane of the assembly). A part that is the same on both sides of one of its own planes becomes its mirror image; one that is not is turned over instead, and the pattern's message says so.
- `motion_study(name, seconds=5.0, fps=30) -> MotionStudy`: Add a named motion study to this assembly.
- `new_part(path, on) -> PartEdit`: Save and insert a new part with a sketch on a component face or plane. Return a PartEdit.
- `plane(name) -> Reference`: The assembly's "Front", "Top" or "Right" plane, to mate.
- `plug(plug: Component, socket: Component) -> Mate`: Move a plug onto a matching socket. Return the single lock mate with its pin contacts.
- `remove_bom_item(id)`: Remove an item without a file by its id in bom_items.
- `send_to_slicer(handler="")`: Open the visible components as a temporary 3MF in a registered handler or the system default.
- `set_bom_item(name, quantity=1, *, unit='pieces', part_number="", note="", id="") -> str`: Add an item without a file and return its id. Give an id from bom_items to replace it. Use unit='mm' for a single cut or 'pieces' for a whole number.
- `share(path) -> dict`: Save visible bodies and appearances with component placements in a local .blview file for the browser. An exploded view shown is shared as it is. Returns what is in it: {"path", "bodies", "shapes": different ones among them, each stored once, "components", "hidden" and "suppressed": left out}.
- `unplug(component: Component)`: Release the connector lock and all of its pin contacts. The plug is free to move.

### Component

A part or sub-assembly in an assembly.

- `board_part`: Open the linked board part to undo, redo or save its edits.
- `board_parts`: Board placements, including pin numbers and nets.
- `components`: Of a sub-assembly: the components in it, for exploded views and to see where a flexible one has them.
- `configuration` (can be set): Part configuration name. An empty string follows the part's active configuration.
- `exploded`: How far the exploded view shown moves it from its position; (0, 0, 0) when it does not.
- `fixed` (can be set)
- `flexible` (can be set): Of a sub-assembly: its own mates let its parts move here too, for a mechanism inside it. Otherwise it is one solid lump, as its own file has it. A sub-assembly inside a flexible one moves as one.
- `freedom`: How many ways it can still move: 0 is fully placed, 6 is free.
- `hidden` (can be set): Whether it is not shown. A copy of a pattern can be hidden alone; hiding what it copies hides the copies too.
- `mass`: Of it, or of all in a sub-assembly, in g; None if a part has no material.
- `material`: The material of its part as it is here, with its configuration; empty if it has none, and for a sub-assembly.
- `matrix`: Where it sits: three rows of four numbers.
- `message`: What is wrong, if something is: its file is gone, or a feature or an equation in it fails.
- `name` (can be set)
- `origin`
- `overrides`: What that configuration sets otherwise than the part: {"Height": "25.4", "material": "Brass"}.
- `path`
- `pattern`: The pattern that makes it, or None for a component of its own.
- `position` (can be set): Where its part's origin is. Mates put a floating component back where it fits, as near as they allow.
- `shown_configuration`: The configuration it has: the one set here, or the active one of its file. Empty for a sub-assembly.
- `suppressed` (can be set)
- `board_faces(name, **filters) -> list[Face]`: The faces of a circuit board by name: "top", "bottom", a hole such as "H1" or "J1.2", or a part by its reference, "J1". Filters as for faces().
- `changes() -> list[str]`: List board changes and affected references without applying them.
- `coordinate_system(name, element='frame') -> Reference`: A coordinate system by feature name. Mate whole frames with coincident, or choose origin, x, y, z, xy, yz or zx. A linked sketch uses the selected axis as its normal.
- `delete()`: Deletes it with its mates and the copies patterns make of it. A copy is left out of its pattern (ComponentPattern.skip brings it back).
- `drag(grab, to)`: Pulls its point `grab` towards `to`, as a mouse would: it goes as near as its mates let it, and what they join to it moves with it. In a flexible sub-assembly that moves the part with that point, as InnerComponent.drag().
- `edge_at(point) -> Edge`: The edge nearest to a point in the part's own coordinates; to_part() gives those of a point of the assembly.
- `edges(**filters) -> list[Edge]`: Its edges. Filters as for Part.edges(), in the part's own directions; their start, middle and end are the assembly's, where the component is now.
- `face_at(point) -> Face`: The face nearest to a point in the part's own coordinates; to_part() gives those of a point of the assembly.
- `faces(**filters) -> list[Face]`: Its faces. Filters as for Part.faces(), in the part's own directions; the center, normal and axis of the faces it gives are the assembly's, where the component is now.
- `plane(name) -> Reference`: Its "Front", "Top" or "Right" plane, to mate.
- `reference_point(name) -> Reference`: A reference point by feature name for a mate or the origin of a linked sketch.
- `reload() -> list[str]`: Reload the linked board. Undo or save on board_part. Returns the list of changes.
- `replace_connector(part) -> list[str]`: Swap this connector for a saved part. Return the matches and missing pins by route. Pins match by number first, then by unique name. Undo restores the old connector.
- `rotate(axis, angle, about=None)`: Turns it about a direction through its origin (or the point `about`). A mated component turns as far as its mates let it, and what they join to it (gears, a screw) turns with it.
- `to_assembly(point, *, direction=False) -> tuple`: A point of its part in the assembly's coordinates, where the component is now; direction=True for a direction.
- `to_part(point, *, direction=False) -> tuple`: A point of the assembly in its part's own coordinates, for face_at() and filters; direction=True for a direction.

### Mate

- `aligned` (can be set): Whether its two sides look the same way; False: at each other (or opposite ways).
- `contacts`: Touching (plug pin, socket pin) numbers, empty when the mate does not hold.
- `flip` (can be set): Whether it is on the other side: of a distance or tangent mate, the angle's supplement, gears that turn the same way, a left-handed screw.
- `limits` (can be set): Distance, angle and hinge mates: None, or (smallest, largest) it keeps within, mm or degrees (a hinge's from where it was made, or its limits set).
- `message`
- `name`
- `state`
- `suppressed` (can be set)
- `type`
- `value` (can be set): mm of a distance mate, degrees of an angle mate; the pitch diameters of a gear mate, (first, second), and of a rack_pinion's pinion; a screw's pitch, mm a turn.
- `delete()`

### Reference

A component or assembly reference for mates and linked sketches.


### Drawing (also everything of Document)

A drawing document. Places are mm from the sheet's lower left corner.

- `annotations`: The dimensions, callouts, notes, marks and tables on the sheet shown. The bend notes and the bend table of a flat pattern belong to its view: the part's bend_table() has what they say.
- `dimensions`: The dimensions on the sheet shown, with their values and whether one lost what it measured.
- `missing_dimensions`: What the sheet does not say about its part yet.
- `off_paper`: What of the sheet lies outside its paper, wholly or in part: it would not be printed. export() warns of it.
- `properties` (can be set): The title block's: {"Title": ..., "DrawnBy": ...}. Set a whole new one to change them.
- `scale` (can be set): Of the sheet shown: 0.5 or "1:2".
- `sheet` (can be set): The sheet shown, which everything else works on.
- `sheets`: The names of the sheets.
- `views`: The views on the sheet shown.
- `add_sheet(name="", paper=None)`: Adds an empty sheet and shows it.
- `auto(source, *, sheet=None, front=None, section=True, isometric=True, dimensions=True, notes=True) -> Drawing`: Fills the empty sheet with a finished drawing of a saved part or assembly. Without `sheet` it takes the smallest paper that shows it well, or keeps the sheet's own when that has a border or something is written on it already; the views leave room for that.
- `balloons(view: View) -> int`: Adds a balloon for each item the view shows that has none. Returns how many.
- `bom(view: View, parts_only=False, board_parts=False)`: Add an assembly bill of materials or a structural cut list for a part view. board_parts=True: as for Assembly.bom().
- `dimension() -> int`: Adds the dimensions, centre marks and notes that are missing. Returns how many.
- `export(path) -> list[str]`: Writes every sheet: one .pdf, or a .dxf, .svg or .png for each. Returns the files written.
- `harness_view(part, style='compact', *, at=None, scale=None, trunk=0, direction=0, single=False, reverse=False, route="") -> View`: Lay out one route of a saved harness part on this sheet. Use compact for a dimensioned diagram or true for actual lengths at scale. Choose a zero-based trunk segment and direction in degrees (steps of 90). reverse swaps ends. single draws centrelines. Give route by name if there are several.
- `hole_table(view: View)`: Lists the holes the view shows with their tags, places from the lower left corner and sizes.
- `note(text, at: tuple[float, float], height=0.0)`: Writes a text on the sheet; height 0: the standard's.
- `three_views(source)`: Front, top and side view at a scale that fits.
- `view(source, orientation='Front', at=None, *, scale=None, turns=0, hidden_lines=True, exploded=None, flat_pattern=False, bend_table=False) -> View`: Use flat_pattern=True for a sheet with bend notes or bend_table=True to include its table. A view of a saved part or assembly. `scale`: 0.5 or "1:2"; the sheet's without. `exploded`: an assembly's exploded view (its name, or True for the one it shows), drawn with its explode lines.

### View

A view on a sheet.

- `box`: What it takes on the sheet: (left, bottom, right, top) in mm.
- `configuration` (can be set): Part configuration name. An empty string follows the part's active configuration.
- `cut_area`: Of a section: how much material it cuts, in mm² of the model.
- `dimensions`: The dimensions that belong to this view.
- `explode_lines`: How many explode lines it draws.
- `exploded`: The name of the exploded view of the assembly it shows, or None.
- `harness_lines`: Persistent segment and node line names for dimension() in a harness view.
- `harness_nodes`: Harness node ids, kinds, centres in sheet mm and connector turns in degrees.
- `harness_runs`: Runs by id with node ids, model length and drawn length on paper in mm.
- `kind`: "model", "projected", "section" or "detail".
- `label`: The letter of a section or detail.
- `message`: What is wrong, if something is.
- `name`
- `parent`: The view it was made from, or None.
- `position` (can be set): Where the model's origin is: mm from the sheet's lower left corner.
- `scale`: 0.5 is 1:2.
- `arrange_harness(action, id="", *, angle=0.0, fraction=0.5, at: tuple[float, float] | None=None, snap=True)`: Turn a run to an angle, bend it by an angle at a fraction, flip siblings or arrange again (again without id resets all). Use move on a node with at=(x,y) in sheet mm or rotate on a connector. Angles in degrees snap to 15 degree steps or other runs unless snap=False.
- `delete()`
- `detail(center: tuple[float, float], radius, at=None, *, label="", scale=None) -> View`: Shows the circle round a place of this view larger, twice its scale if none is given.
- `dimension(first, second=None, type="", at=None, *, text="", prefix="", suffix="", tolerance=None, decimals=None) -> Annotation`: Adds a dimension of an edge or a round face, or between two of them or points (x, y, z) of the model: a corner, the middle of an edge or the centre of a round one. The type follows from them, or is "horizontal", "vertical", "aligned", "angle", "radius", "diameter", "ordinate_x", "ordinate_y" or "chamfer". `at`: where its text goes on the sheet. `text` stands instead of the measured one, with <DIM> for it. tolerance: 0.1, (0.2, -0.1), (0.2, -0.1, "limits") or "reference".
- `dimension_harness(first="", second="", *, tolerance=0.0, overall=True) -> list[Annotation]`: Dimension the route between two node ids, or all runs and optionally the longest span in each group. Return the new aligned dimensions, with a symmetric tolerance in mm. What has one already gets no second one, but without node ids all of them are placed again, clear of the runs and of one another.
- `place_of(point: typing.Annotated[list[float], "FixedSize(3)"]) -> tuple[float, float]`: Where the view shows a point of the model, in the view's own millimetres, as section and detail take them.
- `projected(side, at=None, *, hidden_lines=None) -> View`: The model seen from the side: "left", "right", "above" or "below" says where the new view goes.
- `section(start: tuple[float, float], end: tuple[float, float], at=None, *, label="", scale=None, cut_all=False) -> View`: Cuts the model along a line across this view and shows the cut. The line is given in the view's own millimetres from the model's origin (see place_of); what lies to its left, going from start to end, is taken away. Screws, nuts, washers, pins and shafts of an assembly stay whole where the cut runs along them, unless cut_all. `at`: the middle of the new view on the sheet, beside this one if left out.

### Annotation

A dimension, callout, note, table or mark on a sheet.

- `kind`: "dimension", "hole callout", "note" ...
- `message`: What is wrong, if something is.
- `position` (can be set): Where its text (or a table's upper left corner) is on the sheet, in mm.
- `rows`: The rows of a table, header first.
- `state`: "ok", "warning" when what it holds on to was found again by its shape, or "lost" when it is gone.
- `text`: As it reads on the sheet.
- `type`: Of a dimension: "horizontal", "diameter" ... None for others.
- `value`: What a dimension measures, in mm or degrees; what it last did when it is lost. None for others.
- `view`: The view it belongs to, or None.
- `delete()`

### Board (also everything of Document)

A circuit board document. A preview: its file format may still change.

- `areas`
- `check_weights`: How much each kind of finding weighs in this design: "off", "warning" or "error".
- `components`
- `connectors`: The connectors on the board: dictionaries of reference, kind, bottom, out (the way wires leave, "up" or a side such as "+X") and pins with number, name and signal. They are connection points of the board in an assembly.
- `copper_layers`: From the top: "top-copper", "inner-1", ..., "bottom-copper".
- `doubled_references`: References that several components have.
- `footprints`: The names of the footprints this board has copies of.
- `form`: The sketches of the board as a part, for its equations, dimensions and links: board.form.set_value("Outline.D1", 60), board.form.equations = {...}. It takes no solids.
- `holes`: The holes in the outline, in the order they were drawn.
- `keep_outs`
- `list_not_fitted` (can be set): Whether the parts list has the parts that are not fitted, in rows of their own at the end.
- `marks`: The texts, logos and other drawings on the board.
- `nets`: What is connected with what, by name.
- `open_connections`: What still has to be joined: the shortest lines that would close every net, between placed components. Copper areas that are not filled, or out of date, join nothing: see fill_copper().
- `open_pins`: Pins with nothing on them that are not marked with no_connect(): a list of (reference, pin number).
- `open_vias` (can be set): Whether the vias are left free of solder mask, on both sides. Otherwise it covers them.
- `origin` (can be set): Where the coordinates and the grid shown in the window begin, (x, y) in mm. Places in scripts are not counted from it.
- `outline`: The sketch with the edge of the board, its cut-outs and its holes, or None. Draw and dimension it with the functions of a sketch: the outer closed line is the edge, circles and slots in it are holes, other closed lines cut-outs.
- `outline_points`: The edge of the board and then its cut-outs, as lists of corners (x, y) in mm to the nanometre: arcs as short straight pieces within half a micrometre, the same on every computer. Empty while the edge does not close.
- `outside`: What is not wholly on the board any more, in words: parts by their pads, tracks and vias.
- `pages`: The pages in their order, those of blocks among them.
- `parts_columns` (can be set): What tables on pages and exported files show, in this order: the words of parts_list(), "page", or the name of a field such as "Tolerance".
- `placements`: The components that are on the board, in the order they are drawn, and then those that are gone from the circuit.
- `problems`: What is drawn but cannot mean anything, in the circuit and in the outline, and what is not on the board, in words.
- `rules`: The rules and net classes of this design.
- `sheet_standard` (can be set): Of the borders and title blocks of all pages: "ISO" or "ANSI".
- `solid`: The board in 3D as a part, to measure, picture, or look at: its bodies, faces and what stands where. The circuit, the outline and the layout make it, so it cannot be changed itself. In an assembly insert the saved board like a part.
- `symbol_style` (can be set): How all symbols are drawn: "IEC" or "ANSI".
- `thickness`: Of the finished board in mm, with copper and solder mask.
- `title_block` (can be set): What the title blocks of all pages say: {"Title": ..., "DrawnBy": ...}. Set a whole new one to change them.
- `tracks`
- `vias`
- `waiting`: The components that are not on the board yet, by reference.
- `add_footprint(footprint: dict) -> str`: Takes a footprint into the board, in place of one with its name, and returns the name. footprint: a dictionary like a footprint file, with "name" and "pads"; each pad has a "number", a "shape" (circle, rectangle, rounded, obround or polygon), "at" and "size" in mm (of a circle one number, its diameter), and may have "angle", "hole" and "corner".
- `add_keep_out(outline=None, *, name="", tracks=True, vias=True, areas=True, parts=True, side='both', layers: list[str] | None=None, height=0.0) -> BoardKeepOut`: Adds a keep-out with its lines from anything set_outline() takes, and what it keeps out there. With height, parts up to that many mm may stand there: for a height limit alone give tracks=False, vias=False, areas=False. layers: for only some of copper_layers.
- `add_logo(file, at, width, *, layer='top-silkscreen', angle=0.0, negative=False, minimum=None) -> tuple[BoardMark, float, str]`: Puts a logo on the board: closed shapes from an SVG or DXF file, or what is dark in a picture, made `width` mm wide. Returns the mark, about how thin its thinnest line is, and a warning, empty when that is not less than `minimum`, or than the rules of the board ask for.
- `add_page(name="") -> BoardPage`: Adds an empty page at the end, with the paper of the one before it.
- `add_text(text, at, *, layer='top-silkscreen', height=1.0, thickness=0.15, angle=0.0, font='stroke', negative=False) -> BoardMark`: Puts a text on a layer of the board, with its middle at (x, y). It is mirrored by itself on the bottom. `font`: "stroke" for letters drawn with a pen `thickness` wide, or the name of a font of this computer. {name}, {revision}, {date} and {layer} in it fill themselves in. `negative`: on copper, it is cut out of the copper areas.
- `alignment_marks(points: list, diameter, ring, *, bottom=False)`: Puts three alignment marks on one side: round copper with a ring round it that is free of copper and mask.
- `area(net | None, outline=None, *, layer='top-copper', from_edge=None, cuts: list[object]=[], distance=0.0, narrowest=0.2, pads='spokes', holes='spokes', vias='solid', spokes=4, spoke_width=0.3, spoke_gap=0.3, spoke_angle=0.0, fewest_spokes=2, islands='remove', order=0) -> BoardArea`: Adds an area of copper to a layer. Either outline: its corners (x, y) in mm, where a corner given as ((x, y), (x, y)) begins an arc that goes through the second place; or from_edge: it goes along with the edge of the board, that far inside it. cuts: outlines of pieces to leave free. The rest are the properties of BoardArea with these names. Call fill_copper() when the board is as you want it: until then the area joins nothing.
- `arrange_labels(*, height=1.0, thickness=0.15, angle=0.0, values=True) -> tuple[int, list[str]]`: Puts the references of all parts that are not locked, and their values, beside them: turned the same way, off pads, holes, parts and each other. Returns how many labels that are, and the references of the parts for which there is no room and that stay as they were.
- `check_3d(clearance=0.0, housing=None) -> list`: Checks parts against each other and an optional housing file (part or STEP, in board coordinates), which the plate must not run into either. Returns dicts with first and second (placed parts; None for the plate and the housing), gap in mm, shared volume in cubic mm, text and reason. Only pairs without a reason enter problems. Editing clears these findings.
- `check_circuit(*, ignored=False) -> list[CircuitFinding]`: What is joined in the circuit that should not be, and open that should not be: a list of CircuitFinding, empty when all is well. ignored: with those somebody has given a reason for.
- `check_files(files) -> list[FileFinding]`: Whether files for a factory show this board: a list of FileFinding, empty when they do. files: a folder, a ZIP file, a file, or a list of them, with the Gerber and drill files and, when they are there, the placement file and the parts list as CSV. It compares the copper of every layer, which pads are joined, the holes, the edge, the solder mask, the paste and the print. It does not say that the board will work, or that a factory can make it.
- `compare_with_schematic() -> list[LayoutDifference]`: What the circuit and the layout say differently, as a list; empty when they have the same components on the same nets. Changes nothing.
- `component(reference) -> BoardComponent`
- `export(path, quality="", tolerance=None, *, parts=True, copper=False, plated=True, min_height=0.0) -> dict`: Writes the finished board to STEP, GLB, STL or 3MF. Returns a dict with path, bodies, shapes and triangles. parts=False leaves off the components. min_height omits those shorter than this many mm. copper adds thin solids by net and layer. plated keeps the STEP finish of plated bores.
- `export_layers(folder, *, names='words', origin=None) -> list[str]`: Writes what a factory makes the board from into a folder that is there: a Gerber file for each layer, and the holes, plated and not. Returns their paths. names: "words" (board-copper-top.gbr) or "endings" (board.gtl). origin: the place (x, y) in mm that all files count from, otherwise the board's own. Raises an error, and writes nothing, when the outline is open, a copper area is out of date (see fill_copper), or a hole is as large as its pad. Before they are put there, they are read back and compared with the layout, as check_files does. Not checked by making a board yet: look at the files, for instance with bl.gerber(folder), before you order.
- `export_pages(path, pages=None, *, colour=False) -> list[str]`: Saves pages of the circuit and returns the files: one .pdf with links, bookmarks and texts that can be searched, or an .svg, .dxf or .png for each page. pages: "1-3, 5", a number, a page, or a list of them. All without it.
- `export_parts_list(path, columns: list[str] | None=None)`: Saves the parts list as a CSV file for spreadsheets, with the columns of parts_columns or these.
- `fill_copper()`: Fills all copper areas that are not filled or out of date, and waits for it.
- `hole(name) -> BoardHole`
- `ignore_fit(first: PlacedPart, second: PlacedPart, reason)`: Ignores a pair of placed parts in future 3D checks, including overlaps.
- `library_changes() -> list`: Lists what is different in the libraries now: name, references, problem and differences, each with area, item, before and after. The areas wire, pad and track say what an update would do: pins that leave their wire, and pads that move and track ends that miss them once the layout follows. With a problem it cannot be updated.
- `library_check() -> list`: Checks the copies in this design. Each finding gives part, area, item and reason.
- `mark_table(kind, at, *, height=1.0, thickness=0.15) -> BoardMark`: Puts a table of the "layers" or the "drills" on the notes layer. It follows the board.
- `net(name) -> Net`
- `number_components(new_only=False, *, order=None, first=None, page_starts=None, preview=False) -> list[tuple[BoardComponent, str, str]]`: Gives the components their references again by where they stand, and returns what changed: a list of (component, before, after). Connections and the layout stay. Locked ones and names such as "MAINS" are kept. new_only: only those placed since the last time, without a number, or doubled. order: "rows" or "columns". page_starts: {page: first number}, or True for 101, 201 and so on. The board remembers these. preview: changes nothing.
- `outline_dimensions(at, *, height=1.0, thickness=0.15)`: Writes the width of the board at this y, and its depth at this x, on the notes layer. They follow the outline.
- `page(which) -> BoardPage`: A page by its number, from 1, or by its name.
- `parts_list(*, grouped=True) -> list`: The rows of the parts list as dictionaries: "references", "quantity", "value", "part_number", "maker", "alternatives", "footprint", "description", "component", "do_not_fit", and "components", which can be given to set_parts(). Parts that are the same stand in one row: "100n" and "0.1 µF" are. They are sorted by kind and size. grouped=False: a row for each component.
- `parts_list_problems() -> list[str]`: What to look at before parts are bought, in words: one part number for different things, or rows that look the same.
- `pin_rule(one, other) -> str`: Whether two kinds of pin may be on one net: "off" (they may), "warning" or "error". Kinds are those of symbols, such as "output" and "power-input".
- `place(reference, at, *, angle=0.0, side='top') -> PlacedPart`: Puts a component on the board, or moves it there. angle: degrees, counter-clockwise as seen from above. On the bottom it is mirrored left to right before it is turned.
- `placement(reference) -> PlacedPart`
- `rename_bus(name, to, *, join=False, preview=False) -> list`: The same for all signals of a bus: to is a name with as many signals, or another stem ("Q" for D[0..7]).
- `rename_net(name, to, *, join=False, preview=False) -> list`: Gives a net another name wherever it is written, and returns these places: (page, kind, before, now). It stays the same net, with its tracks and its class. A net without a name of its own gets a label. Raises an error when another net has that name, unless join=True. preview: only says what would change.
- `restore_fit(first: PlacedPart, second: PlacedPart)`: Removes an exception for two placed parts.
- `save_to_library(name, library=None, *, replace=False) -> bool`: Copies a saved component to a library (None for your own). Returns False if unchanged. Replacing different content requires replace=True.
- `set_check_weight(kind, weight)`
- `set_connector(reference, out)`: out: "up" away from the board, or "+X", "-X", "+Y", "-Y" as seen from above; True or False for whether it is a connector at all; None to go by its reference, its footprint and its body again.
- `set_copper_layers(count)`: Gives the board that many layers, with usual thicknesses that add up to 1.6 mm.
- `set_outline(source=None) -> Sketch`: Gives the board another outline and returns its sketch. source: a sketch or a flat face of a part, a list of corners (x, y) in mm, the path of a DXF file or of a board file, whose keep-outs come along; None: an empty sketch to draw in. Holes at the same place keep their names.
- `set_parts(components, **filters)`: Changes several components at once, as one undo step: set_parts(row["components"], part_number="CT-100N", maker="Contoso"). Takes value, part_number, maker, alternatives, footprint, do_not_fit, locked, and fields={"Tolerance": "1%"}.
- `set_pin_rule(one, other, weight)`
- `set_rectangle(width, height, *, radius=0.0, hole=0.0, inset=None) -> Sketch`: Gives the board a rectangle as its outline, its lower left corner at (0, 0), and returns the sketch, all dimensioned. radius: of the corners; hole: the diameter of a hole in each corner, inset mm from both edges.
- `tooling_hole(at, diameter)`: Adds a hole without copper to the sketch of the outline.
- `track(net, points: list[object], *, layer='top-copper', width=None, over=None, style='direct', diagonal_first=False, check=True, stop=False, replace=False) -> list[BoardTrack]`: Draws a track through the places given and returns its pieces. style: "direct", straight from each to the next; "45", in two pieces at 45 degrees, diagonal_first or last; "rounded", the same with round corners. With two places and over, a third place on the way, it is an arc. Without a width it has the usual one of its net's class on the layer. Raises an error where it would break a rule; stop=True: ends there instead; check=False: is drawn all the same, and marked. replace=True: takes the old way between the two ends out, if that has no branches.
- `update_from_library(only=None) -> int`: Updates saved components by name in one undo step. None takes all available changes. Returns the count. Placed footprints stay as they are until update_from_schematic().
- `update_from_schematic(only: list[LayoutDifference] | None=None, *, tracks='keep') -> list[LayoutDifference]`: Brings the layout up to date with the circuit in one step, and returns the list of what was different, each with applied. What it left unclear is at the end. only: a list of differences to take, otherwise all that can be done. New components are put beside the board. Those that are gone leave it, unless they are locked. A changed footprint keeps its place and the tracks to pads that are still there. Copper gets the net of the pads it touches; where these are on several nets it stays as it is. tracks: "keep" those that led to what is gone, or "take" them away, back to the next pad or branch.
- `via(net, at, *, size=None, hole=None, check=True) -> BoardVia`: Places a via through all layers. Without sizes it has the usual ones of its net's class. Raises an error where it would break a rule; check=False: is placed all the same, and marked.

### BoardArea

An area of copper, filled round everything that is not of its net.

- `copper_size`: Of its copper, in square mm.
- `cuts`: The pieces cut out of it.
- `distance` (can be set): At least, from copper and holes of other nets, in mm. The rules may ask for more.
- `fewest_spokes` (can be set): Pads with fewer are in weak_pads.
- `filled`: Whether its copper is there and as it should be now.
- `from_edge` (can be set): How far inside the edge of the board it ends, in mm, whatever edge that gets later. None when it has an outline.
- `holes` (can be set): How it joins pads with a hole.
- `islands` (can be set): Pieces that touch nothing of the net: "remove", "keep", or the side in mm of a square: larger ones stay.
- `layer` (can be set)
- `locked` (can be set): Whether it stays where it is when others make room.
- `narrowest` (can be set): Nothing narrower is left of it, in mm.
- `net` (can be set): The name of its net; None gives it none.
- `order` (can be set): Where two areas of different nets meet, the lower one keeps away. Of equal ones that is the larger.
- `outline` (can be set): Its corners as for area(). None when it goes along with the edge of the board.
- `pads` (can be set): How it joins pads without a hole: "spokes", "solid" or "none".
- `spoke_angle` (can be set): Of the first one, in degrees, as the pad is turned.
- `spoke_gap` (can be set): In mm: what the spokes go across.
- `spoke_width` (can be set): In mm.
- `spokes` (can be set): How many join a pad.
- `vias` (can be set): How it joins vias.
- `weak_pads`: Pads and vias of its net that have fewer spokes left than fewest_spokes. They are joined badly, or not at all.
- `copy_to(layer) -> BoardArea`: The same area on another layer of copper.
- `covers(at) -> bool`: Whether its copper lies at a place (x, y).
- `cut(outline)`: Cuts a piece out of it, with corners as for area().
- `remove()`: Takes it out.
- `remove_cut(index)`: Fills that piece again: one of cuts, from 0.

### BoardComponent

A part of a board's circuit.

- `alternatives` (can be set): What can be fitted instead: a list of (part number, maker). Without any of its own, the other numbers of its library component.
- `at`: Where it is on its page: (x, y). Set it with move().
- `do_not_fit` (can be set): Whether it is left off the finished board.
- `fields`: What else is known of it, by name.
- `footprint` (can be set)
- `locked` (can be set): Whether it keeps its reference when the components are numbered again.
- `mirrored`
- `part`: The library's component it was placed as, by the name of the board's copy; "" for a symbol alone.
- `part_number` (can be set)
- `pins`: Where wires meet its pins, by number: (x, y) on the page it is drawn on.
- `reference` (can be set)
- `symbol`
- `turns`: Quarter turns counter-clockwise.
- `units`: The pieces it is drawn in: a list of (unit, name, page), such as (2, "U1B", <BoardPage>). page is None for one that is not placed yet.
- `value` (can be set)
- `mirror(*, unit=1)`: Mirrors it left to right where it is.
- `move(at, *, unit=1)`: Moves it to another place on its page. Wires stay where they are.
- `remove()`: Takes it out of the circuit and off its page. Wires stay.
- `set_field(name, value)`: Sets what is known of it under this name, or takes it away with None.
- `swap(unit, other: BoardComponent, other_unit)`: Lets two pieces with the same pins change places: two gates of one component, or of two of a kind. The wires stay where they are. One that is not placed yet takes the other's place.
- `turn(turns=1, *, unit=1)`: Turns it where it is, by quarter turns counter-clockwise.

### BoardHole

A hole of the board itself, such as one for a screw: a circle or a slot in the outline.

- `at`: Its middle: (x, y) in mm.
- `ends`: Between which places the tool goes for a slot. For a round hole both are its middle.
- `name` (can be set)
- `plated` (can be set): Whether there is copper on its wall.
- `size` (can be set): Its diameter in mm, or how wide a slot is. A dimension in the outline that sets it changes with it.
- `remove()`: Takes its lines out of the outline.

### BoardKeepOut

A part of the board where some things may not be, or parts only up to a height.

- `areas` (can be set): Whether copper areas are kept out.
- `height` (can be set): Parts up to this height in mm may stand there after all. 0: none.
- `layers` (can be set): The copper it is for; the outer layers also stand for their side of the board. An empty list: all of it.
- `locked` (can be set): Whether the window leaves it as it is.
- `name` (can be set): Also the name of its sketch. When another sketch has it, it gets a number.
- `outline`: Its corners as worked out from the sketch, with arcs in short straight pieces. Empty while the sketch does not close.
- `parts` (can be set): Whether parts are kept out. See `height`.
- `side` (can be set): "top", "bottom" or "both"; "inner" when it is only for layers inside the board.
- `sketch`: Its lines, to be drawn and dimensioned with the functions of a sketch.
- `tracks` (can be set): Whether tracks are kept out.
- `vias` (can be set): Whether vias are kept out.
- `remove()`: Takes it and its sketch off the board.

### BoardMark

A text, a logo or another drawing on a board.

- `area`: What is printed of it, in square mm.
- `layer`
- `locked` (can be set): Whether it stays where it is when others make room.
- `negative`: Whether it is cut out of the copper areas of its layer.
- `text`: Its words, with the fields filled in. Empty: it is no text.
- `remove()`: Takes it off the board.

### BoardPad

A pad of a placed component, as it was when asked for.

- `at`: Its middle: (x, y) in mm.
- `net`: The name of its net; "" for none.
- `number`
- `side`: "top", "bottom", or "both" with a hole.

### BoardPage

A page of a board's circuit. Places are (x, y) in mm from the lower left corner, rounded to the grid of 2.54 mm that all symbols and wires stand on.

- `marks`: The labels, supplies and "not connected" marks on it.
- `name` (can be set)
- `number` (can be set): Its place among the pages, from 1. Set it to move the page there.
- `page_marks`: Where signals go on, as the page shows it: a list of dicts with name, text ("/3.B4"), page, field and at. page is None where the text only says how many more pages have the signal.
- `paper` (can be set): "A3", "ANSI B" ...
- `portrait` (can be set)
- `bus(*args, name="", everywhere=True) -> PageMark | None`: Draws a bus, a thick line for several signals, through these places, e.g. page.bus((50, 20), (50, 60), name='D[0..7]'), and returns the PageMark of its name. Wires are not joined to it by touching it: they get the name of a signal, as join_bus() does.
- `copied(components=None) -> CircuitCopy`: Takes along what is on the page, or these components with the wires, names and supplies between them, to paste() it anywhere: on this page, on another one or in another board.
- `copy(components: list[BoardComponent], by) -> list[BoardComponent]`: Copies components of one page, of this board or another, to this page, moved by (x, y). They get the next free references.
- `export(path, *, colour=False)`: Saves the page with its border and title block as a .pdf, .svg, .dxf or .png file.
- `join_bus(bus, component: BoardComponent, start=None, *, pins=None, signals: list[str]=[], reverse=False) -> list`: Joins a bus to the pins of a component, each by a wire with the name of its signal. bus: its name, or the PageMark. start: one of the pins; the others are found by name (SDA with I2C.SDA), by number (D0 to D7 with A8 to A15) or by their place. pins: all of them, in the order of the signals. reverse: the other way round. signals: only these. Pins in use are left alone. Returns a list of (signal, pin, why it was left alone or "").
- `junction(at)`: Joins the wires that cross there.
- `label(text, at, *, everywhere=True, turns=None, join=False) -> PageMark`: Names the wire or pin there: at is (x, y) or a pin such as "R1.2". Wires of one name are one net, on other pages too; with everywhere=False on this page alone, and the net is called "Page 1/SDA" then. A name with several signals, such as D[0..7] or I2C{SDA SCL}, belongs on a bus. turns: the way it is written, in quarter turns; without it away from the wire's end. Raises an error when it would join two nets that have names already, unless join=True. Returns the PageMark.
- `no_connect(at) -> PageMark`: Marks a pin as open on purpose: (x, y), or "U1.4". One that is connected raises an error.
- `paste(copied: CircuitCopy, by, *, turns=0, mirrored=False, names='same') -> PastedCircuit`: Puts down a circuit that was copied(), moved by (x, y) and turned about its middle. Components get the next free references. With names="same" its signals join those with the same names here. With "new" it stands for itself: SDA becomes SDA_2. Supplies are the same either way. What the board has already is not brought twice.
- `place(part, at, *, reference="", value="", footprint="", turns=0, mirrored=False, unit=0) -> BoardComponent`: Places a new component and returns it. part is one of a library, from find_parts() or library_part(), the name of a symbol from standard_symbols(), or a symbol as a dictionary, as symbol_from_pins() makes. The board gets a copy of everything the part is made of. Without a reference it gets the next free one (R1, R2, ...). turns: quarter turns counter-clockwise. component.pins says where its pins are then. A component drawn in several units: give the one placed before as part, for the next unit that is missing or this one.
- `place_parts_list(at=None) -> int`: Puts the parts list on the page as a table, with its upper left corner there. It goes on in the next one of the board where it does not fit; returns how many rows are on none.
- `remove()`: Takes the page out of the circuit, and the components that are drawn on it alone.
- `remove_parts_list()`: Takes the tables with the parts list off the page.
- `supply(name, at, *, symbol=None, turns=0, join=False) -> PageMark`: Puts a supply or ground there, on (x, y) or a pin: everything of its name is one net, all over the design. symbol: one of supply_symbols(), or a symbol as a dictionary with "supply": True; without it the one that supplies() has for the name.
- `wire(*args, label="", everywhere=True, join=False)`: Draws a wire between pins, e.g. page.wire('R1.2', 'U1.7'), with square corners around symbols. Give (x, y) places in mm for explicit corners or ends. Pure coordinate paths use straight segments. A crossing needs junction() to join. label: a name for it, as label() gives one.

### BoardRules

Board rules in mm. A net has the rule of its class, else the board's; in each, a rule for the layer comes before the one for all layers. Between two nets a rule for the pair of classes comes first, else the stricter of the two nets' own. Preview. Check the offer before ordering.

- `classes`: Class names and patterns in matching order.
- `origin`: Source, date and scope of the starting offer. The design can differ from it.
- `rows`: The values set explicitly in each scope.
- `assign(net, name="")`: Choose a class by hand. Omit name to follow the patterns again.
- `class_of(net) -> str`: The class of the named net now.
- `compare(file) -> list`: List stricter and looser limits than an offer or file, without changing the board. Usual drawing sizes are choices rather than limits.
- `define_class(name, patterns: list[str]=[])`: Add a class or replace its patterns. The first matching pattern wins. * matches any text, ? one character. Matching is case sensitive over the whole name. The fallback is signal.
- `get(key, net="", other="", layer="") -> dict`: Look up a rule for zero, one or two net names. Returns value (None if unset), net_class, other_class and layer of the winning rule. An empty layer asks for all-layer rules.
- `load(file)`: Replace the rule values from two-layer, four-layer or a rule file. Keeps the circuit's classes.
- `save(file)`: Write the design's rule values and their origin as a JSON file.
- `set(values: dict, *, net_class="", other_class="", layer="")`: Change a dictionary of sizes together. Use None to remove an override. Keys are clearance, track_min, track_width, track_max, pad_clearance, pad_track, hole_clearance, via_hole_min, via_diameter_min, via_hole, via_diameter, via_ring, hole_min, hole_max, unplated_min, ring, edge, hole_spacing, via_spacing, mask_bridge, silk_width and silk_to_pad. A pair of classes has distances only: clearance, pad_clearance, pad_track, hole_clearance, hole_spacing and via_spacing.

### BoardTrack

A piece of a track, round at both ends.

- `end`
- `layer`
- `locked` (can be set): Whether it stays where it is when others make room.
- `net`
- `over`: A place on the way when it is an arc, otherwise None.
- `rule_override`: Whether it was drawn with check=False where it breaks a rule.
- `start`
- `width`
- `change(*, width=None, layer=None, check=True)`: Changes the width in mm or the layer. Raises an error when that would break a rule or a connection; check=False: only the rules are let go.
- `delete_run(whole=False)`: Takes it out as far as the next branch or pad on both sides; whole=True: all from pad to pad, with its vias and branches. What is locked stays.
- `drag(start, to, *, grip=0.1, check=True)`: Takes the track at start, a place on it, to another place. An end no further than grip mm from start moves alone. Otherwise the piece is slid, and what it is joined to follows and keeps its direction.
- `remove()`: Takes it out.

### BoardVia

A hole with copper in it that joins all layers.

- `at`
- `hole`
- `locked` (can be set): Whether it stays where it is when others make room.
- `net`
- `rule_override`: Whether it was placed with check=False where it breaks a rule.
- `size`
- `move_to(at, *, check=True)`: Moves it with the tracks that end there.
- `remove()`: Takes it out.

### CircuitCopy

A circuit taken from a page with BoardPage.copied(), complete with symbols, footprints and the pages of its blocks.


### CircuitFinding

Something the electrical check has found, as it was then.

- `help`: What to do about it.
- `ignored`: Why it may stay. Empty: it counts.
- `kind`: pins-clash, supplies-meet, supply-open, input-open, mark-in-use, piece-missing, reference, one-pin, pin-open, names-alike, bus-gap, no-symbol, no-footprint, no-value or drawing.
- `net`: The name of the net it is about, or None.
- `page`: Where to look, or None.
- `pins`: The pins it is about, as (reference, number). The number is empty when it is about the part.
- `text`
- `weight`: "error" or "warning".
- `count_again()`: Undoes ignore().
- `ignore(reason)`: Takes it out of the count, in this design and its file. It comes back when it gets worse, such as a third output on the net.
- `mark_open()`: Marks the open pin it is about as not connected.

### ComponentPattern

Copies of components in a row, round an axis or mirrored.

- `copies`: The components it makes.
- `count` (can be set): How many of each component, with the one copied.
- `kind`: "linear", "circular" or "mirror".
- `message`: Why it makes no copies, or what is not quite as asked; empty when all is well.
- `name` (can be set)
- `reverse` (can be set)
- `seeds`: The components it copies.
- `skip` (can be set): Copies left out: numbers (1 is the first after the original), or (component, number) for one of several components it copies.
- `spacing` (can be set): mm from one copy to the next in a row; degrees round an axis (0: evenly all the way round).
- `suppressed` (can be set)
- `delete()`: Deletes it, its copies and the mates to them.

### Connection

A connection point or a clip of a part, as it was when asked for.

- `allowance`: Extra insertion length in mm.
- `direction`: The way wires leave.
- `kind`: "pins" or "clip".
- `largest`: The thickest bundle a clip holds, in mm, or None.
- `name`
- `pins`: The pins in the order they are counted; none in a clip.
- `position`: The first pin, or the middle of the clip: (x, y, z) in mm.
- `straight`: How far a wire runs straight, in mm.
- `up`

### Electrical (also everything of Document)

A wiring project. Lists are snapshots with stable string ids.

- `assembly_path`: The linked assembly path, empty for a standalone project.
- `assembly_problem`: Why the assembly could not be found, empty if all is well.
- `board_changes`: What is different on the boards of this project from the pins it knows: dictionaries of kind (gone, signal, number, name or new), device and pin ids, number, before, now, the numbers of the wires on the pin, and text.
- `board_problems`: Why a board cannot be read, by device id. Its last known pins are kept.
- `cables`: Cables with tag, type and the ids of their wires in core order.
- `check_weights`: How much each kind of finding weighs in this project: "off", "warning" or "error".
- `devices`: Devices as dictionaries of id, tag, part_number and board, the file of a circuit board or empty.
- `harnesses`: Harnesses with name and the ids of their wires.
- `pins`: Pins as dictionaries of id, device id, number, name, kind and signal, which only those of a circuit board have.
- `report_names`: The preset and saved report names.
- `signal_words`: What the words in names of signals mean: "ground", "supply", "sends", "receives", or "nothing" for one that takes the meaning from the whole name, such as SENSE. # stands for a number: #V.
- `signals`: Connected groups with name and lists of pin, wire and splice ids, worked out from the wiring.
- `splices`: Splices as dictionaries of id and tag.
- `unrouted`: Wire numbers without a route in the linked assembly, including unmatched ends.
- `wires`: Connection table rows with stable wire and terminal ids. Empty from or to means an open end.
- `add_board(board, tag="") -> str`: Add a circuit board (.blpcb), or a part that holds one, as one device and return its id. Its pins are those of the board's connectors, such as J1.3, with their signals. An empty tag takes the next free A number. Connect them as 'A1.J1.3'.
- `add_cable(tag, cores: list[str]) -> str`: Group wire ids in core order and return the cable id.
- `add_device(tag="", part_number="") -> str`: Add a device and return its id. An empty tag takes the next free D number.
- `add_harness(name, wires: list[str]) -> str`: Group wire ids in a harness and return its id.
- `add_pin(device, number, name="", kind='unspecified') -> str`: Add a pin to a device by id and return the pin id.
- `add_splice(tag) -> str`: Add a splice and return its terminal id.
- `add_wire(start, end, number="", note="") -> str`: Join two pin or splice ids and return the wire id. An empty string leaves that end open.
- `apply_cut_defaults(harness: Part)`: Apply or refresh this project's cut settings in a harness part. Local overrides are kept.
- `bind_device(device, component="")`: Match a device tag to an assembly component name or slash-separated path. Omit the component to use a unique name or part number match.
- `bind_devices() -> list[str]`: Match every device without a component whose name or part number fits just one. Returns the tags still without.
- `check_wiring(*, ignored=False) -> list[WiringFinding]`: What the wires join or leave open and should not, and what does not fit: a list of WiringFinding, empty when nothing was found. That does not say that the wiring is safe. Pins are judged by their kind, or by the name of their signal. The linked assembly and the parts of harnesses are read for terminals, clips and bends. ignored: with those somebody has given a reason for.
- `connect(start, end, *, wire="", colour="", type="", size="", signal="", cable="", core="", harness="", note="") -> str`: Connect 'J1.3' to 'M1.U', creating devices and pins as needed. wire is the new wire number. Use @S1 for a splice or an empty string for an open end. Return the wire id.
- `cuts_current(harness: Part) -> bool`: Whether the harness has this project's latest cut settings.
- `delete_report(name)`: Remove a saved report. Presets cannot be removed.
- `delete_wires(numbers: list[str])`: Delete wires by number, out of their cable and harness too. Their numbers are not given again.
- `export_connections(path)`: Write the connection table as UTF-8 CSV, including explicit signal names and cable core marks.
- `export_wiring(path, format="")`: Write harness, yaml, export, signals or blocks. By default the extension chooses the format (.harness, .yaml, .net, .signals, .blocks). Netlists keep connectivity only.
- `harness(name, wires: list[str]=[], path=None, diameter=0.0) -> Part`: Make a fixed harness part beside the assembly or at a new .blpart path. Return the open part. Use the table group of this name, adding any wire numbers given. Supply an outside diameter in mm for untyped wires.
- `harness_current(part: Part) -> bool`: Whether the part holds this project's current harness data.
- `import_connections(path, *, preview=False) -> dict`: Import a connection CSV in one undo step, matching by wire number or by both ends. Return added, changed and unchanged wire numbers, new devices and new pins of known devices. preview=True leaves the project alone.
- `import_wiring(path, *, devices=None, nets=None, preview=False) -> dict`: Read a netlist, line harness or harness YAML by content. Returns the format, available devices and nets, changes and notes. For netlists, select devices and nets by name (default all). Three or more selected pins on one net meet at a splice. preview=True leaves the project alone.
- `link_assembly(assembly)`: Link a saved assembly or its path. Pass None to unlink.
- `move_in_diagram(id, *, side="", row=0, page=0)`: Move a box or wire by diagram item id or choose a pin side (left or right). Page and row start at 1. Zero leaves that position alone.
- `name_signal(anchor, name)`: Name a signal at a pin or splice id. An empty name clears the label.
- `pin_rule(one, other) -> str`: Whether two kinds of pin may be joined: "off" (they may), "warning" or "error". Kinds are those of add_pin.
- `report(name, *, csv=None, pdf=None) -> list[list[str]]`: Return the current rows, headings first. Optionally write CSV or paged PDF. Use 'wire lengths' for totals by type. Missing or out-of-date harness cuts and unknown masses leave blanks.
- `save_report(name, source, *, columns=None, order=None, group_by=None, sums=None, filter="", page_rows=30)`: Save a named report based on a preset. Lists use column headings. Prefix an order key with - for descending. Filter by text or Column=value. Rows of one group become one, with sums and their Count. Sums without grouping give one total. Choose 1 to 30 rows per sheet.
- `set_check_weight(kind, weight)`
- `set_cut_defaults(**filters)`: Set project defaults for start and end insertion lengths, slack percent, step and moving. None clears a field.
- `set_pin_rule(one, other, weight)`
- `set_signal_word(word, meaning | None)`: Adds or changes a word of signal_words in this project. None takes it out.
- `update_boards(devices: list[str]=[]) -> bool`: Take over how the boards are now, of these devices or of all. Pins that are gone stay while they have wires. Returns whether anything was different.
- `update_harness(part: Part)`: Refresh the open harness from the table as one undoable part edit. Save the part to keep the change.
- `wiring_diagram(path=None, *, review=False, reset=False) -> dict`: Lay out the project, keeping previous positions by id. Returns pages (count), items and files. Pages and rows start at 1. Pin rows are relative to their box. Give a PDF, SVG or DXF path to export. review clears new marks and reset starts a fresh layout.

### ExplodedView

Components moved apart step by step to show how they go together. Only where they are shown changes: placements and mates stay. One exploded view is shown at a time.

- `lines` (can be set): Whether it draws explode lines from where each component was to where it is shown.
- `message`: Which of its steps move nothing while it is shown, and why; empty when all of them do.
- `name` (can be set)
- `shown`: Whether it is the exploded view shown.
- `steps`: Its steps in order, as (components, distance); a reversed step's distance is negative.
- `add_step(components, along, distance, *, reverse=False)`: Moves a component (or a list of them) `distance` along a straight edge, an axis, a flat face's normal or "X", "Y", "Z" ("-X": the other way), after the steps before it, and shows the exploded view. Parts of a sub-assembly move alone too: give some of its `components`.
- `collapse()`: Puts everything back where its mates put it.
- `delete()`: Deletes it, collapsed.
- `explode()`: Shows it.
- `remove_step(index)`: Takes a step out.

### FileFinding

Something that files for a factory show differently from the board.

- `at`: Where on the board, (x, y) in mm, or None.
- `file`: The name of the file. Empty: it is about none, or about several.
- `help`: What to do about it.
- `kind`: unreadable, no-file, second-file, other-layer, misnamed, lies (mirrored, turned or moved as a whole), joined, cut, copper, net-name, hole, edge, mask, paste, print, placement or parts-list.
- `layer`: Such as "top-copper", or None.
- `part`: The reference of the part it is about, or None.
- `text`
- `weight`: "error", or "warning" when it is about print only.
- `width`: In mm, how wide the difference is at its widest. 0: it is none of an area.

### Footprint

A working copy, in mm. Pad indices count from zero in drawing order. Pass .drawing for pads alone, or use apply_to(board) to include a mounted model.

- `detached`: A change has broken the link to the package dimensions.
- `drawing` (can be set): A dictionary like a footprint file. Assign the changed copy to edit any item, including prints, courtyard, pinOne and body (offset and turn are triples).
- `package`: The original package dimensions for the body, or None.
- `pin_clearances`: Free space in mm at each matched pad or hole. Negative means interference.
- `problems`: What the live check found, including pins without pads.
- `symbol` (can be set): The standard symbol to check against the pads.
- `apply_to(board: Board)`: Copy this footprint and its model into the board in one undo step.
- `copy(indices: list[int], by, *, mirror_x=False, mirror_y=False)`: Copy by (dx, dy) after reversing X or Y about the origin. Numbered pads get free numbers.
- `distance(first, second, distance=None) -> float`: Read a centre distance, or set it by moving the second pad along the line of centres.
- `draw(item: dict)`: Add a print on a layer: line (two ends), arc (centre with radius, from and sweep), area (vertices), or text (with at and height). Give width for strokes.
- `from_model(file, ends=None, *, group=0, density='normal')`: Make pads from model_pins(file). Give a group or a list of (end index, pad number as text), optionally adding 'flat' or 'hole' to a row. An empty number is a peg. The line from the first pin to the second is X. Pins in holes are placed by the first, flat ones by their middle.
- `generate(package: dict)`: Start again from package dimensions as in LibraryPart.add_footprint.
- `mount_model(file, ends=None, *, group=0)`: Align a part or STEP body to existing pads. Give pairs as for from_model. The first two set the placement.
- `open(path)`: Read a footprint file as one undoable change.
- `opening_area(index, layer='mask') -> float`: Area of a pad's mask or paste opening in square mm.
- `pad(pad: dict, *, sketch=None)`: Add one pad. Give number, at, shape and size or a polygon outline relative to at. Optional hole is a diameter or slot (width, height), plated is a bool. mask and paste take expansion per side or False. A closed sketch supplies the polygon.
- `pattern(pad: dict, columns, *, rows=1, pitch=(0, 0), centre=None, sweep=360.0, prefix="", start=1, step=1, snake=False)`: Place a row or grid from the first pad with pitch (dx, dy). snake reverses alternate rows. With centre, turn the pad round it instead. A partial sweep in degrees includes both ends.
- `redo() -> bool`: Repeat one undone edit.
- `refresh_model(apply=False) -> list`: List changes to the source. With apply=True update the model and generated pads as one edit.
- `renumber(indices: list[int], *, prefix="", start=1, step=1)`: Number the pads in the order given.
- `save(path)`: Write a footprint file with the original package if present.
- `undo() -> bool`: Undo one edit, returning False if there was none.

### GerberView

Read-only Gerber and drill artwork.

- `from_below` (can be set): Look from below and reverse the order.
- `layers`: Layers from the top with their stable indices and filled areas in square mm.
- `warnings`: Unknown commands, older commands and file problems.
- `compare(other: GerberView) -> GerberView`: A new view of additions in green, removals in red and what both have in grey.
- `highlight(net="")`: Light a named net or clear the highlight.
- `inspect(at: tuple[float, float]) -> list`: Visible shapes at (x,y) in mm, from nearest to farthest.
- `layer(index, *, role=None, visible=None, opacity=None, colour=None)`: Correct a function such as Copper,Top or change how a layer is shown.
- `measure(first: tuple[float, float], second: tuple[float, float], *, centres=False) -> float`: Distance in mm between the nearest edges at two picks, or between centres.
- `picture(path, *, pixels_per_mm=20.0)`: Save a true-size SVG or PNG of the visible layers.

### InnerComponent

A component inside a sub-assembly (Component.components).

- `components`: Components one level deeper, for mates, sketches and route guides.
- `name`
- `position`: Where its part's origin is in this assembly.
- `shown_at`: The same where it is shown: moved by the exploded view shown.
- `coordinate_system(name, element='frame') -> Reference`: A frame, connection or element on this occurrence, as for Component.coordinate_system.
- `drag(to, grab=None)`: Pulls it, in a flexible sub-assembly, towards the point `to`, by its point `grab` or by its origin. It goes as near as the mates in the sub-assembly and those of this assembly let it; another copy of the sub-assembly stays.
- `reference_point(name) -> Reference`: A point on this occurrence for a mate or linked sketch.

### LayoutDifference

Something the circuit and the layout of a board say differently, as it was when asked for.

- `applied`: Whether the update that returned it has done it.
- `before`: What the layout has: a footprint, a value, a name or a net.
- `kind`: "new" or "gone" (a component), "footprint", "value" or "reference" (of one), "pins" (on another net), "net name", or "copper" (whose net is gone, or that joins several).
- `locked`: A component that is gone from the circuit and locked on the board. It only leaves when it is given in only.
- `note`: What an update does about it, or why it cannot.
- `now`: What the circuit has.
- `pins`: The pins it is about, each as (reference, pin).
- `ready`: Whether an update can do it: "yes", "no", or "with tracks", which is with tracks="take".
- `reference`: The component, as the circuit calls it; "" when it is about a net.
- `text`: In a sentence.

### Library

A folder of components: small JSON files that can be shared, or kept in version control.

- `folder`
- `name`
- `parts`: The names of its components.
- `problems`: Why it cannot be read, or which files in it cannot be used.
- `read_only`: The one that comes with the program cannot be changed.
- `check() -> list`: Checks the library on disk. Each finding gives part, area, item and reason.
- `delete(name)`: Deletes a component's file. Its symbol and footprints stay, for others that use them.
- `part(name) -> LibraryPart`: A copy of a component.
- `remove()`: Takes the library off the list. The folder stays as it is.

### LibraryPart

A component as a library has it: a symbol, footprints with their 3D bodies, and which pin is which pad. It is a copy: changing it changes no library until it is saved.

- `built` (can be set): Who has built a board with it, and when. "": nobody that we know of.
- `data_sheet` (can be set): A web address.
- `description` (can be set): One line for people.
- `electrical` (can be set): Catalogue data as in part.electrical. The preferred maker and number and the description are shared with the circuit entry. Pins stay on the mechanical part.
- `family` (can be set)
- `fields` (can be set): What else is known of it, by name. A copy: set it again to change it.
- `footprints`: The names of its footprints. The first is the usual one.
- `library_checks`: The checks of the component, its symbol and its footprints together.
- `name` (can be set): Unique in its library.
- `numbers` (can be set): A list of (maker, part number), the preferred one first.
- `omitted`: What could not be brought in when reading files.
- `part_file` (can be set): Path of the mechanical part. A relative path starts in the library folder.
- `problems`: What is missing, or does not fit together, in words. Empty: it can be used as it is.
- `symbol` (can be set): The name of its symbol. Takes a dictionary like a symbol file as well.
- `value` (can be set): What a placed one gets as its value.
- `words` (can be set): To find it by, besides its name and what else it says.
- `add_footprint(footprint=None, *, package=None, density='normal', pins: dict={}, alone=[], model="") -> str`: Adds a footprint, in place of one with its name, and returns the name. package: a name from starter_packages(), such as 'SOIC-8', or the dimensions from the data sheet, in mm, such as {"name": "0603", "kind": "chip", "span": [1.5, 1.7], "foot": [0.1, 0.5], "leadWidth": [0.7, 0.9], "height": [0.35, 0.55]}; the footprint and the 3D body are worked out from them. kind: chip, moulded, small-outline, quad, no-lead-two, no-lead-four, ball-grid, dual-in-line, header, upright or lying. density: how much room for solder: "compact", "normal" or "generous". Or footprint: a dictionary like a footprint file. pins: which pads a pin has where its number is not that of the pad, such as {"3": ["3", "5"]}; alone: pads that belong to no pin; model: a file with the 3D body. Pass a mounted Footprint directly to include its saved model copy.
- `check() -> list`: Checks the component and its drawings. Each finding gives part, area, item and reason.
- `save(library=None) -> Library`: Saves it in a library, in place of one with its name, and returns the library. None: your own.

### MotionStudy

A saved motor programme and its recorded assembly placements.

- `contact_components`: The components it checks for contact.
- `contacts`: Zero-based indices of frames stopped by contact.
- `fps` (can be set)
- `motors`: Its motors.
- `name` (can be set)
- `notes`: Motors that asked for more than their mates' limits allow, and from when, or an empty string.
- `out_of_date`: Whether the assembly has changed since the recording: a part or mate changed, or a component moved. The recording still gives the old motion then; run the study again.
- `recorded`: Whether there is a recording. Changing the study throws it away.
- `seconds` (can be set)
- `stopped`: First unreachable frame and reason, or an empty string.
- `times`: Times of the recorded frames in seconds.
- `assembly_at(frame) -> bl::python::PyAssembly`: A new assembly document with everything where it was at a zero-based frame (-1: the last), fixed and without mates: for a picture, an export or an interference check of that moment.
- `check_cables(clashes=False) -> list`: Whether the cables of this assembly (not those inside a sub-assembly) are long enough and bent wide enough at every recorded moment: an estimate, in which what a cable does not need hangs between its guides. A list of dicts: name, wire, available (its cut length less what the ends take), flexes (False: its guides carry it along as it is), limit (its smallest bend radius, 0 when its data has none), samples, and least_slack and tightest, the numbers of two samples. Each sample has time, slack (negative: too short), at (the guide that has moved farthest), radius (None: straight), bend_at, short, tight, and clashes, the names of the parts it touches when `clashes` asks for them (slower).
- `contact(components: list[Component])`: Check for contact between these solid components, two or more. Pass [] to disable.
- `delete()`: Delete the study and its recording.
- `export_csv(path)`: Write time, contact and all recorded placements as CSV. The columns are named after the components: "arm<1>.x_mm".
- `motor(mate: Mate, *, speed=0.0, start=0.0, keys: list[tuple[float, float]]=(), smooth=False, expression="")`: Add or replace a motor. Use start + speed*t, keys=[(second, value), ...] with optional smooth interpolation, or an expression in t (seconds). Values are mm or degrees. Concentric turns are relative to the initial position, hinge turns to the hinge zero.
- `placement(frame, component: Component) -> tuple[tuple, tuple[float, float, float, float]]`: Recorded (position, quaternion xyzw) at a zero-based frame.
- `remove_motor(mate: Mate)`: Remove the motor on this mate.
- `run() -> int`: Record placements and return the frame count, including time zero. Check stopped for an early stop.
- `values(component: Component, quantity, *, point=None, other=None, to=None, axis=2) -> list[float]`: Plot x, y, z, speed (mm/s), angle (degrees about world axis 0, 1 or 2) or distance (mm). Points are local to their component. Without other, to is a world point.

### Motor

What drives a mate in a motion study. MotionStudy.motor() with the same mate changes it.

- `expression`: Its formula in t, or "".
- `keys`: [(second, value), ...], empty without a table.
- `mate`
- `smooth`
- `speed`: mm or degrees a second.
- `start`: mm or degrees at time zero.
- `remove()`: Remove it from the study.

### Net

Pins that are connected, as they were when asked for.

- `id`: Stays the same as long as it is the same net, under another name too.
- `name`
- `pins`: A list of (reference, pin number).

### OpenConnection

Two places that belong together and are not joined yet, as they were when asked for.

- `end`
- `length`: In mm, straight. 0: copper on two layers that only lacks a via.
- `net`
- `start`

### PageMark

A name, a supply or a "not connected" mark on a page of a circuit.

- `at`: (x, y) on its page.
- `everywhere` (can be set): Whether a label holds on all pages, or on its own alone.
- `kind`: "label", "bus" (the name of one), "port", "supply" or "not connected".
- `net`: The name of the net it stands on; None when it is on nothing, or on a bus.
- `page`
- `text`: The name as it is written. Board.rename_net() changes it everywhere, rename() here alone.
- `move(at, *, join=False)`: Puts it elsewhere: (x, y) or a pin. Wires stay with a label or a mark that is taken away; a supply takes them along.
- `remove()`
- `rename(text, *, join=False)`: Another name for this one alone: what is on it leaves its net.

### PartEdit

A part being edited in assembly coordinates.

- `part`: The part document. Save it to keep changes on disk.
- `extrude(sketch: Sketch, up_to: Face, cut=False, reverse=False) -> Feature`: Extrude to a face on another component. Follow the face when it moves.
- `finish() -> Assembly`: Finish editing and refresh the assembly, which is the active document again. The part stays open; save it to keep its changes.
- `project(sketch: Sketch, edges, offset=0) -> list[Entity]`: Project component edges into a sketch, optionally offset in mm. Given a face instead of edges, all its edges, as they are from then on: a hole made in it later comes along, one that goes leaves the sketch.
- `project_outline(edges, offset=0, *, replace=False) -> Sketch`: Link outline curves to a housing face or list of edges. Offset in mm. replace=True starts a new outline. Returns the sketch. Use part.external_references to freeze or break individual links.
- `sketch(on) -> Sketch`: Follow a component face, plane, reference point or coordinate system with a sketch.

### PastedCircuit

What BoardPage.paste() put down.

- `components`: The new components, those in blocks that came along among them.
- `notes`: In words: nets it joined, and names that something else has in this design.
- `renamed`: The signals that have a new name: {"SDA": "SDA_2"}.

### Pattern

Copies of curves and points in rows or round a centre. Each copy follows its seed: change the seed (or dimension it) and every copy changes.

- `angle` (can be set): How far round a circular pattern goes, degrees, counter-clockwise (negative: clockwise); 360 spaces the copies evenly.
- `center`: The point a circular pattern goes round, or None.
- `copies`: One list per place, the seeds' copies in their order.
- `count` (can be set): How many places in a row, or round the centre, the seed's counted.
- `count2` (can be set): How many rows.
- `direction` (can be set): The line the rows follow, or their angle in degrees.
- `direction2` (can be set): The line the rows are stacked along, or its angle in degrees.
- `kind`
- `name`
- `seeds`: What it copies.
- `skipped`: The places whose copies were deleted, as (i, j): they stay empty until restore().
- `spacing` (can be set): How far apart the places in a row are.
- `spacing2` (can be set): How far apart the rows are.
- `delete()`: Removes the copies; the seeds stay.
- `restore()`: Brings back the copies that were deleted.

### Pin

One pin of a connection point.

- `name`
- `number`
- `position`: (x, y, z) in mm.
- `signal`

### PlacedPart

A component on the board.

- `angle`: Degrees, counter-clockwise as seen from above.
- `at`
- `locked` (can be set): Whether it stays where it is when others make room.
- `pads`
- `reference`
- `side`
- `remove()`: Takes it off the board. It stays in the circuit.

### Text

Words in a sketch, their letters closed curves from an installed font.

- `align` (can be set): "left", "centre" or "right": its lines about where it starts, or along the curve it follows.
- `along`: The line or arc it follows, or None.
- `anchor`: The point where it starts (dimension or relate it to place the text), or None if it follows a curve.
- `angle` (can be set): Which way its lines run, degrees from the sketch's x axis (not for a text that follows a curve).
- `bold` (can be set)
- `curves`: Its letters' outlines, closed curves.
- `flip` (can be set): Along a line from its end, or round an arc counter-clockwise and inside it.
- `font` (can be set): The font family. One that is not installed gives the nearest that is; reading it back says which.
- `height` (can be set): How tall its capital letters stand, mm.
- `italic` (can be set)
- `name`
- `words` (can be set): What it says; lines are split at "\n".
- `delete()`

### WeakPad

A pad with fewer spokes left than its copper area asks for, as it was when asked for.

- `at`: Its middle: (x, y) in mm.
- `number`
- `reference`: Of its component; "" for a via.
- `spokes`: Those that are left.

### WiringFinding

Something the check of a wiring project has found, as it was then.

- `help`: What to do about it.
- `ignored`: Why it may stay. Empty: it counts.
- `kind`: supply-to-ground, supplies-meet, pins-clash, plug-turned, names-crossed, same-direction, pin-open, pin-in-use, wire-open, pin-full, alike, wire-size, bundle-size, bend-tight, no-component, no-harness, harness-old, board-old or file-missing.
- `pins`: The pins it is about, such as "A1.J1.3".
- `text`
- `weight`: "error" or "warning".
- `wires`: The numbers of the wires it is about.
- `count_again()`: Undoes ignore().
- `ignore(reason)`: Takes it out of the count, in this project and its file.
