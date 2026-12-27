"""The models on the pictures of README.md, and how each picture shows them.

    blcli run scripts/readme_pictures.py <folder>   makes the models there
    scripts/readme_pictures.ps1 -App <folder>       makes them and takes every picture

The window runs this file too, with BL_PICTURE naming the picture and BL_PICTURE_FOLDER the models.
"""

import math
import os
import sys

import brokenliquid as bl

BLUE, STEEL, ALUMINIUM, DARK = "#2f74c0", "#b9c0c8", "#d9dde2", "#4a5058"


def painted(color):
    return {"color": color, "metalness": 0.0, "roughness": 0.35}


def metal(color, roughness=0.3):
    return {"color": color, "metalness": 0.9, "roughness": roughness}


def housing():
    """A pedestal for a 6205 bearing: bore and tapped holes in front, bolted down through its foot."""
    part = bl.new_part()
    outline = part.sketch(name="Outline")
    foot = [(-38, -36), (-64, -36), (-64, -50), (64, -50), (64, -36), (38, -36)]
    sides = outline.polyline([(-38, 0), *foot, (38, 0)])
    outline.arc((0, 0), sides[-1].end, sides[0].start)
    body = part.extrude(outline, 34, mid_plane=True, name="Body")
    front = part.faces(normal="+Z")[0]
    part.cylinder(52, 16, on=front, at=(0, 0), reverse=True, cut=True, name="Bearing seat")
    part.cylinder(38, 34, on=front, at=(0, 0), reverse=True, cut=True, name="Shaft clearance")
    groove = part.sketch(on=part.plane("Front", 13.5), name="Ring groove")  # keeps the bearing in
    groove.circle((0, 0), diameter=55)
    part.extrude(groove, 1.6, mid_plane=True, cut=True, name="Ring groove cut")
    corner = [e for e in part.edges(parallel_to="Z") if abs(abs(e.start[0]) - 38) < 0.1 and abs(e.start[1] + 36) < 0.1]
    part.fillet(corner, 10, name="Foot blends")
    part.fillet([e for e in part.edges(parallel_to="Y") if abs(e.start[0]) > 60], 6, name="Foot corners")
    part.hole(part.face_at((50, -36, 0)), [(-52, 0), (52, 0)], size="M8", name="Mounting holes")
    at = 32 * math.sqrt(0.5)
    front = part.face_at((0, -30, 17))
    part.hole(front, [(at, at), (-at, at), (-at, -at), (at, -at)], kind="tapped", size="M5", depth=12, name="Cover screws")
    part.chamfer([e for e in part.edges(radius=26) if e.center[2] > 16], 0.8, name="Seat chamfer")
    part.material = "Cast iron" if "Cast iron" in bl.materials() else ("Cast iron", 7.2)
    part.set_appearance(painted(BLUE))
    return part


def cover():
    part = bl.new_part()
    disc = part.cylinder(76, 6, name="Disc")
    part.cylinder(28, 6, cut=True, name="Shaft hole")
    at = 32 * math.sqrt(0.5)
    part.hole(disc.end_cap, [(at, at), (-at, at), (-at, -at), (at, -at)], size="M5", name="Screw holes")
    part.chamfer([e for e in part.edges(radius=38) if e.center[2] > 5], 1.5, name="Rim")
    part.material = ("Steel", 7.85)
    part.set_appearance(metal(DARK, 0.45))
    return part


def shaft():
    part = bl.new_part()
    part.cylinder(25, 64, name="Journal")
    end = part.faces(normal="+Z")[0]
    part.cylinder(20, 32, on=end, at=(0, 0), name="Pulley seat")
    ends = [e for e in part.edges(type="circle") if e.center[2] < 0.1 or e.center[2] > 95.9]
    part.chamfer(ends, 1.2, name="Ends")
    part.hole(part.faces(normal="+Z")[-1] if part.faces(normal="+Z")[-1].center[2] > 95 else part.face_at((0, 0, 96)),
              [(0, 0)], kind="tapped", size="M8", depth=20, name="End screw")
    part.material = ("Steel", 7.85)
    part.set_appearance(metal(STEEL, 0.25))
    return part


def pulley():
    """Two V-grooves, a thin web with six windows."""
    part = bl.new_part()
    half = part.sketch(on="Right", name="Half section")  # x of the sketch is -Z
    axis = half.line((0, 0), (-32, 0), construction=True)
    rim, root, inner, web = 36, 28.5, 24.5, 4
    outline = [(0, 10), (0, 15), (-16 + web, 15), (-16 + web, inner), (0, inner), (0, rim)]
    for z in (9.5, 22.5):
        outline += [(-(z - 5), rim), (-(z - 2), root), (-(z + 2), root), (-(z + 5), rim)]
    outline += [(-32, rim), (-32, inner), (-16 - web, inner), (-16 - web, 15), (-32, 15), (-32, 10)]
    half.polyline(outline, closed=True)
    part.revolve(half, axis, name="Wheel")
    window = part.sketch(on=part.plane("Front", 16), name="Window")
    window.circle((19.75, 0), 3.4)
    cut = part.extrude(window, 20, mid_plane=True, cut=True, name="Window cut")
    part.circular_pattern([cut], part.faces(type="cylinder", radius=10)[0], 6, name="Windows")
    part.material = ("Aluminium", 2.7)
    part.set_appearance(metal(ALUMINIUM, 0.3))
    return part


def enclosure():
    """A folded tray: walls all round, ears to screw it down, slots to let the air through."""
    part = bl.new_part()
    floor = part.sketch(on="Top", name="Floor")
    floor.rectangle_center((0, 0), 150, 100)
    part.base_flange(floor, 1.5, 1.5, name="Base")

    def rim(axis, y):  # the straight outer edges at the height y, on the sides that `axis` points to
        edges = [e for e in part.edges(type="line") if abs(e.middle[1] - y) < 0.01 and abs(e.middle[2 - axis]) < 1]
        far = max(abs(e.middle[axis]) for e in edges)
        return [e for e in edges if abs(e.middle[axis]) > far - 0.01]

    top = part.bounds[1][1]
    part.edge_flange(rim(2, top), 34, name="Long walls")
    part.edge_flange(rim(0, top), 34, name="Short walls")
    part.edge_flange(rim(0, part.bounds[1][1]), 16, reverse=True, name="Ears")
    ear = max(part.faces(normal="+Y"), key=lambda f: f.center[0])
    part.hole(ear, [(x * (ear.center[0] + 1.5), y) for x in (-1, 1) for y in (-32, 32)], size="M5", name="Screw holes")
    wall = max(part.faces(normal="+Z"), key=lambda f: f.center[2])
    slot = part.sketch(on=wall, name="Slot")
    slot.slot((-48, 14), (-48, 28), 5)
    cut = part.extrude(slot, 5, cut=True, reverse=True, name="Slot cut")
    part.linear_pattern([cut], part.edges(parallel_to="X")[0], 12, 9, reverse=True, name="Slots")
    part.set_appearance(metal("#c3ccd4", 0.42))
    return part


def unit(folder):
    a = bl.new_assembly()
    body = a.insert(folder + "Housing.blpart")
    axle = a.insert(folder + "Shaft.blpart", at=(0, 0, -20))
    lid = a.insert(folder + "Cover.blpart", at=(0, 0, 17))
    wheel = a.insert(folder + "Pulley.blpart", at=(0, 0, 44))
    a.save(folder + "Pulley unit.blasm")
    seat = body.faces(type="cylinder", radius=26)[0]
    a.mate("concentric", axle.faces(type="cylinder", radius=12.5)[0], seat)
    a.mate("distance", axle.plane("Front"), body.plane("Front"), 20)
    a.mate("coincident", lid.plane("Front"), body.faces(normal="+Z")[0])
    a.mate("concentric", lid.faces(type="cylinder", radius=14)[0], seat)
    a.mate("parallel", lid.plane("Right"), body.plane("Right"))
    a.mate("concentric", wheel.faces(type="cylinder", radius=10)[0], seat)
    a.mate("distance", wheel.plane("Front"), body.plane("Front"), 44)
    a.mate("parallel", wheel.plane("Right"), axle.plane("Right"))
    bearing = a.insert_standard("ISO 15", "6205", at=(0, 0, 2))
    a.mate("concentric", max(bearing.faces(type="cylinder"), key=lambda f: f.radius), seat)
    a.mate("coincident", bearing.faces(normal="-Z")[0], [f for f in body.faces(normal="+Z") if abs(f.center[2] - 1) < 0.1][0])
    for hole in lid.faces(type="cylinder"):
        if 2 < hole.radius < 3.5:
            a.insert_standard("ISO 4762", hole=hole)
    washer = a.insert_standard("ISO 7089", "M8", at=(0, 0, 76))
    a.mate("concentric", washer.faces(type="cylinder")[0], seat)
    a.mate("coincident", washer.faces(normal="-Z")[0], axle.face_at((7, 0, 96)))
    a.insert_standard("ISO 4762", hole=min(washer.faces(type="cylinder"), key=lambda f: f.radius))
    a.save()
    return a


def explode(a):
    named = {c.name.split("<")[0]: c for c in a.components}
    screws = [c for c in a.components if c.name.startswith("ISO 4762 M5")]
    end = [c for c in a.components if c.name.startswith("ISO 4762 M8")]
    pick = lambda start: [c for name, c in named.items() if name.startswith(start)][0]
    view = a.exploded_view([(pick("Shaft"), "Z", 75), (pick("ISO 15"), "Z", 35), (pick("Cover"), "Z", 45), (screws, "Z", 75)])
    view.add_step(pick("Pulley"), "Z", 120)
    view.add_step(pick("ISO 7089"), "Z", 145)
    view.add_step(end, "Z", 160)
    return view


def fasteners(folder):
    """A bolt with its nut half way up the thread, and another set lying beside it."""
    a = bl.new_assembly()
    a.save(folder + "Fasteners.blasm")

    def put(standard, at, length=None, turns=()):
        c = a.insert_standard(standard, "M12", length, at=at, fixed=True, thread=standard != "ISO 7089")
        for axis, angle in turns:
            c.rotate(axis, angle)
        return c

    upright = ((1, 0, 0), 90)  # the shank of a screw points along -Z
    put("ISO 4017", (0, 0, 0), 50, [upright, ((0, 1, 0), 20)])
    put("ISO 7089", (0, 29.3, 0), turns=[upright])
    put("ISO 4032", (0, 40.1, 0), turns=[upright, ((0, 1, 0), 35)])  # where the threads run in each other
    put("ISO 4017", (24, 9, 44), 50, [((1, 0, 0), -3.4), ((0, 1, 0), -72)])
    put("ISO 4032", (-34, 10.8, 22), turns=[upright, ((0, 1, 0), 10)])
    put("ISO 7089", (42, 2.5, -22), turns=[upright])
    for file in {c.path for c in a.components}:
        part = bl.open(file)
        part.set_appearance(metal(STEEL, 0.3))
        part.save()
    a.save()
    return a


def frame():
    """A bench frame of square tube, with gussets under the top."""
    part = bl.new_part()
    top = part.sketch(on=part.plane("Top", 680), name="Top")
    top.rectangle_center((0, 0), 900, 500)
    sides = []
    for z in (-250, 250):
        side = part.sketch(on=part.plane("Front", z), name="Legs")
        for x in (-450, 450):
            side.line((x, 660), (x, 0))
        side.line((-430, 180), (430, 180))
        sides.append(side)
    part.structural_member(top, "SHS 40x40x3", name="Top rails")
    part.structural_member(sides, "SHS 40x40x3", name="Legs and stretchers")
    part.set_appearance({"color": "#e0752d", "metalness": 0.0, "roughness": 0.4})
    return part


def trace(document, file, size, target, eye=(300, 520, 400), samples=1500):
    """A path-traced picture that shows `size` mm from top to bottom round the point `target`."""
    document.scene = {**document.scene, "environment": "studio", "ground": True,
                      "lights": [{"type": "directional", "intensity": 1.0}],
                      "cameras": [{"name": "Picture", "eye": [t + e * size / 150 for t, e in zip(target, eye)],
                                   "target": list(target), "up": [0, 1, 0], "perspective": False, "scale": size}],
                      "camera": "Picture"}
    document.render(file, width=1200, height=848, samples=samples)


def pose(picture, folder):
    """What the window shows on a picture; those of the showcase are traced or written to `folder`."""
    bl.active().close()  # the empty part the window started with
    file = folder + picture + ".png"
    if picture == "assembly":
        bl.open(folder + "Pulley unit.blasm")
        bl.run_command("view.isometric")
        bl.run_command("view.fit")
        bl.status("Ready.")
    elif picture == "pulley-unit":
        trace(bl.open(folder + "Pulley unit.blasm"), file, 158, (8, -10, 26))
    elif picture == "exploded":
        a = bl.open(folder + "Pulley unit.blasm")
        explode(a)
        trace(a, file, 270, (0, -8, 112))
    elif picture == "sheet-metal":
        trace(bl.open(folder + "Enclosure.blpart"), file, 185, (0, 16, 0))
    elif picture == "fasteners":
        trace(bl.open(folder + "Fasteners.blasm"), file, 100, (18, 18, 16))
    elif picture == "frame":
        trace(bl.open(folder + "Frame.blasm"), file, 1300, (0, 330, 0), eye=(280, 480, 420))
    elif picture == "drawing":
        bl.auto_drawing(folder + "Housing.blpart").export(file)


if os.environ.get("BL_PICTURE"):
    pose(os.environ["BL_PICTURE"], os.environ["BL_PICTURE_FOLDER"].replace("\\", "/") + "/")
elif __name__ == "__main__":
    folder = os.path.abspath(sys.argv[1]).replace("\\", "/") + "/"
    os.makedirs(folder, exist_ok=True)
    for make in (housing, cover, shaft, pulley, enclosure, frame):
        part = make()
        bad = [(f.name, f.message) for f in part.features if f.state != "ok"]
        print(make.__name__, round(part.volume), part.bounds, bad)
        part.save(folder + make.__name__.capitalize() + ".blpart")
    a = unit(folder)
    for c in a.components:
        print(c.name, [round(v, 2) for v in c.position], c.freedom, c.message)
    print("overlaps:", a.interferences())
    a = bl.new_assembly()  # which leaves out the planes the frame is drawn on
    a.insert(folder + "Frame.blpart")
    a.save(folder + "Frame.blasm")
    fasteners(folder)
