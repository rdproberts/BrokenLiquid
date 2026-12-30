def case_board_exchange():
    p = bl.new_part()
    shape = [(1, 0, 0), (2, 60, 0, (72, 12)), (3, 60, 24), (4, 0, 24)]
    def revision(x):
        return dict(reference="J1", value="Socket", at=(x, 8), box=((-2, -2), (2, 2)), height=7)
    b = p.board(shape, 1.6, placements=[revision(12)], holes=[("H1", 6, 8, 2)])
    s = p.sketch(on=max(p.faces(normal="+Z"), key=lambda face: face.area))
    s.rectangle((10, 5), (15, 9))
    refused(b.add_board_area, s, "height", height=-1)
    b.add_board_area(s, "height", height=3.4)
    b.add_board_area(s, "no_copper", bottom=True)
    b.add_board_area(s, "no_holes")
    b.add_board_area(s)
    assert len(b.board_areas) == 4 and b.board_areas[1]["bottom"]
    b.remove_board_area(3)
    p.undo()
    assert len(b.board_areas) == 4
    b.show_board_areas = False
    assert not b.show_board_areas
    p.export_board_outline(b, FOLDER+"area.dxf", layers=["RIM", "NOTCH", "DRILL", "LIMIT"], origin=(1, 2))
    p.export_board_outline(s, FOLDER+"path.dxf")
    p.export_board_outline(max(p.faces(normal="+Z"), key=lambda face: face.area), FOLDER+"face.dxf")
    refused(p.export_board_outline, b, FOLDER+"bad.dxf", layers=["A"]*4)
    path = FOLDER+"swap.emn"
    b.export_idf(path, thou=True)
    a = bl.new_assembly()
    c = a.insert_board(path, library=FOLDER+"swap.emp")
    assert c.board_parts[0]["at"] == (12, 8)
    first = c.board_part.features[0]
    assert [a["kind"] for a in first.board_areas] == ["height", "no_copper", "no_holes", "no_parts"]
    assert first.board_areas[0]["height"] == 3.4
    refused(first.export_idf, path)
    other = bl.new_part()
    changed = other.board(shape, 1.6, placements=[revision(15)], holes=[("H1", 6, 8, 2)])
    changed.export_idf(path)
    assert "J1 moved 3 mm" in c.changes(), c.changes()
    assert "Keep-outs or height limits changed" in c.reload()
    assert c.board_parts[0]["at"] == (15, 8)
    c.board_part.undo()
    assert c.board_parts[0]["at"] == (12, 8)
