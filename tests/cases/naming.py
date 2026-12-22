def case_flat_ends_of_revolved_and_mirrored_bodies_face_out():
    part = bl.new_part()
    s = part.sketch(on="Right")
    s.rectangle((-10, 0), (0, 15))  # sketch x is -Z
    axis = s.line((-20, 0), (20, 0), construction=True)
    part.revolve(s, axis)
    same(part.volume, math.pi * 225 * 10, 1e-3)
    for sign in ("+Z", "-Z"):
        face, = part.faces(type="plane", normal=sign)
        before = part.volume
        on = part.sketch(on=face)
        on.circle((0, 0), 3)
        part.extrude(on, 1)
        same(part.volume - before, math.pi * 9, 1e-3)
    other = bl.new_part()
    other.box(10, 10, 10, at=(20, 0))
    other.mirror("Right")
    for face in other.faces(normal="-X"):
        assert face.normal[0] < 0
    before = other.volume
    s = other.sketch(on=min(other.faces(), key=lambda f: f.center[0]))
    s.circle(s.origin, 2)
    other.extrude(s, 3)
    same(min(b.bounds[0][0] for b in other.bodies), -28)


def strips():
    part = bl.new_part()
    s = part.sketch()
    s.rectangle((0, 0), (100, 60))
    base = part.extrude(s, 20)
    cuts = part.sketch(on=base.end_cap)
    for x in (40, 70):
        cuts.line((x, 0), (x, 60))
    return part, base, cuts


def case_split_regions_keep_who_they_are():
    part, base, cuts = strips()
    part.split_faces(base.end_cap, cuts)
    dome = part.dome(part.face_at((55, 30, 20)), 5)

    def reach():
        xs = [e.start[0] for f in dome.faces() for e in f.edges()]
        return min(xs), max(xs)

    same(reach(), (40, 70))
    for x in (20, 90, 10):
        cuts.line((x, 0), (x, 60))
        same(reach(), (40, 70))
    again = bl.open(saved(part, "strips.blpart"))  # and when the file is opened again
    dome = again.features[-1]
    same(reach(), (40, 70))
    all_ok(again)


def case_split_pieces_keep_who_they_are():
    part = bl.new_part()
    part.box(100, 60, 20, at=(50, 30))
    cuts = part.sketch()
    for x in (40, 70):
        cuts.line((x, -5), (x, 65))
    part.split_body(part.bodies[0], cuts)
    piece = next(b for b in part.bodies if abs(b.bounds[0][0] - 40) < 1e-6)
    piece.name = "Middle"
    part.move(piece, (0, 0, 50))
    for x in (20, 85):
        cuts.line((x, -5), (x, 65))
        middle = next(b for b in part.bodies if b.name == "Middle")
        same((middle.bounds[0][0], middle.bounds[1][0], middle.bounds[0][2]), (40, 70, 50))
    assert len(part.bodies) == 5
    all_ok(part)


def case_a_trim_keeps_the_piece_it_kept():
    part = bl.new_part()
    s = part.sketch()
    s.rectangle((-50, -30), (50, 30))
    part.planar_surface(s)
    cutter = part.sketch()
    line = cutter.line((-50, 0), (-1, 0), construction=True)
    cutter.fix(line.start)
    cutter.horizontal(line)
    cutter.circle(line.end, 10)
    away = cutter.dimension(line, 49)
    part.trim_surface(part.bodies[0], cutter, [2])
    for distance in (49, 51, 60, 45):
        away.value = distance
        same(part.bodies[0].area, 6000 - 100 * math.pi, 1e-3)


def case_a_plane_on_a_lost_face_says_so():
    part, base = block()
    step = part.box(20, 20, 11.5, on=base.end_cap)
    top = part.face_at((0, 0, 31.5))
    plane = part.plane(top, 0)
    step.suppressed = True
    assert plane.state != "ok", (plane.state, plane.message)


def case_new_features_on_divided_faces_are_not_warned_of():
    part, base, cuts = strips()
    part.cut(cuts_through(part), 5, reverse=True)
    hole = part.hole(part.face_at((10, 30, 20)), [(10, 30)], diameter=4)
    assert hole.state == "ok" and not hole.message, hole.message
    corners = part.edges(parallel_to="Z")
    rounds = part.fillet(corners[:2], 2)
    assert rounds.state == "ok" and not rounds.message, rounds.message


def cuts_through(part):
    s = part.sketch(on=part.face_at((10, 30, 20)))
    s.rectangle((45, -1), (55, 61))
    return s


def case_a_sketch_on_a_slope_turns_with_it():
    part = bl.new_part()
    s = part.sketch()
    base = s.line((0, 0), (60, 0))
    s.fix(base)
    side = s.line(base.end, (60, 30))
    s.vertical(side)
    slope = s.line(base.start, side.end)
    angle = s.dimension(base, slope, 25)
    part.extrude(s, 30)
    face = next(f for f in part.faces(type="plane") if 0.1 < f.normal[1] < 0.99)
    on = part.sketch(on=face)
    on.rectangle_center((30, -15), 20, 10)
    pad = part.extrude(on, 2)

    def across():
        zs = [e.start[2] for f in pad.faces() for e in f.edges()]
        return max(zs) - min(zs)

    before = across()
    for value in (27, 40, 60, 80, 25):
        angle.value = value
        same(across(), before, 1e-3)
