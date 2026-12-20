"""The vice at its assembled positions. Move the screw group and draw the trails."""
import brokenliquid as bl

a = bl.new_assembly()

def place(part, name, *points):
    part.save(FOLDER + name + ".blpart")
    for point in points:
        a.insert(part, at=point)

base = bl.new_part()
base.box(160, 60, 15, on="Top", at=(80, 0))
base.box(25, 45, 60, on=base.plane("Front", -30), at=(12.5, 32.5))
base.cylinder(12, 25, on="Right", at=(0, 35), cut=True)
place(base, "base", (0, 0, 0))

jaw = bl.new_part()
jaw.box(30, 40, 60, at=(15, 20))
jaw.cylinder(12, 30, on="Right", at=(-30, 20), cut=True)
place(jaw, "jaw", (62, 15, -30))

screw = bl.new_part()
screw.cylinder(12, 120, on="Right")
screw.cylinder(20, 10, on="Right", reverse=True)
screw.cylinder(6, 20, on=screw.plane("Front", -10), at=(-5, 0), cut=True)
place(screw, "screw", (0, 35, 0))
handle = bl.new_part()
handle.cylinder(6, 100)
place(handle, "handle", (-5, 35, -50))
knob = bl.new_part()
knob.cylinder(10, 8)
place(knob, "knob", (-5, 35, 50), (-5, 35, -58))

plate = bl.new_part()
s = plate.sketch("Right")
s.rectangle((-30, 0), (30, 30))
for x in (-18, 18):
    s.circle((x, 15), 3)
s.circle((0, 10), 6.5)
plate.extrude(s, 4)
place(plate, "jaw-plate", (25, 25, 0), (58, 25, 0))
cap = bl.new_part()
cap.cylinder(6, 4, on="Right", reverse=True)
cap.cylinder(10, 3, on="Right")
place(cap, "cap", (29, 40, -18), (29, 40, 18))

c = a.components
assert sorted(row["quantity"] for row in a.bom()) == [1, 1, 1, 1, 2, 2, 2]
view = a.exploded_view(name="Taken apart")
view.add_step(c[2:6], "Right", 120, reverse=True)
view.add_step([c[1], c[7]], "Right", 80)
view.add_step([c[6], c[8], c[9]], "Top", 70)
for distance in (40, 60):
    if distance == 60:
        view.remove_step(-1)
    view.add_step(c[8:], "Right", distance)
    assert len(a.explode_lines) == 11 and c[8].exploded == (distance, 70, 0)
    a.save(FOLDER + "vice.blasm")
    d = bl.new_drawing()
    v = d.view(a, exploded="Taken apart", scale=0.3)
    d.bom(v)
    assert v.explode_lines == 11
print("10 components, 7 BOM rows, 11 explode lines")
