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
