"""Trial artwork and manufacturing notes on a controller."""
import brokenliquid as bl
from pathlib import Path
from tempfile import TemporaryDirectory

b = bl.new_board()
b.set_rectangle(72, 46, radius=2)
b.title_block = {"Title": "DRIVE", "Revision": "B"}
b.set_copper_layers(4)
b.add_text("{name} / {revision}", (34, 37), height=3.5, thickness=0.5)
b.add_text("24 V   +   −", (34, 9), height=1.8, thickness=0.25)
b.add_text("J1", (63, 21), height=2, angle=90)
b.add_text("SENSE", (44, 24), layer="bottom-silkscreen", height=2)
b.add_text("{layer}", (36, 4), layer="top-copper", height=1.2)
b.alignment_marks([(4, 4), (68, 4), (4, 42)], 1.2, 0.6)
b.tooling_hole((9, 23), 3)
b.tooling_hole((63, 31), 3)
with TemporaryDirectory() as folder:
    file = Path(folder) / "bolt.svg"
    file.write_text('<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 10 10" width="10mm" height="10mm">'
                    '<polygon points="5,0 1,6 4,6 3,10 9,4 6,4 8,0"/></svg>')
    b.add_logo(str(file), (13, 36), 7)
b.add_footprint({"name": "Pair", "pads": [
    {"number": str(i + 1), "shape": "rectangle", "at": [x, 0], "size": [1.5, 2.4]}
    for i, x in enumerate((-2, 2))]})
for i in range(3):
    b.page(1).place("resistor", at=(40 + 40*i, 60), footprint="Pair", value="10k")
    b.place("R" + str(i+1), at=(23 + 12*i, 22))
assert b.arrange_labels(height=1.2, thickness=0.18) == (6, [])
b.mark_table("layers", (98, 30), height=1.2)
b.mark_table("drills", (98, 9), height=1.2)
b.outline_dimensions((-5, 51), height=1.4)
bl.run_command("board.layout")
bl.run_command("board.layers.all")
bl.run_command("view.fit")
