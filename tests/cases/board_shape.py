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
