"""A connector drop, a splice and a measured bend on an assembly drawing."""
import os
import tempfile

import brokenliquid as bl

p = bl.new_part()
a = p.connection_point((0, 0, 0), "X", name="J1")
b = p.connection_point((310, 0, 0), "-X", name="J2")
run = p.route(a, b, ["UL 1007 24 AWG"] * 3, bend_radius=8, smooth=False)
run.route_branch(0, .4, 0, (182, 82, 0))
run.route_splice(1, .45, "Crimp", 10)
p.save(os.path.join(tempfile.mkdtemp(), "Loom.blpart"))
drawing = bl.new_drawing()
v = drawing.harness_view(p, style="true", at=(205, 151), single=True)
nodes = {n["id"]: n for n in v.harness_nodes}
tail = next(r for r in v.harness_runs if nodes[r["child"]]["kind"] == "connector")
v.arrange_harness("bend", tail["id"], angle=-30, fraction=.55)
v.arrange_harness("rotate", tail["child"], angle=-30)
sizes = v.dimension_harness(tolerance=1.5)
assert all(d.state == "ok" for d in sizes)
print("Harness arrangement", len(sizes), "dimensions")
bl.run_command("view.fit")
