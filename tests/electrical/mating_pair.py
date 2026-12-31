"""A plug swung onto the board socket. Unplug it to move it again."""
import tempfile
from pathlib import Path

import brokenliquid as bl

folder = Path(tempfile.mkdtemp())
for kind, number, other, width in (("socket", "S8", "P8", 24), ("plug", "P8", "S8", 20)):
    part = bl.new_part()
    part.box(width, 10, 6)
    part.connection_point((-7, 0, 6), "Z", up="Y", last=(7, 0, 6), per_row=8)
    part.electrical = dict(kind=kind, maker="Field", number=number, mating_number=other, series="Bench")
    part.save(str(folder / (kind + ".blpart")))
    part.close()
assembly = bl.new_assembly()
socket = assembly.insert(str(folder / "socket.blpart"))
plug = assembly.insert(str(folder / "plug.blpart"), at=(65, 20, 0))
plug.rotate("Y", 63)
mate = assembly.plug(plug, socket)
assert len(assembly.mates) == 1 and len(mate.contacts) == 8
bl.run_command("view.fit")
print("mating-pair: one lock, eight contacts")
