def case_hand_routing():
    b = bl.new_board()
    page = b.page(1)
    r = page.place("resistor", at=(40, 60))
    page.label("GND", at=r.pins["1"])
    page.label("LIVE", at=r.pins["2"])
    b.rules.set({"track_width": 0.3}, net_class="signal")
    first, last = b.track("GND", [(0, 0), (10, 4)], style="45")
    assert first.width == 0.3 and first.end == (6, 0) and last.start == first.end
    b.undo()
    assert not b.tracks
    b.redo()
    assert len(b.tracks) == 2
    b.track("GND", [(0, 0), (10, 4)], style="rounded", diagonal_first=True, replace=True)
    assert len(b.tracks) == 3 and sum(bool(t.over) for t in b.tracks) == 1
    b.undo()
    assert len(b.tracks) == 2
    first.drag((6, 0), (5, 0))
    assert first.end == last.start == (5, 0)
    refused(last.change, layer="bottom-copper")
    last.change(width=0.4)
    assert last.width == 0.4
    v = b.via("GND", (10, 4))
    v.move_to((10, 6))
    assert last.end == v.at == (10, 6)
    wall, = b.track("LIVE", [(12, -5), (12, 10)])
    refused(b.track, "GND", [(10, 6), (15, 6)])
    refused(b.via, "GND", (12, 3))
    short, = b.track("GND", [(10, 6), (15, 6)], stop=True)
    same(short.end, (11.5, 6))
    bad = b.via("GND", (12, 3), check=False)
    assert bad.rule_override
    b.undo()
    first.delete_run(whole=True)
    assert b.tracks == [wall] and not b.vias
    b.undo()
    assert len(b.tracks) == 4 and len(b.vias) == 1
    detour = b.track("LIVE", [(12, 1), (15, 3), (12, 5)], replace=True)
    assert len(detour) == 2
    assert wall.end == (12, 1)
    assert any(t.start == (12, 5) and t.end == (12, 10) for t in b.tracks)
    assert len(b.tracks) == 7
    b.undo()
    assert wall.end == (12, 10) and len(b.tracks) == 4
