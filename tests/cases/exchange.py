def volumes(part):
    return sorted(round(b.volume, 1) for b in part.bodies)


def touching():
    """Two boxes that share a face."""
    part, _ = block(20, 20, 20)
    part.box(20, 20, 20, at=(20, 0), merge=False)
    return part


def case_touching_solids_stay_apart():
    for kind in ("stl", "obj", "3mf", "iges", "step", "brep"):
        path = FOLDER + "touching." + kind
        touching().export(path)
        assert volumes(bl.open(path)) == [8000.0, 8000.0], (kind, volumes(bl.open(path)))
    # A pin with a head, seated in a plate with a hole for it.
    part = bl.new_part()
    part.box(20, 20, 5)
    part.cylinder(6, 5, cut=True)
    part.cylinder(6, 9, merge=False)
    path = FOLDER + "seated.iges"
    part.export(path)
    same(volumes(bl.open(path)), volumes(part), 0.1)


def case_the_colour_shown_is_the_colour_written():
    part, base = block(10, 10, 10)
    part.set_appearance({"color": "#ff0000"})
    for kind in ("3mf", "step", "iges"):
        path = FOLDER + "red." + kind
        part.export(path)
        again = bl.open(path)
        assert (again.bodies[0].color or again.color) == "#ff0000", kind


def case_every_copy_has_its_colour():
    part = bl.new_part()
    s = part.sketch("Front")
    line = s.line((-5, 0), (5, 0))
    s.arc((0, 0), line.end, line.start)
    part.extrude(s, 5)
    part.color = "#3070c0"
    path = saved(part, "half.blpart")
    a = bl.new_assembly()
    for k in range(3):
        a.insert(path, at=(30 * k, 0, 0))
    saved(a, "halves.blasm")
    a.export(FOLDER + "halves.iges")
    assert [b.color for b in bl.open(FOLDER + "halves.iges").bodies] == ["#3070c0"] * 3


def case_names_in_any_script():
    for name in ("Ø6 pin", "Räd", "歯車", "plain"):
        part, _ = block(10, 10, 10)
        part.bodies[0].name = name
        for kind in ("iges", "step"):
            part.export(FOLDER + "named." + kind)
            assert bl.open(FOLDER + "named." + kind).bodies[0].name == name, (kind, name)


def case_a_cut_off_mesh_is_refused():
    part = bl.new_part()
    part.cylinder(20, 30)
    part.export(FOLDER + "whole.stl")
    with open(FOLDER + "whole.stl", "rb") as f:
        data = f.read()
    with open(FOLDER + "cut.stl", "wb") as f:
        f.write(data[:-150])
    assert "not complete" in refused(bl.open, FOLDER + "cut.stl")
    with open(FOLDER + "longer.stl", "wb") as f:
        f.write(data + b"\0" * 7)
    same(bl.open(FOLDER + "longer.stl").volume, bl.open(FOLDER + "whole.stl").volume, 1e-6)


def case_up_is_up_in_glb():
    import json, struct
    part = bl.new_part()
    part.box(10, 100, 10)
    part.export(FOLDER + "post.glb")
    with open(FOLDER + "post.glb", "rb") as f:
        data = f.read()
    length = struct.unpack_from("<I", data, 12)[0]
    gltf = json.loads(data[20:20 + length])
    assert "rotation" not in gltf["nodes"][0]
    box = gltf["accessors"][0]
    same([b - a for a, b in zip(box["min"], box["max"])], [10, 100, 10], 1e-4)


def gerber(body):
    path = FOLDER + "board.gbr"
    with open(path, "w", encoding="utf-8-sig") as f:  # with a byte order mark
        f.write("%FSLAX34Y34*%\n%MOMM*%\n%ADD10C,0.1*%\nD10*\nG01*\n" + body + "M02*\n")
    part = bl.new_part()
    part.extrude(part.import_board(path), 1)
    return part.volume


def square(a, b):
    return "".join(f"X{x * 10000}Y{y * 10000}D0{op}*\n" for x, y, op in ((a, a, 2), (b, a, 1), (b, b, 1), (a, b, 1), (a, a, 1)))


def case_boards_are_repeated():
    same(gerber("%SRX3Y2I15.0J12.0*%\n" + square(0, 10) + "%SR*%\n"), 600, 1e-3)
    same(gerber("%SRX3Y1I15.0J0.0*%\n" + square(0, 10)), 300, 1e-3)
    same(gerber("%ABD12*%\n" + square(1, 2) + "%AB*%\n" + square(0, 10)), 100, 1e-3)
    assert "blocks" in refused(gerber, "%ABD12*%\n" + square(1, 2) + "%AB*%\n" + square(0, 10) + "D12*\nX0Y0D03*\n")


def case_the_tip_of_a_cone_has_no_curvature():
    part = bl.new_part()
    part.cone(16, 20)
    face, = [f for f in part.bodies[0].faces() if f.type == "cone"]
    slant = math.hypot(8, 20)
    refused(part.curvature, face, 0, slant)
    assert part.curvature_map(face, "mean")["mean"] < 0.2
    ball = bl.new_part()
    ball.sphere(20)
    found = ball.curvature_map(ball.bodies[0], "mean")
    same((found["min"], found["max"], found["mean"]), (0.1, 0.1, 0.1), 1e-6)


def case_an_axis_of_another_sketch_is_refused():
    part = bl.new_part()
    ring = part.sketch("Front")
    ring.line((0, 0), (0, 20), construction=True)
    ring.rectangle((5, 0), (8, 10))
    other = part.sketch("Front")
    line = other.line((20, 0), (20, 10))
    assert "another sketch" in refused(part.revolve, ring, line)
