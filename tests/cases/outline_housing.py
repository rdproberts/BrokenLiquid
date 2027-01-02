"""Each document owns its own dimensions and follows the other through the assembly."""


def case_offset_each_edge_and_shrink():
    h = bl.new_part()
    h.box(60, 40, 20)
    h.shell(h.faces(normal="+Y"), 2)
    h.save(FOLDER + "Housing.blpart")
    b = bl.new_board()
    socket = bl.LibraryPart("Socket", symbol="connector-02")
    socket.add_footprint(package={"name": "Header 2", "kind": "header", "pins": 2, "pitch": 2.54,
                                  "leadWidth": 0.64, "bodyAcross": 2.5, "bodyAlong": 5.0, "height": 10.5})
    j = b.page(1).place(socket, at=(50, 100), reference="J1")
    b.page(1).label("OUT", at=j.pins["1"])
    b.set_rectangle(50, 30)
    b.place("J1", at=(23, 0))
    b.track("OUT", [(1, 5), (24, 5)])
    b.save(FOLDER + "Card.blpcb")
    a = bl.new_assembly()
    owner = a.insert(h, fixed=True)
    card = a.insert(b, at=(0, 0, 9), fixed=True)
    edit = a.edit_board(card)
    rim = min(owner.faces(normal="-Z"), key=lambda f: f.center[2])
    outline = edit.project_outline(rim, offset=-2.5, replace=True)
    edit.finish()
    links = b.form.external_references
    assert len(links) == 4 and not b.outside, b.outside
    assert all(len(link["curves"]) == 1 and "Housing" in link["geometry"] for link in links)
    key = links[0]["id"]
    b.form.freeze_reference(key)
    assert [link["frozen"] for link in b.form.external_references] == [True, False, False, False]
    b.form.break_reference(key)
    assert len(b.form.external_references) == 3
    b.undo()
    b.undo()
    h.set_value("Box1.Width", 40)
    assert max(x for x, y in b.outline_points[0]) == 17.5, b.form.external_references
    assert b.placement("J1").at == (23, 0)
    assert len(b.outside) == 2 and "J1" in " ".join(b.outside) and "track" in " ".join(b.outside), b.outside
    assert "J1" in card.message and "track" in card.message, card.message  # the assembly says so too
    h.undo()
    assert max(x for x, y in b.outline_points[0]) == 27.5 and not b.outside and not card.message
    h.set_value("Box1.Width", 65)
    b.save()
    again = bl.open(FOLDER + "Card.blpcb")
    assert len(again.form.external_references) == 4
    assert max(x for x, y in again.outline_points[0]) == 30, again.outline_points


def case_a_frozen_edge_stays_and_its_neighbours_reach_it():
    h = bl.new_part()
    h.box(60, 40, 20)
    h.fillet(h.edges(parallel_to="Z"), 5)
    h.save(FOLDER + "Round.blpart")
    b = bl.new_board()
    b.set_rectangle(50, 30)
    b.save(FOLDER + "RoundCard.blpcb")
    a = bl.new_assembly()
    owner = a.insert(h, fixed=True)
    card = a.insert(b, at=(0, 0, 9), fixed=True)
    edit = a.edit_board(card)
    edit.project_outline(owner.faces(normal="-Z")[0], offset=-2, replace=True)
    edit.finish()
    links = {link["geometry"].split(" follows")[0]: link for link in b.form.external_references}
    assert len(links) == 8 and "2.00 mm from it" in links["Left edge"]["geometry"], links
    b.form.freeze_reference(links["Left edge"]["id"])
    h.set_value("Box1.Width", 70)
    xs = [x for x, y in b.outline_points[0]]
    assert abs(min(xs) + 28) < 1e-6 and abs(max(xs) - 33) < 1e-6 and not b.problems, (xs, b.problems)
    part = card.faces(normal="+Z")
    assert part, "the plate is still there"
    b.form.freeze_reference(links["Left edge"]["id"], False)
    assert abs(min(x for x, y in b.outline_points[0]) + 33) < 1e-6


def case_saved_under_another_name():
    h = bl.new_part()
    h.box(40, 30, 2)
    h.save(FOLDER + "Plate.blpart")
    b = bl.new_board()
    b.set_rectangle(40, 30)
    b.save(FOLDER + "First.blpcb")
    a = bl.new_assembly()
    owner = a.insert(h, fixed=True)
    card = a.insert(b, fixed=True, at=(0, 0, 5))
    edit = a.edit_board(card)
    edit.project_outline(owner.faces(normal="-Z")[0], replace=True)
    edit.finish()
    b.save()
    b.save(FOLDER + "Second.blpcb")  # the assembly stays with the first file
    b.form.break_reference(b.form.external_references[0]["id"])
    h.set_value("Box1.Width", 50)
    assert abs(max(x for x, y in b.outline_points[0]) - 20) < 1e-6, b.outline_points


def case_hole_follows_a_post():
    part = bl.new_part()
    part.box(40, 30, 2)
    part.cylinder(3, 7, at=(10, 0))
    part.save(FOLDER + "Base.blpart")
    b = bl.new_board()
    b.set_rectangle(40, 30)
    b.save(FOLDER + "OnPosts.blpcb")
    a = bl.new_assembly()
    base = a.insert(part, fixed=True)
    card = a.insert(b, fixed=True, at=(0, 0, 7))
    edit = a.edit_board(card)
    edit.project_outline(base.faces(normal="-Z")[0], replace=True)
    post = max(base.faces(normal="+Z"), key=lambda f: f.center[2])
    edit.project(b.outline, post)
    edit.finish()
    assert b.hole("H1").at == (10, 0) and b.hole("H1").size == 3
    part.set_value("Cylinder1.Diameter", 4)
    assert b.hole("H1").size == 4 and not b.problems
    part.undo()
    assert b.hole("H1").size == 3


def case_lid_follows_card():
    b = bl.new_board()
    s = b.set_rectangle(40, 30)
    b.save(FOLDER + "Source.blpcb")
    a = bl.new_assembly()
    card = a.insert(b, fixed=True)
    top = card.board_faces("top")[0]
    edit = a.new_part(FOLDER + "Lid.blpart", on=top)
    lid = edit.part
    sketch = lid.sketches[0]
    edit.project(sketch, top)
    lid.extrude(sketch, 2)
    edit.finish()
    same(lid.volume, 2400)
    width = next(d for d in s.dimensions if abs(d.value - 40) < 1e-5)
    b.form.set_value(width.name, 45)
    same(lid.volume, 2700)
    b.undo()
    same(lid.volume, 2400)
