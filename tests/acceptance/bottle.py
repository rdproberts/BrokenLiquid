"""Loft a straight bottle body, close the base and thicken inwards."""
import math
import brokenliquid as bl

p = bl.new_part()
base = p.sketch()
base.circle((0, 0), 15)
top = p.sketch(p.plane("Front", 60))
top.circle((0, 0), 15)
p.lofted_surface([base, top], ruled=True)
p.planar_surface(base)
p.knit_surface(p.bodies)
p.thicken_surface(p.bodies[0], 2, reverse=True)
for wall in (2, 3):
    if wall == 3:
        p.set_value("ThickenSurface1.Thickness", wall)
    expected = math.pi * (15**2 * 60 - (15-wall)**2 * (60-wall))
    assert abs(p.volume - expected) < 0.01
print("Bottle wall", wall, "mm, volume", round(p.volume, 3))
