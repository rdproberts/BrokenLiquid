Q = 1 - math.pi / 4  # what a square corner of 1 loses to a round of 1


def at(edge, **where):
    return all(abs(edge.middle["xyz".index(k)] - v) < 1e-6 for k, v in where.items())


def case_faces_that_cross_on_a_seam_make_solids():
    for way in ((6, 0), (0, 6)):  # the seam of a sphere is on its X side
        part = bl.new_part()
        part.sphere(10)
        part.sphere(8, at=way, merge=False)
        part.combine(part.bodies[0], [part.bodies[1]], "common")
        same(part.volume, 55.37057, 1e-3)
    for x in (-50, 50):
        part, _ = block(100, 60, 50)
        before = part.volume
        hole = part.cylinder(8, 10, on=part.faces(normal="+Z")[0], at=(x, 0), cut=True, reverse=True)
        assert hole.state == "ok"
        same(before - part.volume, 0.5 * math.pi * 16 * 10, 1e-3)


def case_drafts_stop_at_the_point_and_join():
    part = bl.new_part()
    s = part.sketch()
    s.circle((0, 0), 5)
    assert "point" in refused(part.extrude, s, 40, draft=45)
    s = part.sketch()
    s.circle((0, 0), 50)
    part.extrude(s, 100, draft=math.degrees(math.atan(0.49)))
    same(part.volume, math.pi * 100 / 3 * (2500 + 50 + 1), 0.01)

    part = bl.new_part()
    s = part.sketch()
    s.rectangle((0, 0), (10, 10))
    s.rectangle((12, 0), (22, 10))
    part.extrude(s, 15, draft=-10)  # they lean into each other
    same(part.volume, 4649.0, 0.1)
    all_ok(part)


def case_the_first_chamfer_distance_goes_on_the_face_they_share():
    def depths(pick):
        part, _ = block()
        chamfer = part.chamfer(pick(part.faces(normal="+Z")[0]), 2, 6)
        return sorted(round(20 - min(p[2] for e in f.edges() for p in (e.start, e.end)), 3) for f in chamfer.faces())
    assert depths(lambda top: top) == depths(lambda top: top.edges())


def case_rounds_go_round_an_earlier_rim():
    volumes = []
    for first in ("rim", "uprights"):
        part, _ = block()
        steps = [lambda: part.fillet(part.faces(normal="+Z")[0], 3), lambda: part.fillet(part.edges(parallel_to="Z"), 5)]
        for step in steps if first == "rim" else steps[::-1]:
            step()
        all_ok(part)
        volumes.append(part.volume)
    same(*volumes, 1e-6)


def case_a_round_keeps_the_holes_beside_it():
    part = bl.new_part()
    s = part.sketch()
    s.rectangle((0, 0), (70, 43))
    part.extrude(s, 10.5)
    s = part.sketch()
    s.rectangle((30, 10), (100, 20))
    part.extrude(s, 18)
    s = part.sketch()
    s.circle((6, 6), 2)
    part.linear_pattern(part.cut(s), "X", 7, 6)
    part.draft(part.face_at((5, 43, 3)), part.face_at((5, 20, 0)), 4)
    before = part.volume
    part.fillet(part.edge_at((0, 5, 10.5)), 1)
    same(before - part.volume, Q * (43 - 10.5 * math.tan(math.radians(4))), 0.05)


def case_face_fillets_round_where_two_faces_meet():
    part, _ = block()
    top, side = part.faces(normal="+Z")[0], part.faces(normal="+X")[0]
    assert len(part.face_fillet([top], [top, side], 2).faces(type="cylinder")) == 1
    refused(part.face_fillet, [top], [top], 2)


def case_edge_features_are_mirrored_and_repeated():
    part, _ = block(60, 60, 5)
    hole = part.cylinder(6, 5, at=(15, 0), cut=True)
    rim = part.chamfer([e for e in hole.edges(type="circle") if abs(e.center[2] - 5) < 1e-6], 1)
    part.mirror("Right", [hole, rim])
    all_ok(part)
    assert len(part.faces(type="cone")) == 2

    part = bl.new_part()
    base = part.box(96, 96, 5)
    pin = part.cylinder(3, 24, on=base.end_cap, at=(-36, -36))
    tip = part.chamfer([e for e in pin.edges(type="circle") if abs(e.center[2] - 29) < 1e-6], 0.5)
    part.linear_pattern([pin, tip], "X", 12, 7, direction2="Y", spacing2=12, count2=7)
    all_ok(part)
    assert len(part.faces(type="cone")) == 49
    same(part.volume, 96 * 96 * 5 + 49 * math.pi * (1.5 ** 2 * 23.5 + 0.5 / 3 * (1.5 ** 2 + 1.5 + 1)), 1e-3)


def case_a_fill_goes_round_its_seed():
    part = bl.new_part()
    base = part.box(100, 60, 5)
    pin = part.cylinder(9, 10, on=base.end_cap, at=(0, 0))
    top = [f for f in part.faces(type="plane", normal="+Z") if abs(f.center[2] - 5) < 1e-6][0]
    part.pattern(pin, fill=top, spacing=10, margin=2)
    assert len([f for f in part.faces(type="plane", normal="+Z") if abs(f.center[2] - 15) < 1e-6]) == 45


def case_cuts_that_remove_nothing_are_refused():
    part, base = block()
    s = part.sketch(on=base.end_cap)
    s.circle((0, 0), 5)
    refused(part.cut, s, 5)  # out of the material
    same(part.volume, 48000)
    # A copy that lands on the hole it is copied from has nothing to cut either, and is no fault.
    hole = part.cylinder(6, 20, cut=True)
    row = part.circular_pattern(hole, "Z", 6)
    assert row.state == "warning" and "changes nothing" in row.message, (row.state, row.message)


def case_scales_leave_something():
    part, _ = block()
    refused(part.scale, part.bodies, 1e-12)
    ball = bl.new_part()
    ball.sphere(10)
    ball.scale(ball.bodies, (100, 0.1, 100))
    before = ball.volume
    ball.box(100, 2000, 100, at=(0, 0), cut=True)
    assert 0 < ball.volume < before


def case_threads_reach_free_ends_only():
    def ends(part):
        return [round(f.area, 1) for f in sorted(part.faces(type="plane"), key=lambda f: f.center[2]) if f.area > 10]
    part = bl.new_part()
    part.cylinder(10, 15)
    part.thread(part.faces(type="cylinder")[0], "M10x1.5")
    a, b = ends(part)
    assert a == b < 78  # cut at both
    part = bl.new_part()
    head = part.cylinder(20, 8)
    part.cylinder(10, 15, on=head.end_cap)
    part.thread([f for f in part.faces(type="cylinder") if f.radius < 6][0], "M10x1.5")
    thread = [f for f in part.features[-1].faces()]
    assert min(f.bounds[0][2] for f in thread) >= 8 if hasattr(thread[0], "bounds") else True
    assert ends(part)[0] == 314.2 and ends(part)[-1] < 78
    whole = bl.new_part()
    whole.cylinder(10, 30)
    whole.thread(whole.faces(type="cylinder")[0], "M10x1.5", offset=10, length=10)
    assert ends(whole) == [78.5, 78.5]


def case_circles_all_but_on_each_other_cut_one_hole():
    part, s = plate()
    s.circular_pattern(s.circle((40, 0), 2), count=6, angle=359.9999999)
    part.extrude(s, 2, cut=True)
    same((80000 - part.volume) / (8 * math.pi), 5, 1e-6)


def case_a_loft_follows_rails():
    # Two circles, and rails at either side that bulge out as a parabola: ellipses in between.
    part = bl.new_part()
    top = part.plane("Front", 100)
    a, b = part.sketch("Front"), part.sketch(top)
    a.circle((0, 0), 10)
    b.circle((0, 0), 10)
    out = lambda z: 10 + 5 * (1 - ((z - 50) / 50) ** 2)
    rails = []
    for side in (1, -1):
        s = part.sketch("Top")  # x is X, y is -Z
        s.spline([(side * out(z), -z) for z in range(0, 101, 10)])
        rails.append(s)
    f = part.loft([a, b], rails=rails)
    mean = sum(out((i + 0.5) / 10) for i in range(1000)) / 1000
    same(part.volume, math.pi * 10 * mean * 100, 20)
    low, high = part.bounds
    same((low[0], high[0]), (-15, 15), 0.02)
    same((low[1], high[1]), (-10, 10), 0.02)
    assert len(part.faces()) == 3, len(part.faces())
    names = sorted(x.name for x in part.faces())
    assert any("Side" in n for n in names), names

    # Straight sides stay straight between rails at the corners.
    part = bl.new_part()
    top = part.plane("Front", 60)
    a, b = part.sketch("Front"), part.sketch(top)
    a.rectangle((-20, -10), (20, 10))
    b.rectangle((-20, -10), (20, 10))
    rails = []
    for y in (-10, 10):
        for x in (-1, 1):
            s = part.sketch(part.plane("Top", y))
            s.spline([(x * (20 + 4 * math.sin(math.pi * z / 60)), -z) for z in range(0, 61, 6)])
            rails.append(s)
    part.loft([a, b], rails=rails)
    same(part.volume, 20 * (40 * 60 + 8 * 60 * 2 / math.pi), 5)
    assert len(part.faces()) == 6

    # A rail has to touch every profile.
    away = part.sketch("Top")
    away.line((25, 0), (25, -60))
    a2, b2 = part.sketch("Front"), part.sketch(top)
    for s in (a2, b2):
        s.rectangle((-20, -10), (20, 10))
    assert "touch" in refused(part.loft, [a2, b2], rails=[away])
    assert "flat sides" in refused(part.loft, [a2, b2], rails=[rails[0]], ruled=True).lower()


def case_a_lofted_sheet_follows_rails():
    part = bl.new_part()
    end = part.plane("Front", 200)
    a, b = part.sketch("Front"), part.sketch(end)
    a.line((-30, 0), (30, 0))
    b.line((-30, 0), (30, 0))
    s = part.sketch("Top")
    s.spline([(30 + 10 * math.sin(math.pi * z / 200), -z) for z in range(0, 201, 20)])
    t = part.sketch("Top")
    t.spline([(-30 - 10 * math.sin(math.pi * z / 200), -z) for z in range(0, 201, 20)])
    part.lofted_surface([a, b], rails=[s, t])
    area = sum(x.area for x in part.faces())
    same(area, 60 * 200 + 20 * 200 * 2 / math.pi, 3)


def case_round_sides_do_not_close_on_the_way():
    part = bl.new_part()
    s = part.sketch()
    s.rectangle_center((0, 0), 30, 30)
    s.circle((0, 0), 2)
    assert "point" in refused(part.extrude, s, 15, draft=-20)  # the hole gets narrower: shut after 5.5 mm
    part = bl.new_part()
    s = part.sketch()
    s.circle((0, 0), 10)
    s.circle((0, 0), 8.5)
    assert "close" in refused(part.extrude, s, 10, draft=5)  # the wall of a ring
    part.extrude(s, 5, draft=5)
    same(part.bounds[1][2] - part.bounds[0][2], 5)


def case_a_body_that_misses_is_not_taken_away():
    import warnings
    part, _ = block(10, 10, 10)
    part.box(10, 10, 10, at=(5, 0), merge=False)
    part.box(10, 10, 10, at=(40, 0), merge=False)
    with warnings.catch_warnings(record=True) as said:
        warnings.simplefilter("always")
        part.combine(part.bodies[0], part.bodies[1:], "subtract")
    assert any("reach" in str(w.message) for w in said), said
    same(sorted(b.volume for b in part.bodies), [500, 1000])


def case_a_body_with_a_sharp_conic_weighs_what_it_covers():
    for rho in (0.5, 0.9, 0.99):
        part = bl.new_part()
        s = part.sketch()
        k = s.conic((0, 0), (20, 30), (40, 0), rho=rho)
        s.line(k.end, k.start)
        part.extrude(s, 1)
        area = max(f.area for f in part.faces(normal="+Z"))
        same(part.volume / area, 1, 1e-6)


def case_small_rounds_on_loose_edges_are_made():
    # Rounds this small miss their faces by up to half their size where a curve runs out, and are right.
    for r in (.2, .3, .5, 1):
        part = bl.new_part()
        foot, end = part.sketch(), part.sketch(on=part.plane("Front", 30))
        foot.rectangle((-20, -15), (20, 15))
        end.circle((0, 0), 20)
        part.loft([foot, end])
        before, edge = part.volume, part.edge_at((-20, 0, 30))
        length = edge.length
        part.fillet([edge], r)
        assert .1 < (before - part.volume) / (r * r * length) < .35, (r, before - part.volume)
    part, _ = block(48, 59, 25)
    part.cylinder(12, 23, at=(29, 15))
    before = part.volume
    part.fillet(part.faces(normal="+Z"), .5, end_radius=1)
    assert 20 < before - part.volume < 40


def case_what_would_work_works_on_every_body():
    import re
    for one, two in ((40, 20), (20, 40)):
        for what, pick in (("fillet", dict(parallel_to="Z")), ("chamfer", dict(parallel_to="Z")), ("shell", dict(normal="+Z"))):
            part, _ = block(one, one, one)
            part.box(two, two, two, at=(60, 0), merge=False)
            picked = lambda: part.faces(**pick) if what == "shell" else part.edges(**pick)
            for _ in range(5):  # it is only looked for as long as nobody waits for it: not found on a busy computer
                most = re.search(r"Up to ([\d.]+)", refused(getattr(part, what), picked(), 30))
                if most:
                    break
            getattr(part, what)(picked(), float(most[1]))
            all_ok(part)
