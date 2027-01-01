def case_board_marks():
    b = bl.new_board()
    b.set_rectangle(48, 30)
    b.title_block = {"Title": "Motor", "Revision": "C", "Date": "2026-12-15"}
    label = b.add_text("{name} {revision} {date}", (20, 20))
    assert label.text == "Motor C 2026-12-15" and label.area > 0
    b.title_block = {"Title": "Test", "Revision": "D", "Date": "2026-12-16"}
    assert label.text == "Test D 2026-12-16"
    legend = b.add_text("{layer}", (20, 9), layer="bottom-mask", angle=90)
    assert legend.text == legend.layer == "bottom-mask"
    stack = b.mark_table("layers", (65, 15))
    b.set_copper_layers(4)
    assert "inner-1" in stack.text, stack.text
    drills = b.mark_table("drills", (65, 0))
    b.tooling_hole((24, 4), 2.4)
    assert "2.400" in drills.text and not b.holes[0].plated, drills.text
    b.undo()
    assert not b.holes and "2.400" not in drills.text
    b.redo()
    b.outline_dimensions((-3, 34))
    assert any(t.text == "48.000 mm" for t in b.marks)
    edge = next(d for d in b.outline.dimensions if abs(d.value - 48) < 1e-9)
    b.form.set_value(edge.name, 50)
    assert any(t.text == "50.000 mm" for t in b.marks)
    b.undo()
    assert any(t.text == "48.000 mm" for t in b.marks)
    for bottom in (False, True):
        b.alignment_marks([(4, 4), (44, 4), (4, 26)], 1, 0.5, bottom=bottom)
    path = FOLDER + "logo.pbm"
    with open(path, "w") as f:
        f.write("P1\n4 1\n1 1 1 1\n")
    logo, thin, warning = b.add_logo(path, (30, 23), 4, minimum=1.5)
    same(logo.area, 4, 0.01)
    assert warning and 0.98 < thin < 1.02
    a = b.area(None, from_edge=0.5, islands="keep")
    b.fill_copper()
    full = a.copper_size
    assert not a.covers((4.85, 4)), "The free ring must be clear of the copper fill"
    cut = b.add_text("H", (20, 13), layer="top-copper", negative=True, height=4, thickness=0.6)
    b.fill_copper()
    assert cut.negative and not a.covers((20, 13)) and full - a.copper_size > 4
    count = len(b.marks)
    refused(b.add_text, "", (1, 1))
    refused(b.add_text, "漢", (2, 2))
    refused(b.add_text, "NO", (1, 1), negative=True)
    refused(b.add_text, "NO", (1, 1), thickness=0)
    refused(b.alignment_marks, [(1, 1)], 1, 0.4)
    refused(b.tooling_hole, (100, 100), 3)
    refused(b.add_logo, path + "bad", (1, 1), 1)
    assert len(b.marks) == count
    b.add_footprint({"name": "Pair", "pads": [
        {"number": str(i + 1), "shape": "rectangle", "at": [x, 0], "size": [1, 2]}
        for i, x in enumerate((-2, 2))]})
    b.page(1).place("resistor", at=(40, 60), footprint="Pair", value="10k")
    b.place("R1", at=(15, 9), angle=45, side="bottom")
    assert b.arrange_labels(angle=90) == (2, [])
    assert b.arrange_labels(values=False) == (1, [])
    refused(b.arrange_labels, height=0.1, thickness=0.2)
    assert b.arrange_labels(height=20, thickness=1) == (0, ["R1"]), "letters as large as the board"
    path = FOLDER + "marks.blpcb"
    b.save(path)
    b.close()
    again = bl.open(path)
    assert len(again.marks) == count
    assert any(t.negative and t.text == "H" for t in again.marks)
    assert any("2.400" in t.text for t in again.marks)
