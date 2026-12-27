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


def three_pins():
    """An assembly with a red pin three times, one of them lying down, and a green block."""
    pin = bl.new_part()
    pin.cylinder(6, 30, on="Top")
    pin.color = (1, 0, 0)
    saved(pin, "pin.blpart")
    base = bl.new_part()
    base.box(80, 40, 5)
    base.color = (0, 0.5, 0)
    saved(base, "base.blpart")
    asm = bl.new_assembly()
    asm.insert(base).name = "Base"
    asm.insert(pin, at=(-20, 0, 5)).name = "Pin left"
    asm.insert(pin, at=(20, 0, 5)).name = "Pin right"
    lying = asm.insert(pin, at=(0, 0, 50))
    lying.name = "Pin lying"
    lying.rotate("Z", 90)
    saved(asm, "pins.blasm")
    return asm


def case_meshes_keep_to_a_tolerance():
    part = bl.new_part()
    part.cylinder(400, 5)
    sizes = {}
    for tolerance in (1, 0.01):
        part.export(FOLDER + "disc.stl", tolerance=tolerance)
        sizes[tolerance] = os.path.getsize(FOLDER + "disc.stl")
    assert sizes[0.01] > 5 * sizes[1], sizes
    for bad in (0, -1, NAN):
        refused(part.export, FOLDER + "disc.stl", tolerance=bad)


def middle(body):
    """Halfway between a body's flat ends."""
    flat = [f.center for f in body.faces(type="plane")]
    return tuple(sum(c[i] for c in flat) / len(flat) for i in range(3))


def case_copies_are_written_once():
    import json
    import re
    import struct
    import zipfile
    asm = three_pins()
    asm.export(FOLDER + "pins.glb")
    data = open(FOLDER + "pins.glb", "rb").read()
    gltf = json.loads(data[20:20 + struct.unpack("<I", data[12:16])[0]])
    assert len(gltf["meshes"]) == 2 and len(gltf["nodes"]) == 5, (gltf["meshes"], gltf["nodes"])
    assert {n["name"] for n in gltf["nodes"][1:]} == {"Base", "Pin left", "Pin right", "Pin lying"}
    assert "pin" in [m["name"] for m in gltf["meshes"]]
    asm.export(FOLDER + "pins.3mf")
    model = zipfile.ZipFile(FOLDER + "pins.3mf").read("3D/3dmodel.model").decode()
    assert len(re.findall("<object ", model)) == 2 and len(re.findall("<item ", model)) == 4, model[:2000]
    back = bl.open(FOLDER + "pins.3mf")
    assert sorted(b.name for b in back.bodies) == ["Base", "Pin left", "Pin lying", "Pin right"]
    spots = {b.name: middle(b) for b in back.bodies}
    same(spots["Pin left"], (-20, 15, 5), 0.01), same(spots["Pin right"], (20, 15, 5), 0.01)
    same(spots["Pin lying"], (-15, 0, 50), 0.01)
    assert {b.color for b in back.bodies if b.name != "Base"} == {"#ff0000"}, [b.color for b in back.bodies]


def case_a_step_assembly_keeps_its_parts():
    asm = three_pins()
    asm.export(FOLDER + "pins.step")
    one = bl.open(FOLDER + "pins.step")
    assert sorted(b.name for b in one.bodies) == ["Base", "Pin left", "Pin lying", "Pin right"]
    spots = {b.name: middle(b) for b in one.bodies}
    same(spots["Pin left"], (-20, 15, 5)), same(spots["Pin lying"], (-15, 0, 50))
    assert {b.color for b in one.bodies if b.name != "Base"} == {"#ff0000"}, [b.color for b in one.bodies]
    shutil.rmtree(FOLDER + "from step", ignore_errors=True)
    again = bl.import_assembly(FOLDER + "pins.step", FOLDER + "from step")
    assert len(again.components) == 4
    assert len([f for f in os.listdir(FOLDER + "from step") if f.endswith(".blpart")]) == 2
    same(sorted(c.position for c in again.components), sorted(c.position for c in asm.components))
    refused(bl.import_assembly, FOLDER + "pins.step", FOLDER + "from step")  # it is there
    asm.export(FOLDER + "pins.stl")
    refused(bl.import_assembly, FOLDER + "pins.stl")


def case_an_obj_keeps_its_colours():
    three_pins().export(FOLDER + "pins.obj")
    back = bl.open(FOLDER + "pins.obj")
    assert len(back.bodies) == 4
    assert sorted(b.color for b in back.bodies) == ["#008000"] + ["#ff0000"] * 3, [b.color for b in back.bodies]
    with open(FOLDER + "bare.obj", "w") as f:  # without its material file it still opens
        f.write("mtllib gone.mtl\nusemtl red\nv 0 0 0\nv 10 0 0\nv 0 10 0\nv 0 0 10\nf 1 3 2\nf 1 2 4\nf 2 3 4\nf 1 4 3\n")
    same(bl.open(FOLDER + "bare.obj").bodies[0].volume, 1000 / 6)


def loose_edges(part, quality):
    """Triangle edges of the part's STL file that no other triangle shares."""
    import struct
    part.export(FOLDER + "closed.stl", quality=quality)
    with open(FOLDER + "closed.stl", "rb") as f:
        data = f.read()
    seen = {}
    for i in range(struct.unpack_from("<I", data, 80)[0]):
        v = struct.unpack_from("<12f", data, 84 + 50 * i)
        corners = v[3:6], v[6:9], v[9:12]
        for a, b in zip(corners, corners[1:] + corners[:1]):
            seen[a, b] = seen.get((a, b), 0) + 1
    return sum(seen.get((b, a), 0) != n for (a, b), n in seen.items())


def rounded_plate():
    part, base = block(40, 30, 20)
    part.fillet(part.edges(parallel_to="Z"), 5)
    return part, part.faces(normal="+Z")[0]


def case_a_pushed_face_leaves_no_cracks():
    for edit in (lambda p, top: p.push_pull(top, 3), lambda p, top: p.move_faces(top, by=(0, 0, 3))):
        part, top = rounded_plate()
        edit(part, top)
        assert [loose_edges(part, q) for q in ("coarse", "normal", "fine")] == [0, 0, 0]


def case_the_whole_of_a_face_from_a_mesh_is_pushed():
    part, top = rounded_plate()
    part.hole(face=top, positions=[(-8, 0), (8, 0)], diameter=6)
    part.export(FOLDER + "plate.stl", quality="coarse")
    mesh = bl.open(FOLDER + "plate.stl")
    face = max(mesh.faces(normal="+Z"), key=lambda f: f.area)
    before, area = mesh.volume, face.area
    mesh.push_pull(face, 3)
    same((mesh.volume - before) / area, 3, 0.01)


def case_an_assembly_with_a_coloured_face_is_written_as_iges():
    part, base = block(10, 20, 30)
    part.set_appearance({"color": "#ff0000"}, base.end_cap)
    a = bl.new_assembly()
    a.insert(saved(part, "coloured.blpart"))
    a.insert(FOLDER + "coloured.blpart", at=(40, 0, 0))
    a.export(FOLDER + "coloured.igs")
    assert os.path.getsize(FOLDER + "coloured.igs") > 1000


def case_a_step_assembly_keeps_its_sub_assemblies():
    os.makedirs(FOLDER + "nested", exist_ok=True)
    f = FOLDER + "nested/"
    for name, sizes in (("plate", (60, 40, 5)), ("bolt", (5, 5, 20)), ("arm", (80, 10, 10))):
        part, _ = block(*sizes)
        part.save(f + name + ".blpart")
    grip = bl.new_assembly()
    grip.insert(f + "plate.blpart")
    grip.insert(f + "bolt.blpart", at=(10, 0, 5)).name = "Left bolt"
    grip.insert(f + "bolt.blpart", at=(-10, 0, 5))
    grip.save(f + "Gripper.blasm")
    whole = bl.new_assembly()
    whole.insert(f + "arm.blpart")
    whole.insert(f + "Gripper.blasm", at=(0, 0, 100)).name = "Gripper left"
    right = whole.insert(f + "Gripper.blasm", at=(0, 50, 100))
    right.name = "Gripper right"
    right.rotate((0, 0, 1), 90, about=(0, 50, 100))
    whole.save(f + "Robot.blasm")
    whole.export(f + "Robot.step")
    back = bl.import_assembly(f + "Robot.step")
    assert [c.name for c in back.components] == [c.name for c in whole.components]
    assert [os.path.splitext(c.path)[1] for c in back.components] == [".blpart", ".blasm", ".blasm"]
    assert back.components[1].path == back.components[2].path
    for one, two in zip(back.components, whole.components):
        for row, wanted in zip(one.matrix, two.matrix):
            same(row, wanted, 1e-6)
    same(back.mass_properties()["volume"], whole.mass_properties()["volume"], 1e-3)
    inner = bl.open(back.components[1].path)
    assert "Left bolt" in [c.name for c in inner.components]
    same([c.position for c in inner.components], [(0, 0, 0), (10, 0, 5), (-10, 0, 5)])


def case_a_tolerance_has_a_lower_limit():
    part = bl.new_part()
    part.cylinder(400, 5)
    assert "finest" in refused(part.export, FOLDER + "finer.stl", tolerance=1e-7)
    assert not os.path.exists(FOLDER + "finer.stl")
    part.export(FOLDER + "fine.stl", tolerance=0.002)


def case_a_damaged_file_is_not_opened_as_another_model():
    """Every entry of a file has a check sum. What is only a copy (the picture, stored results) is made again."""
    import zipfile
    part, base = block(120, 80, 15)
    part.save(FOLDER + "whole.blpart")
    a = bl.new_assembly()
    a.insert(FOLDER + "whole.blpart")
    a.save(FOLDER + "whole.blasm")
    drawing = bl.new_drawing()
    drawing.view(FOLDER + "whole.blpart", "Front", at=(100, 100))
    drawing.save(FOLDER + "whole.bldraw")

    def damaged(name, entry):
        """The file with one bit of `entry` changed, in the middle of it."""
        with zipfile.ZipFile(FOLDER + name) as file:
            entries = {n: file.read(n) for n in file.namelist()}
        path = FOLDER + "damaged-" + entry.replace(".", "-") + "-" + name
        with zipfile.ZipFile(path, "w") as file:
            for n, data in entries.items():
                file.writestr(n, data)
        data = entries[entry]
        raw = bytearray(open(path, "rb").read())
        if entry == "model.json":
            digits = [i for i in range(1, len(data) - 1) if data[i - 1:i + 2].isdigit()]
            at = raw.index(data) + digits[len(digits) // 2]
        else:
            at = raw.index(data) + len(data) // 2
        raw[at] ^= 1
        open(path, "wb").write(raw)
        return path

    for name in ("whole.blpart", "whole.blasm", "whole.bldraw"):
        assert "damaged" in refused(bl.open, damaged(name, "model.json"))
    with zipfile.ZipFile(FOLDER + "whole.blpart") as file:
        copies = [n for n in file.namelist() if n in ("thumb.png", "built.bin")]
    for entry in copies:
        same(bl.open(damaged("whole.blpart", entry)).volume, 144000)
    assert bl.open(damaged("whole.bldraw", "views.json"))


def stl_volume(path):
    import struct
    with open(path, "rb") as f:
        data = f.read()
    six = 0
    for i in range(struct.unpack_from("<I", data, 80)[0]):
        ax, ay, az, bx, by, bz, cx, cy, cz = struct.unpack_from("<9f", data, 96 + 50 * i)
        six += ax * (by * cz - bz * cy) - ay * (bx * cz - bz * cx) + az * (bx * cy - by * cx)
    return six / 6


def funnel(w, h, radius, z):
    """From a rectangle to a circle; the arcs of its round end."""
    part = bl.new_part()
    foot, end = part.sketch(), part.sketch(on=part.plane("Front", z))
    foot.rectangle((-w / 2, -h / 2), (w / 2, h / 2))
    end.circle((0, 0), radius)
    part.loft([foot, end])
    return part, [e for e in part.edges() if abs(e.start[2] - z) < 1e-6 and abs(e.end[2] - z) < 1e-6]


def case_a_rounded_transition_has_a_closed_mesh():
    for *size, radius in ((21, 28, 24, 31, 1), (36, 20, 24, 52, 1.5), (40, 30, 25, 55, 2)):
        part, rim = funnel(*size)
        part.fillet(rim[-1:], radius)
        for quality in ("normal", "fine"):
            assert not told(part.export, FOLDER + "told.stl", quality=quality)
            assert loose_edges(part, quality) == 0, (size, quality)
        same(stl_volume(FOLDER + "closed.stl") / part.volume, 1, 1e-3)


def case_edges_on_each_other_leave_no_gap_in_a_mesh():
    # The round runs into a pin at the corner.
    part, _ = block(60, 40, 20)
    part.cylinder(6, 40, at=(30, 20))
    part.fillet([part.edge_at((-1.5, 20, 0))], 3)
    assert loose_edges(part, "fine") == 0


def case_an_export_says_what_is_in_it():
    part = bl.new_part()
    part.box(20, 10, 5)
    brick = saved(part, "brick.blpart")
    a = bl.new_assembly()
    low, high, away = a.insert(brick), a.insert(brick, at=(0, 30, 0)), a.insert(brick, at=(0, 60, 0))
    away.hidden = True
    assert "exploded view" in refused(a.export, FOLDER + "apart.step", exploded=True)
    view = a.exploded_view([(high, "Y", 100)])
    view.add_step(low, "-Z", 40)
    for name in ("together.3mf", "together.step", "apart.3mf", "apart.step"):
        apart = name.startswith("apart")
        said = a.export(FOLDER + name, exploded=apart)
        assert (said["bodies"], said["shapes"], said["components"], said["hidden"], said["suppressed"]) == (2, 1, 2, 1, 0), said
        assert said["positions"] == ("exploded" if apart else "assembled") and ("triangles" in said) == name.endswith("3mf")
        same(bl.open(FOLDER + name).bounds, ((-10, -5, -40), (10, 135, 5)) if apart else ((-10, -5, 0), (10, 35, 5)), 1e-5)
    said = a.share(FOLDER + "view.blview")
    assert (said["bodies"], said["shapes"], said["hidden"]) == (2, 1, 1), said


def case_a_mesh_far_from_the_origin():
    part = bl.new_part()
    part.cylinder(1, 5, at=(9e5, 0))
    assert "seven digits" in told(part.export, FOLDER + "far.stl")
    assert not told(part.export, FOLDER + "far.3mf")
    said = part.export(FOLDER + "near.stl", at_origin=True)
    assert not told(part.export, FOLDER + "near.stl", at_origin=True)
    same(said["moved"], (-9e5, 0, -2.5), 0.51)
    same(bl.open(FOLDER + "near.stl").volume, part.volume, 0.05 * part.volume)
    said = part.export(FOLDER + "near.step", at_origin=True)
    box = bl.open(FOLDER + "near.step").bounds
    same([box[0][0] - said["moved"][0], box[1][0] - said["moved"][0]], [9e5 - 0.5, 9e5 + 0.5], 1e-3)
