"""A hollow case with a mating cover, ribbed bosses and two catches."""
import brokenliquid as bl

p = bl.new_part()
box = p.box(120, 80, 20)
p.shell(box.end_cap, 3)
shell = 120 * 80 * 20 - 114 * 74 * 17
assert abs(p.volume - shell) < 1e-5
rim = p.face_at((59, 0, 20))
p.box(120, 80, 4, on=rim, merge=False)
cover = p.bodies[1]
outside = [e for e in rim.edges() if abs(e.middle[0]) > 59 or abs(e.middle[1]) > 39]
p.lip_groove(rim, outside, 1.5, 2, outside=True, mate=cover)
floor = p.face_at((0, 0, 3))
p.mounting_boss(floor, [(-40, -20), (-40, 20), (40, -20), (40, 20)], height=9, ribs=4)
for y in (-30, 30):
    p.snap_hook(floor, (0, y), direction=90 if y > 0 else -90, width=5)
before = p.volume
p.set_value("SnapHook1.Length", 14)
# A longer tapered beam adds its mean section times the extra length.
assert abs(p.volume - before - 5 * (2 + 1) / 2 * 2) < 0.01, p.volume - before
assert len(p.bodies) == 2 and all(f.state == "ok" for f in p.features)
print("Shell", shell, "mm3, 4 bosses, 16 ribs, 2 hooks")
