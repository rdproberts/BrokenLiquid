"""Open Interference Detection with an overlap, a contact and two gaps."""
from pathlib import Path
import tempfile

import brokenliquid as bl

part = bl.new_part()
part.box(10, 10, 10)
part.save(str(Path(tempfile.mkdtemp()) / "block.blpart"))
assembly = bl.new_assembly()
base = assembly.insert(part, fixed=True)
near = assembly.insert(part, at=(10.25, 0, 0))
touching = assembly.insert(part, at=(20.25, 0, 0))
overlap = assembly.insert(part, at=(30, 0, 0))
last = assembly.insert(part, at=(40.4, 0, 0))
assembly.ignore_interference(overlap, last, "Space for a shim")
assert len(assembly.interference(clearance=0.5)) == 3
assert len(assembly.interference(clearance=0.5, show_ignored=True)) == 4
bl.run_command("view.fit")
bl.run_command("assembly.interference")
