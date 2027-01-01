"""Cut material follows the moving guide, with optional contact checks."""


def case_moving_cable():
    terminal = bl.new_part()
    terminal.box(6, 8, 10)
    terminal.connection_point((0, 0, 5), "-X", name="Socket", allowance=2)
    saved(terminal, "terminal.blpart")
    wall = bl.new_part()
    wall.box(2, 20, 10)
    saved(wall, "wall.blpart")
    part = bl.new_part()
    saved(part, "lead.blpart")
    a = bl.new_assembly()
    base = a.insert(terminal, fixed=True)
    lid = a.insert(terminal, at=(100, 0, 0))
    a.insert(wall, at=(45, 0, 0), fixed=True)
    lead = a.insert(part, fixed=True)
    for plane in ("Front", "Top"):
        a.mate("coincident", base.plane(plane), lid.plane(plane))
    slider = a.mate("distance", base.plane("Right"), lid.plane("Right"), 100)
    edit = a.edit_part(lead)
    run = edit.part.route((5, 0, 5), (lid, "Socket"), "UL 1007 24 AWG")
    run.set_cut(slack=0, start=3)
    edit.finish()
    study = a.motion_study("Cables", seconds=1, fps=4)
    study.motor(slider, keys=[(0, 100), (.5, 120), (1, 100)])
    refused(study.check_cables)
    assert study.run() == 5
    row, = study.check_cables()
    same(row["available"], 95)
    assert row["flexes"]
    assert row["least_slack"] == 2
    samples = row["samples"]
    same(samples[2]["slack"], -20)
    same(samples[2]["at"], (120, 0, 5))
    assert samples[2]["short"] and not samples[0]["short"] and not samples[-1]["short"]
    assert samples[2]["radius"] is None and not samples[2]["tight"]
    assert not samples[2]["clashes"]
    hit, = study.check_cables(clashes=True)
    assert len(hit["samples"][2]["clashes"]) == 1, hit
    assert "wall" in hit["samples"][2]["clashes"][0].lower()
    same(run.route_length, 95)
    same(run.cut_length, 100)
    same(lid.position, (100, 0, 0))
    slider.value = 130
    a.rebuild()
    assert study.out_of_date
    refused(study.check_cables)
