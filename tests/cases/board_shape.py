def case_step_board():
    folder = FOLDER
    plate = bl.new_part()
    plate.box(60, 40, 1.6)
    plate.save(folder + "plate.blpart")
    plug = bl.new_part()
    plug.cylinder(6, 8)
    plug.save(folder + "socket.blpart")
    source = bl.new_assembly()
    source.insert(plate)
    contact = source.insert(plug, at=(12, 8, 1.6))
    contact.name = "J1"
    path = folder + "sample.step"
    source.export(path)
    a = bl.new_assembly()
    c = a.insert_board(path)
    row, = c.board_parts
    assert row["model"] and not row["guessed"] and row["reference"] == "J1", row
    assert row["at"] == (12, 8), row
    assert c.changes() == []
    contact.position = (15, 8, 1.6)
    contact.rotate("Z", 90)
    source.export(path)
    changes = c.reload()
    assert changes == ["J1 moved 3 mm", "J1 turned 90°"], changes
    contact.name = "Socket"
    source.export(path)
    assert any("Guessed match" in line for line in c.reload())
    assert c.board_parts[0]["guessed"]
    part = bl.new_part()
    refused(part.board_from_file, path, plate=99)
    assert not part.bodies
    part.board_from_file(path, plate=1, parts=False)
    assert len(part.bodies) == 1


def case_linked_board():
    path = FOLDER + "input.board_pcb"
    text = """(board_pcb (version 20240108) (general (thickness 1.6))
        (gr_rect (start 0 0) (end 30 40) (layer "Edge.Cuts"))
        (net 1 "Sense") (footprint Header (layer F.Cu) (at 5 8)
        (property Reference J1) (property Value Input)
        (pad 1 smd rect (at 0 0) (size 2 1) (layers F.Cu) (net 1 Sense))))"""
    with open(path, "w") as file:
        file.write(text)
    a = bl.new_assembly()
    c = a.insert_board(path, heights={"Header": 7})
    assert c.fixed and c.board_parts[0]["height"] == 7
    assert c.board_parts[0]["pins"] == [("1", "Sense")]
    assert c.changes() == []
    with open(path, "w") as file:
        file.write(text.replace("(at 5 8)", "(at 8 8)"))
    assert c.changes() == ["J1 moved 3 mm"]
    assert c.board_parts[0]["at"] == (5, -8)
    assert c.reload() == ["J1 moved 3 mm"]
    assert c.board_parts[0]["at"] == (8, -8)
    p = c.board_part
    assert p.features[0].board_messages == ["J1 moved 3 mm"]
    p.undo()
    assert c.board_parts[0]["at"] == (5, -8)
    assert p.features[0].reload() == ["J1 moved 3 mm"]
    assert c.board_parts[0]["at"] == (8, -8)
    p.save()
    part = bl.new_part()
    f = part.board_from_file(path, parts=False)
    assert not f.board_parts and len(part.bodies) == 1
    refused(part.board_from_file, path, heights={"Header": -1})
    os.remove(path)
    assert "missing" in f.board_status.lower()
    refused(f.reload)
    assert len(part.bodies) == 1


def case_board_housing():
    path = FOLDER + "housing.board_pcb"
    text = """(board_pcb (version 20240108) (general (thickness 1.6))
        (gr_rect (start 0 0) (end 40 40) (layer "Edge.Cuts"))
        (footprint "Trial:MountingHole" (layer "F.Cu") (at 8 8)
        (property "Reference" "H1")
        (pad "" np_thru_hole circle (at 0 0) (size 3 3) (drill 3) (layers "*.Cu" "*.Mask")))
        (footprint Header (layer F.Cu) (at 15 15) (property Reference J1)
        (pad 1 smd rect (at 0 0) (size 4 2) (layers F.Cu)))
        (footprint Header (layer F.Cu) (at 30 15) (property Reference J2)
        (pad 1 smd rect (at 0 0) (size 4 2) (layers F.Cu))))"""
    with open(path, "w") as out:
        out.write(text)
    h = bl.new_part()
    h.box(50, 50, 20, at=(20, -20))
    h.shell(h.faces(normal="+Y"), 2)
    saved(h, "housing.blpart")
    a = bl.new_assembly()
    owner = a.insert(h, fixed=True)
    board = a.insert_board(path, at=(0, 0, 10), fixed=False)
    editor = a.edit_part(owner)
    top = max(h.faces(normal="+Z"), key=lambda face: face.center[2])
    before = h.volume
    refused(h.openings, board, ["Bad"], wall=top)
    refused(h.openings, board, ["J1"], wall=top, clearance=-1)
    refused(h.openings, board, ["J1"], wall=top, direction="X")
    refused(h.openings, board, ["J1"], wall=top, step=0.2, chamfer=0.2)
    openings = h.openings(board, ["J1"], wall=top, clearance=0.3)
    assert openings.type == "openings" and "does not reach" in openings.message, openings.message
    same(before - h.volume, 4.6 * 2.6 * 2, 0.001)
    h.openings(board, ["J1", "J2"], wall=top, shape="outline", clearance=0, replace=openings)
    same(before - h.volume, 32, 0.001)
    h.openings(board, ["J1"], wall=top, shape="round", step=0.3, replace=openings)
    assert len(openings.board_places) == 1
    h.undo()
    assert len(openings.board_places) == 2
    posts = h.bosses_on(board)
    assert posts.type == "mounting-boss" and len(posts.board_places) == 1
    same(posts.board_places[0]["at"], (8, -8, 10))
    editor.finish()
    h.freeze_all_references()
    board.position = (2, 0, 11)
    a.rebuild()
    same(posts.board_places[0]["at"], (8, -8, 10))
    h.freeze_all_references(False)
    a.rebuild()
    same(posts.board_places[0]["at"], (10, -8, 11))
    same(openings.board_places[0]["at"][0], 17)
    for link in h.external_references:
        h.break_reference(link["id"])
    board.position = (4, 0, 12)
    a.rebuild()
    same(posts.board_places[0]["at"], (10, -8, 11))
    assert not h.external_references
    volume = h.volume
    h.save()
    a.close()
    h.close()
    alone = bl.open(FOLDER + "housing.blpart")
    same(alone.volume, volume, 0.001)
    same(alone.features[-1].board_places[0]["at"], (10, -8, 11))


def case_board_feature():
    p = bl.new_part()
    outline = [(1, 0, 0), (2, 60, 0), (3, 60, 40), (4, 0, 40)]
    socket = dict(reference="J1", at=(25, 30), box=((-4, -2), (4, 2)), height=6,
                  value="Socket", pins=[(1, "Supply", (0, 0))])
    holes = [("H3", 5, 5, 3, True)]
    f = p.board(outline, 1.6, holes=holes, placements=[socket])
    assert (f.type, f.name) == ("board", "Board1")
    assert len(p.bodies) == 2
    top = max(p.faces(normal="+Z"), key=lambda face: face.center[2])
    s = p.sketch(on=top)
    s.circle((0, 0), 0.5)
    p.board(outline, 2, holes=holes, placements=[dict(socket, at=(32, 30))], replace=f)
    all_ok(p)
    same(max(p.faces(normal="+Z"), key=lambda face: face.center[2]).center, (32, 30, 8))
    for bad in (dict(holes=holes * 2), dict(placements=[socket, socket]),
                dict(holes=[("H1", 200, 5, 2)]), dict(placements=[dict(socket, height=0)])):
        refused(p.board, outline, 1.6, replace=f, **bad)
        assert len(p.bodies) == 2
        same(max(p.faces(normal="+Z"), key=lambda face: face.center[2]).center, (32, 30, 8))
    refused(p.board, outline, 0)
    refused(p.board, outline, NAN)
    assert len(p.bodies) == 2
