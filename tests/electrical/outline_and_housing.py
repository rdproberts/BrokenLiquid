"""The outline follows the case. The lid and base follow the connector and mounting hole."""
from pathlib import Path
import tempfile

import brokenliquid as bl

folder = Path(tempfile.mkdtemp())
h = bl.new_part()
h.box(60, 40, 20)
h.shell(h.faces(normal="+Y"), 2)
h.save(str(folder / "Housing.blpart"))
b = bl.new_board()
socket = bl.LibraryPart("Socket", symbol="connector-02")
socket.add_footprint(package={"name": "Header 2", "kind": "header", "pins": 2, "pitch": 2.54,
                              "leadWidth": 0.64, "bodyAcross": 2.5, "bodyAlong": 5.0, "height": 10.5})
b.page(1).place(socket, at=(50, 100), reference="J1")
b.set_rectangle(50, 30)
b.place("J1", at=(-6, 0))
b.save(str(folder / "Card.blpcb"))
a = bl.new_assembly()
owner = a.insert(h, fixed=True)
card = a.insert(b, at=(0, 0, 9), fixed=True)
edit = a.edit_board(card)
rim = min(owner.faces(normal="-Z"), key=lambda f: f.center[2])
outline = edit.project_outline(rim, offset=-2.5, replace=True)
assert len(b.form.external_references) == 4 and not b.problems, b.problems
outline.circle((8, 0), diameter=3)
edit.finish()
other = a.edit_part(owner)
top = max(h.faces(normal="+Z"), key=lambda f: f.center[2])
cut = h.openings(card, ["J1"], wall=top, clearance=0.5)
posts = h.bosses_on(card)
other.finish()
h.set_value("Box1.Width", 65)
a.rebuild()
assert cut.state == posts.state == "ok", (cut.message, posts.message)
assert max(x for x, y in b.outline_points[0]) == 30, b.outline_points
h.save()
b.save()
a.save(str(folder / "Assembly.blasm"))
bl.run_command("view.fit")
