def case_a_round_as_wide_as_the_wall_does_not_crash():
    part, _ = block()
    part.shell(part.faces(normal="+Z")[0], 2)
    rim = [e for e in part.edges() if abs(e.middle[2] - 20) < 1e-6 and (abs(abs(e.middle[0]) - 30) < 1e-6 or abs(abs(e.middle[1]) - 20) < 1e-6)]
    assert len(rim) == 4
    try:
        part.fillet(rim, 2)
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
