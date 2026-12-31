"""A common trunk, a side branch and an alternate path."""
import brokenliquid as bl

part = bl.new_part()
a, b, tap, c = (0, 0, 0), (240, 0, 0), (120, 0, 0), (220, 85, 0)
lead = part.route(a, b, ["UL 1007 24 AWG"] * 4, bend_radius=10, smooth=False, colour="RD")
lead.route_branch(0, .25, 0, c)
backup = (120, -45, 0)
paths = [(a, tap, 10), (tap, b, 10), (tap, c, 5), (a, backup, 10), (backup, b, 10)]
proposal = part.route_along(paths, replace_manual=True, preview=True)
assert proposal["wires"][0]["paths"] == ["1", "3"]
assert proposal == part.route_along(paths, replace_manual=True)
assert len(lead.route_segments) == 3
assert proposal["diameters"]["1"] > proposal["diameters"]["2"] > 0
bl.run_command("view.fit")
