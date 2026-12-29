"""A lid follows the box. The box takes a blind cut from the top of the lid."""
from math import pi
from pathlib import Path
import tempfile

import brokenliquid as bl

folder = Path(tempfile.mkdtemp())
box = bl.new_part()
box.box(40, 30, 5)
box.save(str(folder / "box.blpart"))
stack = bl.new_assembly()
base = stack.insert(box, fixed=True)
top = base.faces(normal="Z")[0]
edit = stack.new_part(str(folder / "lid.blpart"), on=top)
lid = edit.part
outline = lid.sketches[0]
edit.project(outline, top)
lid.extrude(outline, 5)
lid.save()
edit.finish()

other = stack.edit_part(base)
cut = other.sketch(stack.components[-1].faces(normal="Z")[0])
cut.circle((0, 0), 2)
box.extrude(cut, 8, reverse=True, cut=True)
other.finish()
box.set_value("Box1.Width", 50)
lid.set_value("Extrude1.Depth", 6)
stack.rebuild()  # the window batches notifications until the script finishes
assert abs(lid.volume - 9000) < 1e-5, lid.volume
assert abs(box.volume - (7500 - 8 * pi)) < 1e-5, box.volume
bl.run_command("view.fit")
