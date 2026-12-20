"""Size the fasteners from the bores and seat them on opposite washers."""
import brokenliquid as bl

plate = bl.new_part()
plate.box(60, 40, 5)
plate.cylinder(6.6, 5, cut=True)
plate.save(FOLDER + "plate.blpart")
a = bl.new_assembly()
bottom = a.insert(plate)
top = a.insert(plate, at=(0, 0, 5), fixed=True)
a.save(FOLDER + "bolted.blasm")

def seat(kind, part, z, length=None):
    hole = part.faces(type="cylinder", radius=3.3 if part in (top, bottom) else 3.2)[0]
    return a.insert_standard(kind, length=length, hole=hole, near=(0, 0, z))

above = seat("washer", top, 50)
below = seat("washer", bottom, -50)
bolt = seat("socket head", above, 50, 20)
nut = seat("nut", below, -50)
assert "M6x20" in bolt.name
for gap in (0, 1):
    top.position = (0, 0, 5 + gap)
    assert len(a.mates) == 8 and all(m.state == "ok" for m in a.mates)
    for c, z in ((above, 10 + gap), (below, 0), (bolt, 17.6 + gap), (nut, -1.6)):
        assert "M6" in c.name
        assert all(abs(x-y) < 1e-6 for x, y in zip(c.position, (0, 0, z))), c.position
print("M6 joint, 6 components, 8 mates")
