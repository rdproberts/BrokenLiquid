"""A board in 3D, by itself and as a component of an assembly."""

HEADER = {"name": "Header 2", "kind": "header", "pins": 2, "pitch": 2.54, "leadWidth": 0.64, "bodyAcross": 2.5, "bodyAlong": 5.0, "height": 8.5}
CHIP = {"name": "0603", "kind": "chip", "span": [1.5, 1.7], "foot": [0.1, 0.5], "leadWidth": [0.7, 0.9], "height": 0.55}


def card():
    """60 x 40 mm with a hole of 3.2 mm in each corner, 4 mm from the edges; J1 with pins, R1 and R2 of one kind, R2 on the bottom."""
    b = bl.new_board()
    page = b.page(1)
    socket = bl.LibraryPart("Socket", symbol="connector-02")
    socket.add_footprint(package=HEADER)
    chip = bl.LibraryPart("Resistor", symbol="resistor")
    chip.add_footprint(package=CHIP)
    page.place(socket, at=(50, 100), reference="J1")
    page.place(chip, at=(90, 100), reference="R1", value="10k")
    page.place(chip, at=(120, 100), reference="R2", value="10k")
    b.set_rectangle(60, 40, hole=3.2, inset=4)
    b.place("J1", at=(30, 20))
    b.place("R1", at=(10, 20))
    b.place("R2", at=(50, 20), side="bottom")
    return b


def case_solid():
    b = card()
    s = b.solid
    assert len(s.bodies) == 4, s.bodies
    top, = s.board_faces("top")
    same(top.center[2], b.thickness)
    assert len(s.board_faces("H1")) == 1 and s.board_faces("H1")[0].type == "cylinder"
    assert len(s.board_faces("J1", normal="+Z")) >= 1
    low = min(f.center[2] for f in s.board_faces("R2"))
    assert low < -0.3, low                                  # it hangs below the board
    assert "nothing called" in refused(lambda: s.board_faces("Q7"))
    assert "Choose a circuit board" in refused(lambda: block()[0].board_faces("top"))
    # It is what the board makes of it, and cannot be edited by itself.
    assert "layout" in refused(lambda: s.box(1, 1, 1))
    assert "Save the board" in refused(lambda: s.save(FOLDER + "solid.blpart"))
    x = s.board_faces("R1", normal="+Z")[0].center[0]
    b.place("R1", at=(15, 20))
    same(b.solid.board_faces("R1", normal="+Z")[0].center[0], x + 5, 1e-5)
    b.undo()
    same(b.solid.board_faces("R1", normal="+Z")[0].center[0], x, 1e-5)
    b.component("R1").do_not_fit = True
    assert len(b.solid.bodies) == 3


def case_finished():
    b = card()
    assert b.check_3d() == []
    assert b.export(FOLDER + "plate.step", parts=False, plated=False)["bodies"] == 1
    assert b.export(FOLDER + "tall.step", min_height=1)["bodies"] == 2
    assert b.export(FOLDER + "full.glb", copper=True)["bodies"] > 4
    assert b.export(FOLDER + "fit.stl")["triangles"] > 0
    assert b.export(FOLDER + "card.3mf")["bodies"] == 4
    assert "height" in refused(lambda: b.export(FOLDER + "bad.step", min_height=-1))
    assert "clearance" in refused(lambda: b.check_3d(-1))
    b.place("R2", at=(10.1, 20))
    hit, = b.check_3d()
    assert hit["volume"] > 0 and hit["gap"] is None and hit["text"] in b.problems
    p, q = hit["first"], hit["second"]
    assert {p.reference, q.reference} == {"R1", "R2"}
    assert "why" in refused(lambda: b.ignore_fit(p, q, " "))
    b.ignore_fit(q, p, "Combined package")
    assert b.check_3d()[0]["reason"] == "Combined package"
    assert hit["text"] not in b.problems
    b.restore_fit(p, q)
    assert not b.check_3d()[0]["reason"]
    b.place("R2", at=(12.1, 20))
    assert hit["text"] not in b.problems
    assert b.check_3d(0.5) == []
    same(b.check_3d(0.500001)[0]["gap"], 0.5)
    b.place("R2", at=(18, 20))
    path = FOLDER + "fitted.blpcb"
    b.save(path)
    a = bl.new_assembly()
    a.insert(path)
    assert a.export(FOLDER + "bare.step", board_parts=False)["bodies"] == 1
    assert a.export(FOLDER + "fitted.step", copper=True)["bodies"] > 4


def case_component():
    b = card()
    a = bl.new_assembly()
    assert "Save" in refused(lambda: a.insert(b))           # an assembly uses files
    path = FOLDER + "card.blpcb"
    b.save(path)
    c = a.insert(path)
    assert c.fixed and len(c.board_parts) == 3
    assert {p["reference"] for p in c.board_parts} == {"J1", "R1", "R2"}
    assert "circuit board" in refused(lambda: a.edit_part(c))
    pin, _ = block(3, 3, 3)
    peg = pin.cylinder(3, 10, at=(0, 0), merge=False)
    peg_file = saved(pin, "peg.blpart")
    p = a.insert(peg_file, at=(20, 20, 30))
    a.mate("coincident", p.faces(normal="-Z")[0], c.board_faces("top")[0])
    a.mate("concentric", [f for f in p.faces(type="cylinder")][0], c.board_faces("H1")[0])
    assert all(m.state == "ok" for m in a.mates), [(m.name, m.state) for m in a.mates]
    hole = c.board_faces("H1")[0].center
    same(p.position[2], b.thickness, 1e-5)
    a.save(FOLDER + "box.blasm")

    # The layout moves a part, and the one in the assembly moves when the board is saved.
    before = c.board_faces("J1", normal="+Z")[0].center
    b.place("J1", at=(35, 22))
    b.save()
    a.rebuild()
    after = c.board_faces("J1", normal="+Z")[0].center
    same((after[0] - before[0], after[1] - before[1]), (5, 2), 1e-5)
    same(c.board_faces("H1")[0].center, hole, 1e-6)
    assert all(m.state == "ok" for m in a.mates)

    # What is bought: the board, or all that is on it.
    assert [r["quantity"] for r in a.bom()] == [1, 1]
    rows = a.bom(board_parts=True)
    resistors, = [r for r in rows if "R1" in r["note"]]
    assert resistors["quantity"] == 2 and "R2" in resistors["note"] and resistors["path"] == "", resistors
    assert a.interference() == [], a.interference()         # the peg only touches the board

    # Moved apart, and in a file for others.
    apart = a.exploded_view([(p, c.board_faces("top")[0], 25)])
    same(p.exploded, (0, 0, 25), 1e-6)
    a.collapse()
    a.exploded_view([(c, "Z", -15)])
    same(c.exploded, (0, 0, -15), 1e-6)
    a.collapse()
    apart.explode()
    a.export(FOLDER + "box.step")
    assert os.path.getsize(FOLDER + "box.step") > 10000

    # In a sub-assembly, on a drawing, and in the list of files.
    a.save()
    outer = bl.new_assembly()
    inner = outer.insert(a)
    assert "circuit board" in refused(lambda: inner.board_faces("top"))
    assert any(f["path"].endswith("card.blpcb") for f in outer.files())
    d = bl.auto_drawing(b)
    d.save(FOLDER + "card.bldraw")
    d.export(FOLDER + "card.svg")
    assert os.path.getsize(FOLDER + "card.svg") > 2000
