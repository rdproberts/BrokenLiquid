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

`feature.end_cap` and `feature.start_cap` are the two ends of an extrude. Of a component, filters and
points are in the part's own directions, however the mates turned it.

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
hole = base.faces(type="cylinder", radius=3.3)[0]
screw = assembly.insert_standard("socket head", hole=hole)            # M6, sized and mated in
assembly.insert_standard("ISO 4032", hole=hole, near=(0, 0, -100))     # its nut, on the far side
assembly.insert_standard("ISO 15", "608")                              # a bearing, not yet placed
apart = assembly.exploded_view([(pin, base.faces(normal="+Z")[0], 60)])  # the pin lifted out
apart.add_step(screw, "Right", 40)                                     # then the screw to the side
assembly.collapse()                                                    # apart.explode() shows it again
```

An assembly uses files: save a part before inserting it. A pattern's copies are components too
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
of one value. Gears follow a component that is turned or dragged (`component.rotate(...)`,
`component.drag(grab, to)`): a change of position made directly sets them where they stand.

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

`--text` writes a `.blpart` as plain text: one JSON document that version control can compare line by
line. It opens like any part, and saving keeps the form it has; in the window **Save As** offers both,
and in Python `doc.save(path, text=True)` (or `False` to pack it again).

The exit code is 0 when it worked, 1 when it did not, 2 for a command line it does not understand, and
for `info` 3 when something in the file does not build. `BrokenLiquid.exe --headless script.py` runs a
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
- `appearance_presets() -> dict`: Built-in and user appearances by name.
- `auto_drawing(source, standard='ISO', sheet=None) -> Drawing`: A finished drawing of a saved part or assembly.
- `commands() -> list`: The ids run_command() takes.
- `documents() -> list`: Every open document.
- `has_window() -> bool`: False in a headless run.
- `materials() -> dict`: The material library: {name: density in g/cm³}.
- `new_assembly(units=None)`: A new assembly.
- `new_drawing(standard='ISO', sheet=None) -> Drawing`: A new drawing with an empty sheet. `standard`: "ISO" or "ANSI"; `sheet`: "A3", "ANSI B" ...
- `new_part(units=None)`: A new part. `units`: "mm", "cm", "m" or "in" (what it shows; scripts always use mm).
- `open(path)`: Opens a .blpart, .blasm, .bldraw, STEP, IGES, BREP, STL, OBJ or 3MF file; a DXF file as a part with the drawing in Sketch1 on the Front plane.
- `run_command(id)`: Runs a command of the window, such as "view.fit"; commands() lists them.
- `save_appearance(name, value)`: Save a named appearance in the local preset library.
- `selection() -> list`: The faces and edges picked in the active document.
- `slicers() -> list[str]`: Names of registered 3MF handlers. An empty name selects the system default.
- `standard_parts() -> list`: The standard parts Assembly.insert_standard() makes: a list of {"standard", "name", "sizes", "has_length"}.
- `status(text)`: Shows a text in the status bar.

### Document

An open part, assembly or drawing.

- `modified`
- `open`
- `path`: Its file; None before the first save.
- `scene` (can be set): Part or assembly settings. Assign any of environment (engineering, studio, outdoor, dark), ground, lights (list of dicts with type, color, position, direction, intensity and angle), cameras (name, eye, target, up, perspective, fov and scale) and camera (active name). Angles in degrees, positions in mm.
- `title`
- `units`: The length unit it shows: "mm", "cm", "m" or "in".
- `close()`: Closes it. What was not saved is lost.
- `rebuild()`: Builds everything again from scratch.
- `redo()`
- `render(path, width=1920, height=1080, samples=64, transparent=False)`: Trace the current part or assembly view to PNG. Requires an open 3D window with ray tracing.
- `save(path=None, *, text=None)`: Saves it, to `path` from now on if that is given. A part with text=True is written as plain text for version control (the same .blpart name); text=False goes back to the packed form.
- `undo()`

### Part (also everything of Document)

A part document.

- `active_configuration` (can be set): Read or switch the current configuration by name.
- `bodies`
- `bounds`: ((xmin, ymin, zmin), (xmax, ymax, zmax)) of every body.
- `color` (can be set)
- `configurations`: A copy of the table, keyed by configuration name, with cell values as text.
- `equations` (can be set): Variables and equations: {"Width": "40mm", "Sketch1.D1": "Width / 2"}. Set a whole new one to change them.
- `errors`: What did not build, and the equations and the configuration that do not work out, as texts.
- `external_references`: Links to other components, each with id, feature, component, geometry, state and frozen.
- `features`: The history, in order.
- `material` (can be set): A name from materials(), or (name, density in g/cm³).
- `properties` (can be set): The part's properties as a dictionary. Set a whole new one to change them.
- `sketches`
- `values`: Every value that can be set: {"Extrude1.Depth": 20.0, "Sketch1.D1": 40.0 ...}
- `volume`: Of every body, mm³.
- `add_configuration(name, overrides: dict={})`: Add a row. Keys are dimensions (numeric lengths in mm), variables, suppress:Feature, material or property:Name. For example, add_configuration('Short', {'Box1.Width': 20, 'suppress:Hole1': True}).
- `add_sheet_rule(material, thickness, radius, k_factor, *, relief='rectangle', relief_width=None, relief_depth=None)`: Save a local material rule with rectangle, round or tear relief for future parts.
- `align_point_cloud(pairs: collections.abc.Iterable=(), iterations=30)`: Fit at least three (scan XYZ, part XYZ) pairs in mm and refine against visible faces. Omit pairs to refine the current pose. Use zero iterations for the picked fit alone.
- `appearance(target=None)`: The appearance assigned here, or None if inherited.
- `axis(ref, plane2=None, name="") -> Feature`: An axis from an edge or face, or where two planes cross.
- `base_flange(sketch: Sketch, thickness=1.0, radius=1.0, *, k_factor=0.42, material="", depth=20.0, side='outside', relief='rectangle', relief_width=None, relief_depth=None, name="") -> Feature`: Create the sheet from a closed outline or extrude an open profile by depth. Side is outside, inside or centre. A material and thickness select a preset instead of the individual rules.
- `bend_table() -> list`: Rows of the flat pattern's bend table in degrees and mm, with model-space bend lines.
- `boundary_surface(curves: list, *, tangent=None, name="") -> Feature`: Span two rails or a loop of two to four curves from sketches or edges. Pass adjacent faces for tangency.
- `box(width, depth, height, *, on='Front', at=None, angle=0.0, reverse=False, cut=False, merge=True, name="") -> Feature`: A box centred on its base. Give the centre as (x, y) on a plane or flat face. Turn by angle in degrees.
- `break_reference(id)`: Keep the geometry and remove its link to the assembly.
- `chamfer(edges, distance, distance2=None, angle=None, *, flip=False, name="") -> Feature`
- `circular_pattern(what, axis, count, angle=360.0, *, name="") -> Feature`: Copies round an axis. A fillet or chamfer among the features is put on the same edges of each copy.
- `combine(target: Body, tools, op='add', *, keep_tools=False, name="") -> Feature`
- `compare_point_cloud() -> dict`: Unsigned distances to visible faces in scan order and their max, mean and rms in mm.
- `cone(bottom_diameter, height, top_diameter=0.0, *, on='Front', at=None, angle=0.0, reverse=False, cut=False, merge=True, name="") -> Feature`: A cone from the base centre. Leave top_diameter at zero for a point.
- `convert_sheet(fixed, rips=None, *, thickness=1.0, radius=1.0, k_factor=0.42, gap=0.5, name="") -> Feature`: Convert a uniform thin solid. Pick a flat base and the square wall corners to rip.
- `curvature(face: Face, u, v) -> dict`: Principal, mean and Gaussian curvature at surface parameters u and v. Convex is positive.
- `curvature_comb(edge: Edge, samples=32) -> list`: Pairs of points (mm) and curvature vectors (1/mm) at equal distances along an edge.
- `curvature_map(shape, kind='mean') -> dict`: Sample mean, gaussian, minimum or maximum curvature on a face or body. Returns min, max, mean and rms.
- `cut(sketch: Sketch, depth=None, *, reverse=False, mid_plane=False, up_to=None, thin=None, thin_side='both', cap_ends=False, name="") -> Feature`: Cuts through everything unless given a depth or limit. Use thin, thin_side and cap_ends as in extrude.
- `cut_list() -> list`: Group structural members by section, stock length in mm and end angles from square in degrees.
- `cylinder(diameter, height, *, on='Front', at=None, angle=0.0, reverse=False, cut=False, merge=True, name="") -> Feature`: A cylinder from the base centre along the plane normal. Use reverse=True to go into a face.
- `delete_configuration(name)`: Remove a row. Deleting the active row activates the first remaining row.
- `delete_faces(faces, *, heal=True, name="") -> Feature`: Remove a detail and heal its neighbours. Use heal=False to leave an open surface body.
- `delete_section(name)`: Remove a saved section as one undo step.
- `deviation(source: Body, target: Body) -> dict`: Sample the distance from source to the surface of target in mm. Returns min, max, area-weighted mean and rms.
- `dogbones(faces, tool_diameter, *, name="") -> Feature`: Relieve the inside corners a round milling tool leaves rounded: every inside corner of the face's body that runs square to the face (the side the tool comes from) gets a hole of the tool's diameter through it, so square-cornered parts fit.
- `dome(faces, height, *, continuous=False, name="") -> Feature`: Raise an elliptical cap on one flat face or a list of faces. A negative height makes a dent. Use continuous=True for a smooth join to upright flat or cylindrical sides.
- `draft(faces, neutral: Face, angle, *, reverse=False, name="") -> Feature`: Tilts faces about where they meet the neutral face.
- `draft_analysis(body: Body, pull='Z', angle=3.0) -> dict`: Group face names by draft in degrees along an axis, direction, plane normal or flat face normal.
- `edge_at(point) -> Edge`: The edge nearest to a point.
- `edge_flange(edges, length, angle=90.0, *, position='bend_outside', radius=0.0, reverse=False, start=0.0, end=0.0, gap=0.5, name="") -> Feature`: Bend one or more edges and add a straight length. Use inside, outside or bend_outside. Zero radius follows the base rules. Start and end offsets leave reliefs.
- `edges(**filters) -> list[Edge]`: Edges of every body. Filters: type="line", parallel_to="Z", radius=, diameter=.
- `emboss(sketch: Sketch, face: Face, height=1.0, *, name="") -> Feature`: Raise a sketch's closed shapes and text from a face: a flat face parallel to the sketch, or a cylinder whose axis lies along the sketch plane, round which they wrap on the side the sketch's normal points to.
- `end_cap(member: Body, thickness, *, start=False, inset=0.0, chamfer=0.0, name="") -> Feature`: Cap a tube end with a separate plate. Inset is measured from the outside edges.
- `engrave(sketch: Sketch, face: Face, depth=0.5, *, name="") -> Feature`: Cut a sketch's closed shapes and text into a face, flat or cylindrical, as for emboss.
- `export(path, quality='normal')`: Writes the visible bodies as .step, .iges, .brep, .stl, .obj, .glb or .3mf. `quality` of the mesh: "coarse", "normal", "fine".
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
- `flat_pattern(fixed=None, *, grain=0.0, name="") -> Feature`: Develop a blank without changing the folded body. Hold a planar face or the largest flat face. Grain is in degrees from the blank's X direction.
- `fold(*, name="") -> Feature`: Restore the open bends, carrying cuts back around them.
- `freeze_all_references(freeze=True)`: Freeze all links or pass False to resume updates.
- `freeze_reference(id, freeze=True)`: Hold one link at its last geometry. Pass False to update again.
- `gusset(first: Body, second: Body, size, thickness, *, position=0.0, clip=0.0, name="") -> Feature`: Add a triangular gusset between two members. Clip both tips for a polygon.
- `helix(sketch: Sketch, pitch=None, turns=None, height=None, *, taper=0.0, start_angle=0.0, clockwise=False, reverse=False, name="") -> Feature`: A helix starting on the one circle of the sketch and rising along its normal (below it with reverse=True). Give two of pitch, turns and height. taper in degrees widens it as it rises; start_angle turns its start round from the sketch's x axis; clockwise=True makes it left-handed. A path for sweeps and pipes.
- `hem(edges, length=6.0, *, kind='open', angle=270.0, radius=0.0, reverse=False, gap=0.5, name="") -> Feature`: Turn back free edges. Use open, closed, teardrop with a tip gap or rolled with an angle.
- `hole(face=None, positions=None, *, sketch=None, kind='simple', size=None, diameter=None, depth=None, inch=False, name="") -> Feature`: Holes at positions (x, y) on a face, or at the points of a sketch. `kind`: "simple", "counterbore", "countersink" or "tapped"; `size`: "M6", "1/4" ...; through everything without a depth.
- `import_board(outline, drills=None) -> Sketch`: Import the selected Gerber outline layer and optional Excellon drills as a front-plane sketch.
- `import_configurations(path)`: Replace the table from a UTF-8 CSV file. The first column is Configuration.
- `insert(path)`: Adds the bodies of a STEP, IGES, BREP, STL, OBJ or 3MF file.
- `insert_point_cloud(path) -> int`: Replace the reference scan with XYZ, PLY or ASCII PCD points in mm. Return the point count. XYZ accepts a header such as x y z nx ny nz r g b with byte colours.
- `intersection_curve(faces, other, *, name="") -> Feature`: Where faces meet a plane ("Front", "Top", "Right" or a plane feature) or other faces: the curves along it.
- `jog(line: Sketch, height, angle=90.0, *, fixed_other=False, reverse=False, radius=0.0, name="") -> Feature`: Offset the sheet by height with two opposite bends along a sketch line.
- `joint(first: Body, second: Body, *, fingers=5, clearance=0.0, flip=False, name="") -> Feature`: Join two plates that run into each other: where they overlap is cut into fingers that go to one plate and the other in turn. A finger joint at a corner; tabs and slots where one plate's edge runs into the other. The end fingers stay on the first plate (the second with flip=True). Each slot is `clearance` longer than its finger.
- `knit_surface(bodies: list, *, tolerance=0.001, solid=False, name="") -> Feature`: Join sheets that meet within the gap tolerance. Use solid=True to require a closed solid.
- `linear_pattern(what, direction, spacing, count, *, direction2=None, spacing2=None, count2=2, reverse=False, reverse2=False, name="") -> Feature`: Copies features or bodies (None: every body) in rows. A fillet or chamfer among the features is put on the same edges of each copy.
- `lip_groove(face: Face, edges, width, height, *, mate=None, clearance=0.2, outside=False, groove_only=False, name="") -> Feature`: Raise a lip along joined edges and optionally cut the mating body. The outside lip is flush, the inside lip inset by one width. Use groove_only on a single body to cut into the face.
- `loft(profiles: list[Sketch], *, cut=False, ruled=False, merge=True, name="") -> Feature`
- `lofted_surface(profiles: list, *, ruled=False, name="") -> Feature`: Loft a sheet through sketches or model edges in order. Use ruled=True for straight spans.
- `mass_properties() -> dict`: {"volume": mm³, "area": mm², "mass": g (None without a material), "center": (x, y, z)} of the visible bodies, as in assemblies and parts lists.
- `minimum_distance(first, second) -> dict`: Minimum distance and closest points first and second on bodies, faces or edges, in mm.
- `mirror(plane, features=None, *, bodies=None, merge=True, name="") -> Feature`: Mirrors features, or bodies (every body without either).
- `mitre_flange(profile: Sketch, edges, *, gap=0.5, radius=0.0, reverse=False, name="") -> Feature`: Carry straight sketch legs along adjoining edges, mitring the corners. Sketch X points out from the edge, Y towards the selected skin.
- `mounting_boss(face: Face, positions=None, *, sketch=None, size='M3', pin=False, diameter=8.0, height=8.0, draft=1.0, fillet=0.5, pin_height=3.0, ribs=0, rib_thickness=1.0, rib_height=4.0, rib_length=5.0, to_walls=False, direction=0.0, name="") -> Feature`: Add drafted bosses at face positions or sketch points. Size selects a clearance hole or nominal pin. Ribs run radially from direction in degrees, by rib_length or to the first wall.
- `move(bodies, by=(0, 0, 0), *, axis='Z', angle=0.0, copy=False, name="") -> Feature`: Turns bodies about an axis, then moves them; copy=True leaves the originals.
- `move_faces(faces, by: list=(0, 0, 0), *, axis='Z', angle=0.0, name="") -> Feature`: Turn faces about the given axis in degrees, then translate by (dx, dy, dz).
- `offset_faces(faces, distance, *, name="") -> Feature`: Offset faces along their outward normals. A positive offset shrinks a bore.
- `offset_surface(faces, distance=0.0, *, reverse=False, name="") -> Feature`: Copy one or more faces at a signed distance along their normals. Zero makes an independent copy.
- `patch_surface(edges, *, tangent=None, points: list=(), guides: list=(), name="") -> Feature`: Fill a loop of edges. Supply tangent faces, points (XYZ triples in mm or reference points) and guide sketches.
- `pattern(what, *, path=None, fill=None, count=None, spacing=None, turn=False, reverse=False, layout='square', angle=0.0, margin=0.0, skip: list[int]=[], merge=True, name="") -> Feature`: Copy features or bodies along a path sketch or connected model edges. The original is at station zero. Give count (default 3) and optionally spacing, otherwise use the whole path. Use turn=True to follow its tangent. Or fill a flat face or closed sketch with features on a 'square' or 'staggered' grid or 'rings' centred on the seed. Set spacing (default 10 mm), angle, boundary margin and optionally a count limit. Count includes the original, skip lists copy numbers starting at 1. Use merge=False for separate body copies.
- `pipe(path, outer_diameter, wall=0.0, *, on=None, at=None, angle=0.0, cut=False, merge=True, name="") -> Feature`: A pipe along a sketch, a curve (such as a helix), an edge or a chain of edges. Zero wall makes a rod. Give on or at to relocate its start.
- `planar_surface(boundary, *, name="") -> Feature`: Make a planar surface from a closed sketch or a loop of model edges.
- `plane(base, distance=0.0, *, axis=None, angle=45.0, flip=False, name="") -> Feature`: A plane at a distance from another, or turned from it about an axis.
- `profiles() -> list[str]`: Names of the built-in metric and inch structural sections.
- `project_curve(sketch: Sketch, faces, *, name="") -> Feature`: The sketch's curves projected along its normal (both ways) onto a face or faces: curves lying on them.
- `push_pull(face, distance, *, name="") -> Feature`: Move a planar face along its normal. Positive extends the solid, negative shortens it.
- `replace_face(faces, target, *, name="") -> Feature`: Extend or trim the neighbouring faces to another face, plane or single-face surface body.
- `revolve(sketch: Sketch, axis=None, angle=360.0, *, cut=False, mid_plane=False, reverse=False, merge=True, thin=None, thin_side='both', cap_ends=False, name="") -> Feature`: Turns a sketch about a line, axis or edge. Defaults to the first construction line. Use thin and thin_side as in extrude. cap_ends closes both ends of a partial turn of a closed loop.
- `revolved_surface(sketch: Sketch, axis=None, angle=360.0, *, reverse=False, name="") -> Feature`: Revolve a sketch about a line or axis, by default the sketch centreline. The angle is in degrees.
- `rib(sketch: Sketch, thickness, *, side='both', normal=False, reverse=False, draft=0.0, name="") -> Feature`: Grow an open chain of lines or arcs to the body. Growth is to the right of the chord from start to end, or along the sketch normal with normal=True. Reverse flips growth. Use side='first', 'second' or 'both' (centred). Draft widens both sides towards the body in degrees.
- `ruled_surface(edges, length, *, direction=None, face=None, tangent=False, reverse=False, name="") -> Feature`: Extend edges along a direction (default Z) or normal to a face. Use tangent=True along the face.
- `save_profile(sketch: Sketch, file)`: Save a closed section sketch as a .blprofile file. Its origin locates the section.
- `save_section(name, on='Front', offset=0.0, *, flip=False, cap=True)`: Save or update a named section at a plane or flat face with a signed offset in mm.
- `scale(bodies, factor, *, about='origin', name="") -> Feature`: Scale one or more bodies by a positive factor or (fx, fy, fz). Use about='origin', 'centre' for each body's centre of mass, a reference point or (x, y, z). Drive Factor or FactorX, FactorY and FactorZ with equations or set_value.
- `section_views() -> dict`: Saved section settings keyed by name.
- `send_to_slicer(handler="")`: Open the visible bodies as a temporary 3MF in a registered handler or the system default.
- `set_appearance(value, target=None)`: Apply a preset name or a dict of color (#rrggbb), metalness, roughness, transparency, refraction and emission to the part, a body or a face. None clears the override.
- `set_configuration(name, overrides: dict)`: Replace the overrides of a row. Omitted cells inherit the part values.
- `set_value(name, value)`: Changes one of `values`: set_value("Extrude1.Depth", 25).
- `share(path)`: Save visible bodies and appearances in a local .blview file for the browser.
- `sheet_bends() -> list`: Current bend face names, axes, angles in degrees, dimensions in mm and K-factors.
- `sheet_corner(edges, kind='open', gap=0.5, *, name="") -> Feature`: Trim or extend two free wall ends for an open, butt_first, butt_second or overlap corner.
- `sheet_rules() -> list`: Built-in and user rules by material and thickness.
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
- `structural_member(paths, profile, *, corner='mitre', gap=0.0, angle=0.0, at: list=(0, 0), name="") -> Feature`: Make one member per line or arc of one or more sketches. Use a profile name or file. Straight corners take mitre, first or second through, or separate. Locate at a section point and turn in degrees.
- `sweep(profile: Sketch, path, *, cut=False, keep_normal=False, merge=True, name="") -> Feature`: Sweeps the closed contours of the profile sketch along a path: a sketch, or a curve such as a helix.
- `swept_surface(profile: Sketch, path, *, keep_normal=False, name="") -> Feature`: Sweep a profile sketch along a sketch, a curve or joined model edges. keep_normal fixes its orientation.
- `tab(sketch: Sketch, *, reverse=False, name="") -> Feature`: Join a closed outline to the sheet, one thickness along the sketch normal or its reverse.
- `thicken_surface(body: Body, thickness, *, reverse=False, both=False, merge=False, cut=False, name="") -> Feature`: Turn a sheet into a solid. Reverse the side or split the total thickness equally on both sides. By default make a new body. Use merge or cut to change the solids it touches.
- `thread(face: Face, size=None, *, diameter=None, pitch=None, length=None, offset=0.0, clearance=0.0, left_hand=False, flip=False, name="") -> Feature`: A modelled thread on a shaft or in a hole: its cylindrical face. size is a standard one ("M6x1", "M10x1.25", "1/4-20 UNC", "3/8-24 UNF", "G1/4"); without it, the metric size that suits the face, or a custom diameter and pitch. It starts at one end of the face (the other with flip=True), offset from it, and runs its whole length or length: out of an end with nothing beyond it, and up to a shoulder, the floor of a hole or its own end elsewhere. clearance adds play for 3D printing.
- `torus(ring_diameter, tube_diameter, *, on='Front', at=None, angle=0.0, cut=False, merge=True, name="") -> Feature`: A torus centred on the plane. Measure ring_diameter through the centres of the tube.
- `trim_extend(member: Body, to, *, start=False, gap=0.0, name="") -> Feature`: Trim or extend the end of a straight member to another member or flat face, leaving a weld gap.
- `trim_surface(body: Body, cutter, pieces: list[int]=[1], *, remove=False, name="") -> Feature`: Trim a sheet with a plane, sketch or body. Keep numbered pieces (from 1) or remove them. Plane cuts count from the negative side, sketch cuts along sketch X then Y, body cuts along Z then X and Y.
- `unfold(bends: list[int]=[], *, fixed=None, name="") -> Feature`: Open numbered bends to work on the sheet. The default opens all bends.
- `untrim_surface(face: Face, *, holes_only=False, name="") -> Feature`: Restore the face bounds or just fill inner holes. A face of a solid makes a new sheet.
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
- `dimension(a: Entity, b=None, value=None, direction="") -> Dimension`: dimension(line, 40), dimension(circle, 10) (its diameter), dimension(a, b, 25): a distance, or the angle between two lines. Without a value it takes what is there.
- `ellipse(center, major, minor, start=None, end=None, construction=False) -> Entity`: An ellipse round center. major is where one half axis ends, (x, y) or a point; minor is the length of the other, at right angles to it. With start and end, only the part counter-clockwise from start to end, each put where the ray from the centre through it meets the ellipse. Points that are sketch points are joined to them.
- `equal(*args)`
- `export(path, *, construction=False)`: Saves the sketch's curves as a DXF or SVG file (by the suffix), in millimetres; construction geometry too with construction=True.
- `fillet(corner: Entity, radius) -> Entity`: Rounds the corner at a line's end point.
- `fix(*args)`: Holds points or curves where they are.
- `horizontal(*args)`: Lines, or two points.
- `import_dxf(path) -> list[Entity]`: Adds the lines, arcs, circles, ellipses and splines of a DXF file, in millimetres, at the sketch's origin. Ends that meet are joined. Returns the new entities.
- `import_svg(path) -> list[Entity]`: Adds the paths, lines, rectangles, circles, ellipses and polygons of an SVG drawing at its true size (pixels at 96 to the inch), y up, its origin at the sketch's. Arcs stay arcs, Bezier curves become splines, and ends that meet are joined. Text and pictures are left out. Returns the new entities.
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

- `end_cap`: The face at the far end of an extrude.
- `message`: What is wrong, if something is.
- `name` (can be set)
- `start_cap`: The face an extrude starts with.
- `state`: "ok", "warning", "error", "suppressed" or "rolled back".
- `suppressed` (can be set)
- `type`
- `delete()`: Deletes it (a feature's sketches stay).
- `edges(**filters) -> list[Edge]`: The edges of the faces it made; filters as for Part.edges().
- `faces(**filters) -> list[Face]`: The faces it made; filters as for Part.faces().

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
- `center`
- `name`: The name that finds it again after a rebuild.
- `normal`: The way a flat face looks (out of the body); None for curved faces.
- `radius`: Of cylinders and spheres, mm; None for others.
- `type`: "plane", "cylinder", "cone", "sphere", "torus", "freeform" ...
- `edges(**filters) -> list[bl::python::PyEdge]`: The edges round it; the same filters as Part.edges().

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

- `components`
- `explode_lines`: The explode lines of the exploded view shown, as (from, to) points.
- `exploded`: The exploded view shown, or None.
- `exploded_views`: Its exploded views.
- `mates`
- `motion_studies`: Motion studies in this assembly, including saved recordings.
- `origin`
- `patterns`: Its component patterns and mirrors. Their copies are in `components` too, after the others.
- `properties` (can be set)
- `bom(parts_only=False) -> list`: The bill of materials: a list of dictionaries (the mass of one in g, None without a material). Each configuration of a part has its own row.
- `circular_pattern(components, axis, count, angle=None, *, reverse=False, name="") -> ComponentPattern`: Copies round an axis (a cylindrical face, a circular edge or a straight edge), `angle` degrees apart; evenly all the way round without one.
- `collapse()`: Shows every component where its mates put it.
- `component(name) -> Component`
- `edit_part(component) -> PartEdit`: Edit a component in place. The returned PartEdit holds the part and its assembly.
- `exploded_view(steps=(), *, name="") -> ExplodedView`: A new exploded view, shown: `steps` are (components, along, distance), each moving a component or a list of them along a straight edge, an axis or a flat face's normal. More can be added with add_step().
- `export(path, quality='normal')`: Writes what is visible as .step, .iges, .brep, .stl, .obj, .glb or .3mf; or as .urdf for robot simulators, with a link for each component, joints from the mates and the meshes in a folder beside it (warnings say what it could not keep).
- `insert(source, at=None, fixed=None) -> Component`: Adds a saved part or assembly (a document or a file name). The first one is fixed.
- `insert_standard(standard, size=None, length=None, *, hole=None, near=None, at=None, fixed=None, thread=False) -> Component`: Adds a standard part ("ISO 4762", "socket head" ...: see brokenliquid.standard_parts()), made as a part file in "Standard Parts" beside the assembly. Given the round face of a hole in a component, it is sized for the hole (unless `size` and `length` say otherwise) and mated into it from the end nearest `near`, or the upper end. thread=True models the thread instead of a plain shank.
- `interferences(*, threaded=False) -> list`: Where components run into each other: (component, component, mm³), the largest first. Two parts of one sub-assembly that do are given as that sub-assembly twice. A screw in a tapped hole or nut of its size shares the volume of the thread with it: such threaded fits are left out unless threaded=True.
- `linear_pattern(components, along, count, spacing, *, reverse=False, name="") -> ComponentPattern`: Copies of a component (or a list of them) in a row along a straight edge or a flat face's normal, `spacing` apart. The copies follow what they copy; they can be mated to, but not moved on their own.
- `mass_properties() -> dict`: {"volume": mm³, "area": mm², "mass": g (None if a part has no material), "center": (x, y, z)}
- `mate(type, first, second, value=None, *, flip=None, aligned=None, name="", limits=None) -> Mate`: Joins two faces, edges or planes: "coincident", "parallel", "perpendicular", "tangent", "concentric", "distance", "angle" or "lock"; or turns and moves them together: "gear" (value: the two pitch diameters), "rack_pinion" (the pinion's pitch diameter), "screw" (the pitch) or "hinge"; or guides one along another: "slot" (a pin and a face of a straight slot) or "cam" (a face of a cam and a follower: a point, ball, roller or round edge). Distance, angle and hinge mates can keep within `limits`, (smallest, largest). The components move the least they can.
- `mirror(components, plane, *, name="") -> ComponentPattern`: A copy of each component on the other side of a plane (a flat face or a plane of the assembly). A part that is the same on both sides of one of its own planes becomes its mirror image; one that is not is turned over instead, and the pattern's message says so.
- `motion_study(name, seconds=5.0, fps=30) -> MotionStudy`: Add a named motion study to this assembly.
- `new_part(path, on) -> PartEdit`: Save and insert a new part with a sketch on a component face or plane. Return a PartEdit.
- `plane(name) -> Reference`: The assembly's "Front", "Top" or "Right" plane, to mate.
- `send_to_slicer(handler="")`: Open the visible components as a temporary 3MF in a registered handler or the system default.
- `share(path)`: Save visible bodies and appearances with component placements in a local .blview file for the browser.

### Component

A part or sub-assembly in an assembly.

- `configuration` (can be set): Part configuration name. An empty string follows the part's active configuration.
- `exploded`: How far the exploded view shown moves it from its position; (0, 0, 0) when it does not.
- `fixed` (can be set)
- `freedom`: How many ways it can still move: 0 is fully placed, 6 is free.
- `hidden` (can be set)
- `matrix`: Where it sits: three rows of four numbers.
- `message`: What is wrong, if something is.
- `name` (can be set)
- `origin`
- `path`
- `pattern`: The pattern that makes it, or None for a component of its own.
- `position` (can be set): Where its part's origin is. Mates put a floating component back where it fits, as near as they allow.
- `suppressed` (can be set)
- `delete()`: Deletes it with its mates and the copies patterns make of it.
- `drag(grab, to)`: Pulls its point `grab` towards `to`, as a mouse would: it goes as near as its mates let it, and what they join to it moves with it.
- `edge_at(point) -> Edge`: The edge nearest to a point, in the part's own coordinates.
- `edges(**filters) -> list[Edge]`: Its edges. Filters as for Part.edges(), in the part's own directions.
- `face_at(point) -> Face`: The face nearest to a point, in the part's own coordinates.
- `faces(**filters) -> list[Face]`: Its faces. Filters as for Part.faces(), in the part's own directions.
- `plane(name) -> Reference`: Its "Front", "Top" or "Right" plane, to mate.
- `rotate(axis, angle, about=None)`: Turns it about a direction through its origin (or the point `about`). A mated component turns as far as its mates let it, and what they join to it (gears, a screw) turns with it.

### Mate

- `flip` (can be set)
- `limits` (can be set): Distance, angle and hinge mates: None, or (smallest, largest) it keeps within, mm or degrees (a hinge's from where it was made, or its limits set).
- `message`
- `name`
- `state`
- `suppressed` (can be set)
- `type`
- `value` (can be set): mm of a distance mate, degrees of an angle mate; the pitch diameters of a gear mate, (first, second), and of a rack_pinion's pinion; a screw's pitch, mm a turn.
- `delete()`

### Reference

A standard plane or the origin, to mate to.


### Drawing (also everything of Document)

A drawing document. Places are mm from the sheet's lower left corner.

- `missing_dimensions`: What the sheet does not say about its part yet.
- `properties` (can be set): The title block's: {"Title": ..., "DrawnBy": ...}. Set a whole new one to change them.
- `scale` (can be set): Of the sheet shown: 0.5 or "1:2".
- `sheet` (can be set): The sheet shown, which everything else works on.
- `sheets`: The names of the sheets.
- `views`: The views on the sheet shown.
- `add_sheet(name="", paper=None)`: Adds an empty sheet and shows it.
- `auto(source, *, sheet=None, front=None, section=True, isometric=True, dimensions=True, notes=True) -> Drawing`: Fills the empty sheet with a finished drawing of a saved part or assembly.
- `balloons(view: View) -> int`: Adds a balloon for each item the view shows that has none. Returns how many.
- `bom(view: View, parts_only=False)`: Add an assembly bill of materials or a structural cut list for a part view.
- `dimension() -> int`: Adds the dimensions, centre marks and notes that are missing. Returns how many.
- `export(path) -> list[str]`: Writes every sheet: one .pdf, or a .dxf, .svg or .png for each. Returns the files written.
- `note(text, at: tuple[float, float], height=0.0)`: Writes a text on the sheet; height 0: the standard's.
- `three_views(source)`: Front, top and side view at a scale that fits.
- `view(source, orientation='Front', at=None, *, scale=None, turns=0, hidden_lines=True, exploded=None, flat_pattern=False, bend_table=False) -> View`: Use flat_pattern=True for a sheet with bend notes or bend_table=True to include its table. A view of a saved part or assembly. `scale`: 0.5 or "1:2"; the sheet's without. `exploded`: an assembly's exploded view (its name, or True for the one it shows), drawn with its explode lines.

### View

A view on a sheet.

- `configuration` (can be set): Part configuration name. An empty string follows the part's active configuration.
- `explode_lines`: How many explode lines it draws.
- `exploded`: The name of the exploded view of the assembly it shows, or None.
- `message`: What is wrong, if something is.
- `name`
- `position` (can be set): Where the model's origin is: mm from the sheet's lower left corner.
- `scale`: 0.5 is 1:2.
- `delete()`

### ComponentPattern

Copies of components in a row, round an axis or mirrored.

- `copies`: The components it makes.
- `count` (can be set): How many of each component, with the one copied.
- `kind`: "linear", "circular" or "mirror".
- `message`: Why it makes no copies, or what is not quite as asked; empty when all is well.
- `name` (can be set)
- `reverse` (can be set)
- `seeds`: The components it copies.
- `spacing` (can be set): mm from one copy to the next in a row; degrees round an axis (0: evenly all the way round).
- `suppressed` (can be set)
- `delete()`: Deletes it, its copies and the mates to them.

### ExplodedView

Components moved apart step by step to show how they go together. Only where they are shown changes: placements and mates stay. One exploded view is shown at a time.

- `lines` (can be set): Whether it draws explode lines from where each component was to where it is shown.
- `message`: Which of its steps move nothing while it is shown, and why; empty when all of them do.
- `name` (can be set)
- `shown`: Whether it is the exploded view shown.
- `steps`: Its steps in order, as (components, distance); a reversed step's distance is negative.
- `add_step(components, along, distance, *, reverse=False)`: Moves a component (or a list of them) `distance` along a straight edge, an axis or a flat face's normal, after the steps before it, and shows the exploded view.
- `collapse()`: Puts everything back where its mates put it.
- `delete()`: Deletes it, collapsed.
- `explode()`: Shows it.
- `remove_step(index)`: Takes a step out.

### MotionStudy

A saved motor programme and its recorded assembly placements.

- `contacts`: Zero-based indices of frames stopped by contact.
- `fps` (can be set)
- `motors`: The mates its motors drive.
- `name` (can be set)
- `seconds` (can be set)
- `stopped`: First unreachable frame and reason, or an empty string.
- `times`: Times of the recorded frames in seconds.
- `contact(components: list[Component])`: Check for contact between these solid components. Pass [] to disable.
- `delete()`: Delete the study and its recording.
- `export_csv(path)`: Write time, contact and all recorded placements as CSV.
- `motor(mate: Mate, *, speed=0.0, start=0.0, keys: list[tuple[float, float]]=(), smooth=False, expression="")`: Add or replace a motor. Use start + speed*t, keys=[(second, value), ...] with optional smooth interpolation, or an expression in t (seconds). Values are mm or degrees. Concentric turns are relative to the initial position, hinge turns to the hinge zero.
- `placement(frame, component: Component) -> tuple[tuple, tuple[float, float, float, float]]`: Recorded (position, quaternion xyzw) at a zero-based frame.
- `remove_motor(mate: Mate)`: Remove the motor on this mate.
- `run() -> int`: Record placements and return the frame count, including time zero. Check stopped for an early stop.
- `values(component: Component, quantity, *, point=None, other=None, to=None, axis=2) -> list[float]`: Plot x, y, z, speed (mm/s), angle (degrees about world axis 0, 1 or 2) or distance (mm). Points are local to their component. Without other, to is a world point.

### PartEdit

A part being edited in assembly coordinates.

- `part`: The part document. Save it to keep changes on disk.
- `extrude(sketch: Sketch, up_to: Face, cut=False, reverse=False) -> Feature`: Extrude to a face on another component. Follow the face when it moves.
- `finish() -> Assembly`: Finish editing and refresh the assembly.
- `project(sketch: Sketch, edges: list[Edge], offset=0) -> list[Entity]`: Project component edges into a sketch, optionally offset in mm.
- `sketch(on) -> Sketch`: Create a sketch that follows a component face or plane.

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

### __loader__

Meta path import for built-in modules.

All methods are either class or static methods to avoid the need to
instantiate the class.

- `Create a built-in module`
- `Exec a built-in module`
- ``
- `Return None as built-in modules do not have code objects.`
- `Return None as built-in modules do not have source code.`
- `Return False as built-in modules are never packages.`
- `Load the specified module into sys.modules and return it.`: This method is deprecated. Use loader.exec_module() instead.
