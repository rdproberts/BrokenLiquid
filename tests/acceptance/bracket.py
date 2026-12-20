"""Opposite flanges and a return on the right flange."""
import math
from pathlib import Path
import brokenliquid as bl

p = bl.new_part()
s = p.sketch()
s.rectangle((0, 0), (60, 40))
p.base_flange(s)
p.edge_flange([p.edge_at((0, 20, 1)), p.edge_at((60, 20, 1))], 15)
p.hem(p.edge_at((62, 20, 17)), 6)
p.flat_pattern()
for length in (6, 8):
    if length == 8:
        p.set_value("Hem1.Length", length)
    # Two quarter bends and a half bend. The neutral line is 0.42 mm into the sheet.
    assert abs(p.volume - 40 * (60 + 30 + length + 3 * math.pi)) < 1e-4
    path = Path(FOLDER) / "bracket.dxf"
    p.export_flat(path)
    data = path.read_text().splitlines()
    lines = []
    for code, value in zip(data[::2], data[1::2]):
        if int(code) == 0:
            lines.append({})
        if lines:
            lines[-1][int(code)] = value.strip()
    assert sum(row.get(8, "").startswith("BEND_") for row in lines) == 3
    perimeter = 0
    for row in lines:
        if row.get(8) == "OUTLINE":
            dx = float(row[11]) - float(row[10])
            dy = float(row[21]) - float(row[20])
            perimeter += math.hypot(dx, dy)
    assert abs(perimeter - 2 * (40 + 90 + length + 2 * math.pi * 1.42)) < 0.001, perimeter
print("3 bend lines, outline", round(perimeter, 4), "mm")
