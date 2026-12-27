def case_a_round_as_wide_as_the_wall_does_not_crash():
    part, _ = block()
    part.shell(part.faces(normal="+Z")[0], 2)
    rim = [e for e in part.edges() if abs(e.middle[2] - 20) < 1e-6 and (abs(abs(e.middle[0]) - 30) < 1e-6 or abs(abs(e.middle[1]) - 20) < 1e-6)]
    assert len(rim) == 4
    try:
        part.fillet(rim, 2)  # the library may take it or give up on it, by the system it runs on
        part.undo()
    except bl.Error:
        pass
    part.fillet(rim, 1)  # the program is in order still
    all_ok(part)


def case_drafting_half_a_split_face_does_not_crash():
    part = bl.new_part()
    s = part.sketch()
    s.rectangle((0, 0), (100, 60))
    base = part.extrude(s, 20)
    cut = part.sketch(on=base.end_cap)
    cut.line((50, 0), (50, 60))
    part.split_faces(base.end_cap, cut)
    try:
        part.draft(part.face_at((25, 30, 20)), part.faces(normal="-Y")[0], 3)
    except bl.Error:
        pass
    same(block()[0].volume, 48000)


def case_combining_a_body_twice_is_combining_it_once():
    part = bl.new_part()
    part.box(10, 10, 10)
    part.box(10, 10, 10, at=(5, 0), merge=False)
    part.box(3, 3, 3, at=(50, 0), merge=False)
    a, b, _ = part.bodies
    part.combine(a, [b, b], "add")
    same(sorted(x.volume for x in part.bodies), [27, 1500])


def case_subtracting_a_body_that_misses_is_refused():
    part = bl.new_part()
    part.box(10, 10, 10)
    part.box(10, 10, 10, at=(30, 0), merge=False)
    refused(part.combine, part.bodies[0], [part.bodies[1]], "subtract")
    assert len(part.bodies) == 2


def case_a_circular_pattern_turns_either_way():
    for angle in (90, -90):
        part = bl.new_part()
        base = part.cylinder(80, 5)
        pin = part.cylinder(4, 10, on=base.end_cap, at=(30, 0))
        part.circular_pattern(pin, "Z", 4, angle)
        ys = [f.center[1] for f in part.faces(type="plane", normal="+Z") if abs(f.center[2] - 15) < 1e-6]
        assert len(ys) == 4 and all(y * angle > -1e-6 for y in ys), ys
        refused(part.circular_pattern, pin, "Z", 4, 400)
        refused(part.circular_pattern, pin, "Z", 4, INF)
        refused(part.linear_pattern, pin, "X", 0, 3)


def case_empty_lists_are_not_everything():
    part, _ = block()
    refused(part.linear_pattern, [], "X", 80, 2)
    refused(part.circular_pattern, [], "Z", 2)
    refused(part.mirror, "Right", [])
    same(part.volume, 48000)


def case_sizes_that_make_no_sense_are_refused():
    part, base = block()
    s = part.sketch()
    s.rectangle_center((0, 0), 10, 10)
    refused(part.extrude, s, -5, depth2=10)
    refused(part.extrude, s, 10, depth2=-5)
    refused(part.extrude, s, 10, draft=NAN)
    refused(part.cut, s, mid_plane=True)
    corner = base.edges(parallel_to="Z")
    refused(part.chamfer, corner, 2, distance2=0)
    refused(part.chamfer, corner, 2, distance2=-5)
    refused(part.fillet, corner[0], 5, end_radius=0)
    refused(part.move, part.bodies[0], (1, 0, 0), angle=NAN)
    refused(part.draft_analysis, part.bodies[0], (NAN, 0, 1), 3)
    for density in (-5, 0, INF, NAN):
        refused(setattr, part, "material", ("Lead", density))
    same(part.volume, 48000)
    rod = bl.new_part()
    rod.cylinder(40, 20)
    refused(rod.fillet, rod.edges(type="circle")[0], 2, end_radius=6)


def case_joints_have_a_most_fingers():
    part = bl.new_part()
    part.box(40, 4, 20, on="Top", at=(0, 200), merge=False)
    part.box(4, 40, 20, on="Top", at=(18, 182), merge=False)
    refused(part.joint, part.bodies[0], part.bodies[1], fingers=2001)
    part.joint(part.bodies[0], part.bodies[1], fingers=5)
    all_ok(part)


def case_patterns_are_copied_four_deep():
    part, base = block(200, 200, 10)
    hole = part.cylinder(4, 20, at=(-90, -90), cut=True)
    each, whole = math.pi * 4 * 10, 200 * 200 * 10
    copied = hole
    for k, (axis, step) in enumerate((("X", 8), ("Y", 8), ("X", 40), ("Y", 40))):
        copied = part.linear_pattern([copied], axis, step, 2)
        same((whole - part.volume) / each, 2 ** (k + 1), 1e-6)
    all_ok(part)
    assert "Four" in refused(part.linear_pattern, [copied], "X", 80, 2)
    row, _ = block(200, 200, 10)
    row.hole(face=row.faces(normal="+Z")[0], positions=[(-90, -90)], kind="tapped", size="M6", name="Tapped")
    copied = row.linear_pattern([row.feature("Tapped")], "X", 12, 3)
    copied = row.mirror("Top", [row.mirror("Right", [copied])])
    all_ok(row)
    assert len(row.faces(type="cylinder")) == 12


def case_directions_along_one_line_are_told():
    part, base = block(200, 40, 10)
    hole = part.cylinder(4, 20, at=(-90, 0), cut=True)
    assert "one line" in told(part.linear_pattern, [hole], "X", 10, 3, direction2="X", spacing2=10, count2=3)
    part.undo()
    assert not told(part.linear_pattern, [hole], "X", 10, 3, direction2="X", spacing2=50, count2=3)
    part.undo()
    assert not told(part.linear_pattern, [hole], "X", 10, 3, direction2="Y", spacing2=10, count2=2)


def case_options_that_say_two_things_are_refused():
    part, base = block(60, 40, 10)
    top = base.end_cap
    circle = part.sketch(top)
    circle.circle((0, 0), 5)
    count = len(part.features)
    refused(part.cylinder, 5, 50, cut=True, merge=False)
    refused(part.extrude, circle, 5, cut=True, merge=False)
    assert "size or a diameter" in refused(part.hole, face=top, positions=[(0, 0)], size="M6", diameter=9)
    for name in ("two.stl", "two.3mf"):
        refused(part.export, FOLDER + name, quality="fine", tolerance=0.1)
        assert not os.path.exists(FOLDER + name)
    assert len(part.features) == count
    part.hole(face=top, positions=[(0, 0)], kind="counterbore", size="M6", diameter=6.2)
    assert "itself" in refused(part.combine, part.bodies[0], part.bodies[0])


def case_circles_beside_points_are_told():
    part, base = block(60, 40, 10)
    s = part.sketch(base.end_cap)
    s.point((-20, 0))
    s.circle((20, 0), 3)
    assert "circle is not drilled" in told(part.hole, sketch=s, diameter=4)
    both = part.sketch(base.end_cap)
    both.point((0, 10))
    both.circle((0, 10), 3)
    assert not told(part.hole, sketch=both, diameter=4)


def case_letters_are_put_on_a_face_whole():
    # Each adds or takes away its area times its height, also from below the face. The font has small rounds
    # instead of corners; where it is not installed, the nearest that is does.
    for words, height in (("N", 12), ("3", 10), ("WARNING!", 12), ("0123456789", 10)):
        volumes = []
        for how in ("alone", "through", "emboss", "engrave"):
            part, plate = (bl.new_part(), None) if how == "alone" else block(120, 30, 10)
            s = part.sketch(part.plane("Front", 9.5) if how == "through" else plate.end_cap if plate else "Front")
            s.text(words, at=(-40, -5), height=height, font="Calibri")
            before = part.volume
            if how in ("alone", "through"):
                part.extrude(s, 1.5 if how == "through" else 1)
            else:
                getattr(part, how)(s, plate.end_cap, 1)
            volumes.append(abs(part.volume - before))
        for volume in volumes[1:]:
            same(volume, volumes[0], 1e-3 * volumes[0])


def case_an_engraving_half_off_the_face_cuts_its_half():
    part, plate = block(40, 30, 10)
    s = part.sketch(plate.end_cap)
    s.rectangle((10, -5), (30, 5))
    part.engrave(s, plate.end_cap, 1)
    same(part.volume, 12000 - 100, 1e-6)
    s = part.sketch(plate.end_cap)
    s.rectangle((-35, -5), (-25, 5))
    refused(part.emboss, s, plate.end_cap, 1)


def raised(words, font, height=20):
    """A plate with raised letters, and the edges round their top."""
    part, plate = block(60, 40, 10)
    s = part.sketch(plate.end_cap)
    s.text(words, at=(-20, -10), height=height, font=font)
    part.extrude(s, 3)
    return part, [e for e in part.edges() if abs(e.start[2] - 13) < 1e-6 and abs(e.end[2] - 13) < 1e-6]


def case_rounds_on_letters_do_not_take_minutes():
    # The rounds of some letters come to a point where they turn back; they were cut into thousands of pieces there.
    import time
    for letter, font in (("5", "Calibri"), ("N", "Segoe UI"), ("V", "Candara")):
        part, top = raised(letter, font)
        before, start = part.volume, time.monotonic()
        try:
            part.fillet(top, 0.3)
            assert part.volume < before
        except bl.Error:
            same(part.volume, before)
        assert time.monotonic() - start < 30, letter


def open_edges(part):
    """How many edges of the part's triangles have none beside them, and the volume within."""
    import struct
    part.export(FOLDER + "whole.stl", quality="fine")
    with open(FOLDER + "whole.stl", "rb") as file:
        data = file.read()
    edges, volume = {}, 0
    for i in range(struct.unpack_from("<I", data, 80)[0]):
        v = struct.unpack_from("<9f", data, 96 + 50 * i)
        a, b, c = v[:3], v[3:6], v[6:]
        volume += (a[0] * (b[1] * c[2] - b[2] * c[1]) - a[1] * (b[0] * c[2] - b[2] * c[0]) + a[2] * (b[0] * c[1] - b[1] * c[0])) / 6
        for p, q in ((a, b), (b, c), (c, a)):
            edges[p, q] = edges.get((p, q), 0) + 1
            edges[q, p] = edges.get((q, p), 0) - 1
    return sum(k > 0 for k in edges.values()), volume


def case_rounding_all_edges_at_a_point_does_not_crash():
    # The hole goes through the very point of the cone. It must stay refused however often it is tried.
    for _ in range(3):
        part = bl.new_part()
        part.cone(28, 32)
        part.torus(22, 9)
        part.cylinder(10, 60, at=(-5, 0), cut=True)
        before = part.volume
        try:
            part.fillet(part.edges(), 0.5)
            assert open_edges(part)[0] == 0
        except bl.Error:
            same(part.volume, before)


def case_a_round_does_not_depend_on_what_is_picked_first():
    notch, boss = (13.4535, -11.1792, 0), (18.5132, -39.4, 0)
    lost = []
    for order in ((boss, notch), (notch, boss)):
        part = bl.new_part()
        part.box(34, 62, 14)
        part.cylinder(18, 17, at=(22, -14), cut=True)
        part.cylinder(23, 18, at=(17, -28))
        before = part.volume
        part.fillet([part.edge_at(p) for p in order], 0.5)
        lost.append(before - part.volume)
        same(lost[-1], (1 - math.pi / 4) * 0.25 * 66.5, 0.1)  # with the edges that go on smoothly
        assert open_edges(part)[0] == 0
    same(lost[0], lost[1], 1e-3)


def case_a_round_that_cannot_be_made_is_refused_soon():
    # Smaller rounds are tried to say what works. A hundredth of the size asked for took minutes here.
    import time
    part = bl.new_part()
    s = part.sketch()
    s.spline([(10, 0), (15.5, 8), (7.5, 18.5), (24.5, 31.5), (10.5, 41)])
    s.polyline([(10.5, 41), (0, 41), (0, 0), (10, 0)])
    part.revolve(s, "Y")
    part.cylinder(9, 60, on="Right", at=(18, 0), cut=True)
    ends = [e for e in part.edges(type="spline") if sorted((round(e.start[1], 1), round(e.end[1], 1))) == [1.5, 4.3]]
    edge = max(ends, key=lambda e: e.length)
    for make, size in ((part.fillet, 1), (part.chamfer, 1), (part.fillet, 0.1)):
        start = time.monotonic()
        before = part.volume
        try:
            make(edge, size)
            assert part.volume != before
            part.undo()
        except bl.Error:
            same(part.volume, before)
        assert time.monotonic() - start < 15, size


def case_rounded_letters_are_whole_or_refused():
    # A round along an outline takes away 0.2146 r r of its length. Some letters came out with spikes or holes.
    for letter, font in (("v", "Impact"), ("x", "Segoe UI"), ("y", "Candara"), ("b", "Verdana"), ("3", "Arial"), ("6", "Calibri"),
                         ("0", "Tahoma"), ("j", "Comic Sans MS")):
        part, top = raised(letter, font)
        _, before = open_edges(part)
        right = (1 - math.pi / 4) * 0.09 * sum(e.length for e in top)
        try:
            part.fillet(top, 0.3)
        except bl.Error:
            continue
        gaps, after = open_edges(part)
        assert gaps == 0, (letter, font)
        same(before - after, right, 0.5 * right)


def case_the_size_said_to_work_works():
    import re
    part, _ = block(20, 20, 3.4567)
    part.cylinder(7.123, 10, at=(6.21, 0), cut=True)
    said = 0
    for make, edges, size in ((part.fillet, part.edges(normal="+Z"), 5), (part.fillet, part.edges(), 3), (part.chamfer, part.edges(), 3)):
        found = re.search(r"Up to ([0-9.]+) mm works", refused(make, edges, size))
        if found:
            make(edges, float(found[1]))
            part.undo()
            said += 1
    assert said


def case_older_files_keep_the_walls_of_their_letters():
    # Their outlines were divided at corners only, and faces and edges are found again by their names and order: they
    # keep the walls they had.
    import json, zipfile

    def older(part, name):
        part.save(FOLDER + name)
        with zipfile.ZipFile(FOLDER + name) as file:
            model = json.loads(file.read("model.json"))
        found = 0

        def strip(x):
            nonlocal found
            if isinstance(x, dict):
                found += x.pop("walls", None) is not None
                x = list(x.values())
            for y in x if isinstance(x, list) else ():
                strip(y)

        strip(model)
        assert found
        with zipfile.ZipFile(FOLDER + "older-" + name, "w") as file:
            file.writestr("manifest.json", zipfile.ZipFile(FOLDER + name).read("manifest.json"))
            file.writestr("model.json", json.dumps(model))
        return bl.open(FOLDER + "older-" + name)

    part, _ = raised("2", "Calibri")
    plain = older(part, "plain.blpart")
    assert len(plain.faces()) <= len(part.faces())
    same(plain.volume, part.volume, 1e-3)
    assert len(older(plain, "twice.blpart").faces()) == len(plain.faces())
    upright = [e for e in part.edges() if {round(e.start[2], 4), round(e.end[2], 4)} == {10.0, 13.0}]
    for edge in upright:
        try:
            part.fillet([edge], 0.3)
            break
        except bl.Error:
            pass
    old = older(part, "rounded.blpart")
    assert len(old.faces()) <= len(part.faces())
    same(old.volume, part.volume, 1e-3)
    again = older(old, "again.blpart")
    assert len(again.faces()) == len(old.faces())
    old.save(FOLDER + "kept.blpart")
    assert len(bl.open(FOLDER + "kept.blpart").faces()) == len(old.faces())


def case_an_opening_moved_out_of_its_outline_is_told():
    part = bl.new_part()
    outline = part.sketch()
    box = outline.rectangle_center((0, 0), 80, 30)
    outline.fix(outline.circle((30, 0), 5))
    width = outline.dimension(box.width, 80)
    plate = part.extrude(outline, 4, name="Plate")
    width.value = 78
    assert plate.state == "ok"
    for value in (64, 40):  # across the edge, then all of it outside
        width.value = 78
        width.value = value
        assert plate.state == "warning" and "outside its outline" in plate.message, (value, plate.message)
    part.undo()
    assert plate.state == "ok" and len(part.bodies) == 1
