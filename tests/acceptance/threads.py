"""M6 thread pair with radial printing allowance. FOLDER is a temporary directory."""
import math
import brokenliquid as bl

bolt = bl.new_part()
rod = bolt.cylinder(6, 8)
bolt.thread(rod.faces(type="cylinder")[0], "M6x1", clearance=0.15)
depth = 5 * math.sqrt(3) / 16
minor = 3 - depth - 0.15
# Revolve the trapezoidal tooth at its centroid, once per millimetre of shaft.
area = depth * (0.75 + 0.125) / 2
centroid = minor + depth * (0.75 + 2 * 0.125) / (3 * (0.75 + 0.125))
section = math.pi * (minor**2 + 2 * area * centroid)
# The last half pitch is uncut at the turned-down major diameter.
runout = (math.pi * 2.85**2 - section) / 2
assert abs(bolt.volume - section * 8 - runout) < 0.01
bolt.set_value("Cylinder1.Height", 9)
assert abs(bolt.volume - section * 9 - runout) < 0.01
bolt.cylinder(10, 4, reverse=True)
assert abs(bolt.volume - section * 9 - runout - math.pi * 100) < 0.01
bolt.save(FOLDER + "shaft.blpart")

nut = bl.new_part()
nut.box(12, 12, 4)
nut.cylinder(5.36, 4, cut=True)
nut.thread(nut.faces(type="cylinder")[0], "M6x1", clearance=0.22)
assert (144 - math.pi * 3.22**2) * 4 < nut.volume < (144 - math.pi * 2.68**2) * 4
# Relieve the final pitch of the through thread to clear its runout.
nut.cylinder(6.6, 1, on=nut.face_at((5, 0, 4)), reverse=True, cut=True)
nut.save(FOLDER + "nut.blpart")
pair = bl.new_assembly()
pair.insert(bolt)
ring = pair.insert(nut, at=(0, 0, 1.5))
assert not pair.interferences(threaded=True)
ring.rotate((0, 0, 1), 180)
ring.position = (0, 0, 2)
assert not pair.interferences(threaded=True)
print("M6x1: 9 mm shaft, 4 mm nut, half turn advances 0.5 mm")
