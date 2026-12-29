"""A sheet of electrical parts drawn from the actual part files."""
from pathlib import Path
import tempfile

import brokenliquid as bl

folder = Path(tempfile.mkdtemp())
assembly = bl.new_assembly()
assembly.save(str(folder / "range.blasm"))
parts = []
for family in bl.electrical_parts():
    kind = family["kind"]
    for angled in ([False, True] if kind in ("header", "socket") else [False]):
        i = len(parts)
        pins = dict(count=6, rows=2) if kind in ("header", "socket") else {}
        item = assembly.insert_electrical(kind, angled=angled, at=(40 * (i % 5), -40 * (i // 5), 0), **pins)
        parts.append((family["name"] + ("  90°" if angled else ""), item.path))

sheet = bl.new_drawing(sheet="A3")
sheet.scale = 1.5
sheet.properties = {"Title": "Electrical parts", "PartNumber": "Layout examples",
                    "Material": "Various", "Mass": "—"}
sheet.note("Electrical parts   /   Layout examples", (215, 275), height=5)
for i, (name, path) in enumerate(parts):
    x, y = 60 + 77 * (i % 5), 236 - 71 * (i // 5)
    view = sheet.view(path, "Isometric", at=(x, y), hidden_lines=False)
    left, bottom, right, top = view.box
    view.position = (2 * x - (left + right) / 2, 2 * y - (bottom + top) / 2)
    sheet.note(name, (x, y - 31), height=3)
assert len(sheet.views) == 15 and not sheet.off_paper
