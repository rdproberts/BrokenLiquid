"""Smoke demo for reference markers, the assembly tree and a whole-frame mate."""
from pathlib import Path
import tempfile

import brokenliquid as bl

folder = Path(tempfile.mkdtemp())
p = bl.new_part()
p.box(20, 15, 10)
start = p.reference_point((0, 0, 0), name="Base")
end = p.reference_point((0, 0, 10), name="Top centre")
p.coordinate_system(start, name="Plug")
p.coordinate_system(end, name="Socket")
p.save(str(folder / "block.blpart"))

a = bl.new_assembly()
base = a.insert(p, fixed=True)
upper = a.insert(p, at=(30, 0, 5))
a.mate("coincident", base.coordinate_system("Socket"), upper.coordinate_system("Plug"))
assert upper.freedom == 0
assert abs(upper.to_assembly((0, 0, 0))[2] - 10) < 1e-5
bl.run_command("view.fit")
bl.run_command("assembly.mate")
