"""Moving cable estimate for a two-joint arm."""
from pathlib import Path
import tempfile

import brokenliquid as bl

folder = Path(tempfile.mkdtemp())
base = bl.new_part()
base.box(55, 38, 6, at=(-13, 0), reverse=True)
base.cylinder(10, 6)
base.connection_point((-32, -9, 19), "X", straight=3, name="Supply", allowance=3)
base.save(str(folder / "Shoulder.blpart"))
link = bl.new_part()
link.box(80, 14, 6, at=(40, 0))
link.cylinder(20, 6)
link.cylinder(10.2, 6, cut=True)
link.cylinder(18, 6, at=(80, 0))
link.cylinder(8, 12, at=(80, 0))
link.clip_point((46, -4, 19), "X", straight=2, name="Keeper")
link.save(str(folder / "Link.blpart"))
hand = bl.new_part()
hand.box(68, 14, 5, at=(34, 0))
hand.cylinder(18, 5)
hand.cylinder(8.2, 5, cut=True)
hand.connection_point((65, 0, 13), "-X", straight=3, name="Motor", allowance=2)
hand.save(str(folder / "Wrist.blpart"))
loom = bl.new_part()
loom.save(str(folder / "Cable.blpart"))
arm = bl.new_assembly()
fixed = arm.insert(base, fixed=True)
first = arm.insert(link)
last = arm.insert(hand, at=(80, 0, 6))
owner = arm.insert(loom, fixed=True)
shoulder = arm.mate("hinge", fixed.faces(type="cylinder", radius=5)[0],
                    first.faces(type="cylinder", radius=5.1)[0])
arm.mate("coincident", fixed.plane("Front"), first.plane("Front"))
elbow = arm.mate("hinge", first.faces(type="cylinder", radius=4)[0],
                 last.faces(type="cylinder", radius=4.1)[0])
arm.mate("distance", first.plane("Front"), last.plane("Front"), 6)
edit = arm.edit_part(owner)
run = edit.part.route((fixed, "Supply"), (last, "Motor"), "YSLY-OZ 2 x 0.5 mm²",
                      through=[(first, "Keeper")], colour="RD")
run.set_cut(slack=0)
edit.finish()
loom.save()
study = arm.motion_study("Two-joint arm", seconds=3, fps=24)
study.motor(shoulder, start=-25, speed=20)
study.motor(elbow, keys=[(0, 40), (1.5, -48), (3, 30)], smooth=True)
assert study.run() == 73, study.stopped
cable, = study.check_cables()
assert len(cable["samples"]) == 73
assert cable["samples"][cable["least_slack"]]["short"]
assert cable["samples"][cable["tightest"]]["tight"]
assert abs(cable["available"] - (run.cut_length - 5)) < 1e-5
print("Arm cable estimate", cable["available"], "mm, least slack at frame", cable["least_slack"])
arm.save(str(folder / "Arm.blasm"))
bl.run_command("view.fit")
bl.run_command("assembly.motion")
