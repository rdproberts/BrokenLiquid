"""Drive three pitch circles on shafts with a motor on the first bearing."""
import brokenliquid as bl

plate = bl.new_part()
s = plate.sketch()
s.rectangle((-20, -40), (120, 30))
for x in (0, 30, 65):
    s.circle((x, 0), 3)
plate.extrude(s, 6)
plate.save(FOLDER + "plate.blpart")
a = bl.new_assembly()
base = a.insert(plate)
gears = []
for x, radius in ((0, 10), (30, 20), (65, 15)):
    g = bl.new_part()
    g.cylinder(2*radius, 5)
    g.cylinder(6, 8, reverse=True)
    g.save(FOLDER + f"gear{radius}.blpart")
    gear = a.insert(g, at=(x, 0, 10))
    bearing = a.mate("concentric", gear.faces(radius=3)[0], base.face_at((x, 0, 3)))
    if x == 0:
        drive = bearing
    a.mate("coincident", gear.face_at((5, 0, 0)), base.faces(normal="+Z")[0])
    gears.append(gear)
for i, (r1, r2) in enumerate(((10, 20), (20, 15))):
    a.mate("gear", gears[i].faces(radius=r1)[0], gears[i+1].faces(radius=r2)[0])
study = a.motion_study("Drive", seconds=1, fps=6)
for speed in (60, 90):
    study.motor(drive, speed=speed)
    assert study.run() == 7
    for gear, ratio in zip(gears, (1, -1/2, 2/3)):
        angles = study.values(gear, "angle")
        for i, angle in enumerate(angles):
            assert abs(angle - angles[0] - speed*ratio*i/6) < 0.01, angles
print("7 frames, gear turns 90, -45, 60 degrees")
