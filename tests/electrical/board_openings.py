"""A board in an open-front housing, cut for its header and probe."""
from pathlib import Path
import tempfile
import brokenliquid as bl

folder = Path(tempfile.mkdtemp())
housing = bl.new_part()
housing.box(100, 70, 20, at=(45, -30))
housing.shell(housing.faces(normal="+Y"), 2)
housing.save(str(folder / "Housing.blpart"))
a = bl.new_assembly()
owner = a.insert(housing, fixed=True)
source = Path(__file__).parent / "data" / "board-30-a.board_pcb"
card = a.insert_board(str(source), at=(0, 0, 9), fixed=True, height=9, output=str(folder / "Card.blpart"))
editor = a.edit_part(owner)
p = editor.part
top = max(p.faces(normal="+Z"), key=lambda f: f.center[2])
holes = p.openings(card, ["J1", "U1"], wall=top, clearance=0.5, radius=0.3, chamfer=0.3)
posts = p.bosses_on(card)
assert len(holes.board_places) == len(posts.board_places) == 2
assert holes.state == posts.state == "ok", (holes.message, posts.message)
editor.finish()
a.rebuild()
housing.save()
a.save(str(folder / "Board housing.blasm"))
bl.run_command("view.fit")
