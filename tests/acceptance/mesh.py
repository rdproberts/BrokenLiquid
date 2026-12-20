"""Recognise the cylinder and planar caps of a locally written mesh."""
from math import pi
import brokenliquid as bl

source = bl.new_part()
source.cylinder(20, 30)
path = FOLDER + "round.stl"
source.export(path, quality="fine")
p = bl.open(path)
assert len(p.faces(type="plane")) == 2
assert p.faces(type="cylinder")
assert abs(p.volume - pi * 100 * 30) < 0.1
p.fillet([p.edge_at((10, 0, 30))], 1)
for r in (1, 2):
    if r == 2:
        p.set_value("Fillet1.Radius", r)
    lost = pi * 100 * 30 - p.volume
    section = (1 - pi/4) * r**2
    assert 2*pi*(10-r)*section < lost < 2*pi*10*section, lost
print("2 planes, diameter 20 mm, fillet", r, "mm")
