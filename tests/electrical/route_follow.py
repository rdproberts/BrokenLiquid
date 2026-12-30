"""Slide the lid, inspect the guide and the wall, and check harnesses only."""
from pathlib import Path
import tempfile

import brokenliquid as bl

folder = Path(tempfile.mkdtemp())
plug = bl.new_part()
plug.box(8, 12, 10)
plug.connection_point((-4, 0, 5), "-X", pins=["Return"], name="Socket")
plug.save(str(folder / "Lid.blpart"))

clip = bl.new_part()
clip.box(5, 6, 8)
clip.clip_point((0, 0, 5), "X", name="Guide")
clip.save(str(folder / "Clip.blpart"))
wall = bl.new_part()
wall.box(3, 20, 14)
wall.save(str(folder / "Wall.blpart"))
rail = bl.new_assembly()
rail.insert(clip, at=(25, 0, 0), fixed=True)
rail.insert(wall, at=(55, 0, 0), fixed=True)
rail.save(str(folder / "Rail.blasm"))
h = bl.new_part()
h.save(str(folder / "Harness.blpart"))
a = bl.new_assembly()
support = a.insert(rail, fixed=True)
lid = a.insert(plug, at=(90, 0, 0), fixed=False)
owner = a.insert(h, fixed=True)
editor = a.edit_part(owner)
lead = editor.part.route((0, 0, 5), (lid, "Socket"), "UL 1007 24 AWG",
                         through=[(support.components[0], "Guide")], colour="RD")
editor.finish()
lid.position = (110, 0, 0)
a.rebuild()
assert abs(lead.route_length - 106) < 1e-5
assert len(a.interference(harnesses_only=True)) == 1
h.save()
a.save(str(folder / "Loom.blasm"))
bl.run_command("view.fit")
bl.run_command("assembly.interference")
