"""One outline and a rectangular array of 1,024 circles in the same sketch."""
from math import pi
import brokenliquid as bl

p = bl.new_part()
s = p.sketch()
s.rectangle((0, 0), (320, 320))
seed = s.circle((5, 5), 3)
s.linear_pattern(seed, 10, count=32, count2=32, spacing2=10)
p.extrude(s, 2)
area = 320**2 - 1024 * pi * 3**2
assert abs(p.volume - 2 * area) < 0.001
p.set_value("Extrude1.Depth", 3)
assert abs(p.volume - 3 * area) < 0.001
print("1024 holes, thickness 3 mm, volume", round(p.volume, 4))
