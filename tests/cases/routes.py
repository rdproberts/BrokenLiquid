w = "UL 1007 24 AWG"


def case_route_branches():
    p = bl.new_part()
    run = p.route((0, 0, 0), (200, 0, 0), [w, w], bend_radius=8, smooth=False)
    ids = [a["id"] for a in run.wire_paths]
    run.route_branch(0, .5, 0, (145, 75, 0))
    assert [s["wires"] for s in run.route_segments] == [[0, 1], [1], [0]]
    assert run.route_nodes[2]["kind"] == "junction"
    run.slide_junction(2, 0, .2)
    same(run.route_nodes[2]["point"][0], 80)
    p.undo()
    same(run.route_nodes[2]["point"][0], 100)
    refused(run.route_splice, 0, .5, "Crimp", 120)
    refused(run.route_branch, 0, .25, 8, (30, 40, 0))
    assert len(run.route_nodes) == 4
    run.route_splice(0, .5, "Crimp", 12)
    assert len(run.wire_paths) == 4
    refused(run.add_route_wire, w, 0, 1)
    assert len(run.wire_paths) == 4
    run.remove_splice(4)
    assert [a["id"] for a in run.wire_paths] == ids
    run.add_route_wire(w, 0, 1)
    assert run.wire_paths[2]["segments"] == [0, 1]
    run.separate_run(0, 2, (50, 18, 0))
    assert run.wire_paths[2]["segments"] == [3, 1]
    run.join_runs(0, 3)
    assert run.wire_paths[2]["segments"] == [0, 1]
    run.change_route_wire(2, "YSLY-OZ 2 x 0.5 mm²")
    assert run.route_segments[1]["diameter"] > 4.8
    run.route_junction(1, .5)
    assert len(run.route_segments) == 4


    check_auto_route()


def check_auto_route():
    p = bl.new_part()
    a, b = (0, 0, 0), (200, 0, 0)
    clip = p.clip_point((100, 0, 0), "X")
    run = p.route(a, b, [w, w], smooth=False, bend_radius=8)
    paths = [(a, (100, 50, 0), 8), ((100, 50, 0), b, 8)]
    keep = p.route_along(paths, preview=True)
    assert len(keep["notes"]) == 2 and not keep["wires"][0]["paths"]
    test = p.route_along(paths, slack=3, preview=True, replace_manual=True)
    same(run.route_length, 200)
    assert test["wires"][0]["length"] > 210
    assert test["wires"][1]["cut_length"] > test["wires"][1]["length"] * 1.02
    assert test == p.route_along(paths, replace_manual=True)
    assert len(run.route_segments) == 1 and test["diameters"]["2"] > 2
    p.undo()
    same(run.route_length, 200)
    p.redo()
    assert p.route_along(preview=True) == test
    locked = p.route_along(rules={1: "locked"})
    failed = refused(p.route_along, [(a, b, 10)])
    assert "lock" in failed.lower(), failed
    assert p.route_along(preview=True) == locked
    path = saved(p, "prepared.blpart")
    p.close()
    p = bl.open(path)
    assert p.route_along(preview=True) == locked
    clip, run = p.features
    clip_paths = [(a, clip, 8), (clip, b, 8)]
    straight = p.route_along(clip_paths, rules={1: "normal"})
    assert straight["wires"][0]["paths"] == ["1", "2"]
    assert run.route_nodes[-1]["kind"] == "clip"
    same(run.route_length, 200)
    assert "No path" in refused(p.route_along, [(a, b, .01)])
    assert p.route_along(preview=True) == straight
    p.route_along(clip_paths + paths)
    clip.suppressed = True
    assert "clip" in run.message.lower(), run.message
    moved = p.route_along()
    assert "clip" in moved["notes"][0] and moved["wires"][0]["paths"] == ["3", "4"]
    assert run.route_length > 210
    clip.suppressed = False
    sketch = p.sketch()
    line = sketch.line((0, 0), (200, 0))
    by_line = p.route_along([dict(line=line, diameter=5)])
    assert by_line["wires"][0]["paths"] == ["1"]
    by_sketch = p.route_along([dict(sketch=sketch, diameter=5, name="Guide")])
    assert by_sketch["wires"][0]["paths"][0].startswith("Guide/")
    assert p.route_along(wires=[0], preview=True)["notes"]
    all_ok(p)


def case_a_wire_without_room():
    # The thick one stays where it is. The other two need not wait for it.
    p = bl.new_part()
    run = p.route((0, 0, 0), (200, 0, 0), [w, "YSLY-OZ 2 x 0.5 mm²", w], smooth=False, bend_radius=9)
    round_about = [((0, 0, 0), (100, 50, 0), 4), ((100, 50, 0), (200, 0, 0), 4)]
    said = p.route_along(round_about, replace_manual=True)
    assert "No path fits" in said["notes"][0] and "existing path" in said["notes"][0], said
    assert [bool(w["paths"]) for w in said["wires"]] == [True, False, True]
    same(said["wires"][1]["length"], 200, within=5)
    same(said["diameters"]["1"], 2.8)
    assert p.route_along()["wires"] == said["wires"]
    shared = next(i for i, s in enumerate(run.route_segments) if s["wires"] == [0, 2])
    run.route_branch(shared, .3, 0, (120, 120, 0))
    # A run with a branch pulled out by hand stays so until somebody says otherwise.
    by_hand = p.route_along(preview=True)["wires"]
    higher = [((0, 0, 0), (100, 70, 0), 4), ((100, 70, 0), (200, 0, 0), 4)]
    assert p.route_along(higher)["wires"] == by_hand
    assert not any(w["paths"] for w in by_hand)
    moved = p.route_along(higher, replace_manual=True)["wires"]
    assert [bool(w["paths"]) for w in moved] == [True, False, True]
    assert moved[2]["length"] > by_hand[2]["length"] + 10
    all_ok(p)


def case_wire_cuts():
    project = bl.new_electrical()
    project.set_cut_defaults(slack=10, step="0.25 in")
    part = bl.new_part("in")
    a = part.connection_point((0, 0, 0), "X", allowance="0.25 in")
    run = part.route(a, (101.6, 0, 0), [w, w])
    same(run.length, 203.2)
    assert run.tightest is None
    project.apply_cut_defaults(part)
    assert project.cuts_current(part)
    same(run.cut_length, 2 * 120.65)
    part.set_cut_defaults(slack=0)
    same(run.cut_length, 2 * 107.95)
    run.set_cut(1, start=0, end=2, step=.1)
    same(run.cuts[1]["cut_length"], 103.6)
    refused(run.set_cut, step=0)
    refused(run.set_cut, end=-1)
    refused(run.set_cut, wire=2, moving=True)
    refused(project.set_cut_defaults, slack=-5)
    part.undo()
    same(run.cut_length, 2 * 107.95)
    part.set_cut_defaults(slack=None)
    same(run.cut_length, 2 * 120.65)
    project.set_cut_defaults(slack=5)
    assert not project.cuts_current(part)
    project.apply_cut_defaults(part)
    same(run.cut_length, 2 * 114.3)
    cable = part.route((0, 30, 0), (200, 30, 0), "YSLY-OZ 2 x 0.5 mm²")
    same(cable.cuts[0]["required"], 28.8)
    cable.set_cut(moving=True)
    same(cable.cuts[0]["required"], 72)
    assert not cable.cuts[0]["tight"]


def case_route_edit():
    p = bl.new_part()
    a = p.connection_point((0, 0, 0), "X", last=(0, 0, -2), per_row=2)
    b = p.connection_point((100, 0, -2), "-X")
    c = p.clip_point((50, 10, -2), "X")
    lead = p.route((a, 2), b, w, colour="GNYE")
    assert lead.name == "Route1" and lead.type == "route"
    same(lead.route_length, 100)
    same(p.volume, 49 * math.pi)
    assert lead.route_wires == [w] and not lead.route_stale
    p.route((a, "2"), b, w, through=[c], replace=lead)
    assert lead.route_length > 100
    p.undo()
    same(lead.route_length, 100)
    refused(p.route, (a, 7), b, w)
    refused(p.route, (a, 2), b, "No such wire")
    refused(p.route, (a, 2), b, w, bend_radius=-1, replace=lead)
    refused(p.route, (a, 2), b, w, through=[a])
    assert len(p.bodies) == 1 and len(p.features) == 4
    same(lead.route_length, 100)


def case_bundled():
    p = bl.new_part()
    a, b = (0, 0, 0), (100, 0, 0)
    pair = p.route(a, b, [w, w])
    same(p.volume, 196 * math.pi)
    p.route(a, b, [w, w], individual=True, replace=pair)
    assert len(p.bodies) == 2
    same(p.volume, 98 * math.pi)
    p.route(a, b, "YSLY-OZ 2 x 0.5 mm²", replace=pair)
    same(p.volume, 576 * math.pi)
    p.route(a, b, w, through=[(50, 10, 0)], smooth=False, bend_radius="5 mm", replace=pair)
    assert pair.route_length > 100


def case_route_in_context():
    import tempfile
    from pathlib import Path
    folder = Path(tempfile.mkdtemp(dir=FOLDER))
    p = bl.new_part()
    p.box(2, 2, 2)
    p.connection_point((0, 0, 0), 'X', name="A")
    p.connection_point((0, 0, 0), '-X', name="B")
    p.clip_point((0, 0, 0), 'X', name="C")
    p.save(str(folder/'connector.blpart'))
    h = bl.new_part()
    h.save(str(folder/'wire.blpart'))
    a = bl.new_assembly()
    start = a.insert(p, at=(10, 0, 0), fixed=True)
    end = a.insert(p, at=(110, 0, 0), fixed=False)
    middle = a.insert(p, at=(60, 0, 0), fixed=True)
    own = a.insert(h, at=(5, 0, 0), fixed=True)
    editor = a.edit_part(own)
    lead = editor.part.route((start, "A", 1), (end, "B"), wire=w, through=[(middle, "C")])
    same(lead.route_length, 100)
    assert len(h.external_references) == 3
    editor.finish()
    end.position = (130, 0, 0)
    a.rebuild()
    same(lead.route_length, 120)
    h.save()
    a.close()
    h.close()
    h = bl.open(str(folder/'wire.blpart'))
    same(h.features[-1].route_length, 120)
    same(h.bodies[-1].bounds[0][0], 5)
    assert len(h.external_references) == 3


def case_follow_lid():
    plug = bl.new_part()
    plug.box(4, 4, 4)
    plug.connection_point((0, 0, 0), "-X", name="Plug")
    saved(plug, "plug.blpart")
    harness = bl.new_part()
    saved(harness, "loom.blpart")
    a = bl.new_assembly()
    base = a.insert(plug, fixed=True)
    lid = a.insert(plug, at=(100, 0, 0))
    own = a.insert(harness, fixed=True)
    a.mate("coincident", base.plane("Front"), lid.plane("Front"))
    a.mate("coincident", base.plane("Top"), lid.plane("Top"))
    lift = a.mate("distance", base.plane("Right"), lid.plane("Right"), 100)
    editor = a.edit_part(own)
    lead = editor.part.route((0, 0, 0), (lid, "Plug"), w)
    editor.finish()
    lift.value = 130
    a.rebuild()
    same(lead.route_length, 130)
    harness.freeze_all_references()
    lift.value = 150
    a.rebuild()
    same(lead.route_length, 130)
    harness.freeze_all_references(False)
    a.rebuild()
    same(lead.route_length, 150)
    lid.delete()
    a.rebuild()
    same(lead.route_length, 150)
    assert "Plug" in harness.external_references[0]["state"], harness.external_references
    assert lead.state == "warning", lead.state
    a.undo()
    a.rebuild()
    assert lead.state == "ok", lead.message
    same(lead.route_length, 150)
    study = a.motion_study("lid", seconds=1, fps=4)
    study.motor(lift, start=150, speed=20)
    assert study.run() == 5, study.stopped
    same(study.values(lid, "x")[-1], 170, 1e-4)
    same(lead.route_length, 150)


def case_inner_clip_and_wall():
    block = bl.new_part()
    block.box(4, 8, 8)
    block.clip_point((0, 0, 4), "X", name="Guide")
    block.reference_point((0, 0, 4), name="Centre")
    saved(block, "holder.blpart")
    rail = bl.new_assembly()
    rail.insert(block, at=(20, 0, 0), fixed=True)
    rail.insert(block, at=(40, 0, 0), fixed=True)
    saved(rail, "rail.blasm")
    harness = bl.new_part()
    saved(harness, "cable.blpart")
    a = bl.new_assembly()
    holder = a.insert(rail, at=(10, 0, 0), fixed=True)
    own = a.insert(harness, fixed=True)
    clip, wall = holder.components
    clip_name = clip.name
    editor = a.edit_part(own)
    lead = editor.part.route((0, 0, 4), (100, 0, 4), w, through=[(clip, "Guide")])
    editor.finish()
    a.rebuild()
    same(lead.route_length, 100)
    assert len(harness.external_references[0]["path"]) == 2
    hits = a.interference(harnesses_only=True)
    assert len(hits) == 1 and wall.name in str(hits[0]), hits
    copy = a.insert(block, at=(50, 0, 0))
    assert len(a.interferences()) > len(a.interferences(harnesses_only=True)) == 2
    copy.position = (90, 0, 0)
    a.mate("coincident", clip.reference_point("Centre"), copy.reference_point("Centre"))
    same(copy.position, clip.position, 1e-4)
    holder.delete()
    a.rebuild()
    assert "Guide" in lead.message and clip_name in lead.message, lead.message
    a.undo()
    a.rebuild()
    assert lead.state == "ok", lead.message


def case_inner_frame():
    import json
    import zipfile
    p = bl.new_part()
    p.box(2, 2, 2)
    p.coordinate_system(p.reference_point((0, 0, 0)), name="Mount")
    saved(p, "fitting.blpart")
    rail = bl.new_assembly()
    rail.insert(p, fixed=True)
    rail.insert(p, at=(20, 0, 0))
    saved(rail, "rail.blasm")
    a = bl.new_assembly()
    movable = a.insert(rail, at=(10, 0, 0), fixed=True)
    movable.flexible = True
    stop = a.insert(p, at=(60, 0, 0), fixed=True)
    target = movable.components[1]
    a.mate("coincident", target.coordinate_system("Mount"), stop.coordinate_system("Mount"))
    same(target.position, stop.position, 1e-4)
    path = saved(a, "travel.blasm")
    a.close()
    reopened = bl.open(path)
    same(reopened.components[0].components[1].position, (60, 0, 0), 1e-4)
    assert reopened.mates[0].state == "ok", reopened.mates[0].message
    with zipfile.ZipFile(path) as archive:
        side = json.loads(archive.read("model.json"))["mates"][0]
        assert "inside" in str(side), side


def case_rail_moves_with_nested_clip():
    clip = bl.new_part()
    clip.box(4, 4, 4)
    clip.clip_point((0, 0, 2), "X", name="Support")
    saved(clip, "inner-clip.blpart")
    rail = bl.new_assembly()
    rail.insert(clip, at=(10, 0, 0), fixed=True)
    saved(rail, "inner-rail.blasm")
    frame = bl.new_assembly()
    frame.insert(rail, at=(10, 0, 0), fixed=True)
    saved(frame, "inner-frame.blasm")
    h = bl.new_part()
    saved(h, "inner-wire.blpart")
    a = bl.new_assembly()
    holder = a.insert(frame, at=(30, 0, 0), fixed=False)
    inner = holder.components[0].components[0]
    same(inner.position, (50, 0, 0))
    editor = a.edit_part(a.insert(h, fixed=True))
    cable = editor.part.route((0, 0, 2), (100, 0, 2), w, through=[(inner, "Support")])
    editor.finish()
    a.rebuild()
    assert len(h.external_references[0]["path"]) == 3
    same(cable.route_length, 100)
    holder.position = (30, 12, 0)
    a.rebuild()
    assert cable.route_length > 100
    assert not a.interference(harnesses_only=True)
    h.save()
    a.close()
    h.close()
    alone = bl.open(FOLDER + "inner-wire.blpart")
    assert alone.features[-1].route_length > 100


def case_swap_plug():
    def connector(file, pin, x):
        p = bl.new_part()
        p.box(4, 4, 4)
        p.connection_point((x, 0, 2), "-X", pins=[dict(number=pin, name="Return")], name="Plug")
        saved(p, file)
        return p

    first = connector("socket.blpart", "1", 0)
    second = connector("new-socket.blpart", "7", -5)
    h = bl.new_part()
    saved(h, "lead.blpart")
    a = bl.new_assembly()
    lid = a.insert(first, at=(100, 0, 0), fixed=True)
    editor = a.edit_part(a.insert(h, fixed=True))
    lead = editor.part.route((0, 0, 2), (lid, "Plug"), w)
    editor.finish()
    a.rebuild()
    same(lead.route_length, 100)
    refused(lid.replace_connector, h)
    matches = lid.replace_connector(second)
    assert len(matches) == 1 and "Return" in matches[0] and "7" in matches[0], matches
    same(lead.route_length, 95)
    a.undo()
    same(lead.route_length, 100)
    a.redo()
    same(lead.route_length, 95)
