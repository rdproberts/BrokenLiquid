def case_footprint():
    f = bl.Footprint("Box")
    f.symbol = "resistor"
    assert any("Pins without pads" in s for s in f.problems)
    f.generate(dict(name="Chip", kind="chip", span=1.6, leadWidth=.8, foot=.3, height=.5))
    assert not f.detached and not f.problems
    f.pattern(dict(shape="circle", size=1, at=(0, 5)), 4, centre=(0, 0), prefix="J")
    assert f.detached and f.drawing["pads"][3]["at"] == [-5, 0]
    assert f.undo() and not f.detached and f.redo()
    f.copy([0, 1], (0, 10), mirror_x=True)
    f.renumber([7, 6], prefix="H", start=9, step=-1)
    assert f.drawing["pads"][6]["number"] == "H8"
    assert abs(f.distance(0, 1, 2.5) - 2.5) < 1e-6
    sk = bl.new_part().sketch(on="Front")
    sk.rectangle_center((0, 0), width=2, height=1)
    f.pad(dict(number="P", at=(10, 10), mask=.1, paste=False), sketch=sk)
    assert abs(f.opening_area(8) - 2.6314) < .001 and f.opening_area(8, "paste") == 0
    f.draw({"layer": "top-notes", "line": [[0, 0], [1, 0]], "width": .15})
    updated = f.drawing
    updated["body"] = {"offset": [0, 0, 1], "turn": [0, 0, 90]}
    f.drawing = updated
    path = FOLDER + "footprint.json"
    f.save(path)
    again = bl.Footprint("Empty")
    again.open(path)
    assert again.drawing == f.drawing and again.detached and again.package == f.package
    assert again.symbol == f.symbol and again.distance(0, 1) == 2.5
    refused(again.pad, dict(number="oops", shape="rectangle", size=[0, 1]))
    assert again.drawing == f.drawing
    assert bl.new_board().add_footprint(f.drawing) == "Chip"
