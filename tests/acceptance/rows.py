"""Use three table rows as separate assembly components and drawing views."""
from pathlib import Path
import brokenliquid as bl

p = bl.new_part()
p.box(40, 30, 5)
p.box(10, 10, 2, on=p.face_at((0, 0, 5)), name="Pad")
table = Path(FOLDER) / "sizes.csv"
table.write_text("Configuration,Box1.Height,suppress:Pad\nDefault,5,false\nTall,10,false\nBlank,3,true\n")
p.import_configurations(str(table))
for name, expected in (("Default", 6200), ("Tall", 12200), ("Blank", 3600)):
    p.active_configuration = name
    assert abs(p.volume - expected) < 1e-6, p.volume
p.save(FOLDER + "sizes.blpart")
a = bl.new_assembly()
drawing = bl.new_drawing()
for i, name in enumerate(("Default", "Tall", "Blank")):
    part = a.insert(p, at=(i * 60, 0, 0))
    part.configuration = name
    view = drawing.view(p, at=(50 + 75 * i, 80))
    view.configuration = name
    assert part.configuration == view.configuration == name
print("3 configurations: 6200, 12200, 3600 mm3")
