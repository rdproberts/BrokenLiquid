"""A mitred frame and four legs cut from square tube."""
import math

import brokenliquid as bl

p = bl.new_part()
rails = p.sketch(p.plane("Front", 700))
corners = [(0, 0), (800, 0), (800, 500), (0, 500)]
for i in range(4):
    rails.line(corners[i-1], corners[i])
legs = []
for y in (0, 500):
    side = p.sketch(p.plane("Top", y))
    for x in (0, 800):
        side.line((x, 0), (x, -690))
    legs.append(side)
p.structural_member(rails, "SHS 20x20x2")
p.structural_member(legs, "SHS 20x20x2")
bars = p.bodies
for i in range(4):
    p.gusset(bars[i], bars[(i+1) % 4], 30, 3)
    p.end_cap(bars[i+4], 3, start=True)


def check_stock():
    rows = sorted((round(r["length"]), round(r["angle1"]), round(r["angle2"]), r["count"])
                  for r in p.cut_list())
    assert rows == [(520, 45, 45, 2), (690, 0, 0, 4), (820, 45, 45, 2)]


check_stock()
before = p.volume
# Rolled corners: 4 mm outside and 2 mm inside.
section = 20**2 - 16**2 - (4 - math.pi) * (4**2 - 2**2)
cap = 20**2 - (4 - math.pi) * 4**2
stock = section * (2*(800 + 500) + 4*690)
assert abs(before - stock - 4*(30**2/2*3 + cap*3)) < 0.001, (before, stock)
p.set_value("EndCap1.Thickness", 4)
assert abs(p.volume - before - cap) < 0.001
check_stock()
p.save(FOLDER + "frame.blpart")
drawing = bl.new_drawing()
drawing.bom(drawing.view(p, scale=0.1))
print("8 lengths, 4 gussets, 4 feet")
