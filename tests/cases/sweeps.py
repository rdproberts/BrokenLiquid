def discs(part, sketch):
    part.extrude(sketch, 2, cut=True)
    return (80000 - part.volume) / 2


def case_overlapping_outlines_are_joined():
    n, r, big = 30, 3, 20
    part, s = plate()
    s.circular_pattern(s.circle((big, 0), r), count=n)
    d = 2 * big * math.sin(math.pi / n)
    lens = 2 * r * r * math.acos(d / (2 * r)) - d / 2 * math.sqrt(4 * r * r - d * d)
    same(discs(part, s), n * (math.pi * r * r - lens), 0.01)  # and not the middle of the ring
    part, s = plate()
    s.linear_pattern(s.circle((0, 0), 2), 4, 3, count2=3, spacing2=4)  # touching
    same(discs(part, s), 36 * math.pi, 0.01)


def case_a_curve_across_itself_keeps_both_loops():
    part = bl.new_part()
    s = part.sketch()
    s.spline([(0, 0), (20, 20), (20, 0), (0, 20)], through=False, closed=True)
    part.extrude(s, 1)
    (left, _, _), (right, _, _) = part.bounds
    same(left + right, 20, 1e-3)


def case_letters_are_cut_as_they_are_drawn():
    for word in ("22", "8", "DO"):
        got = []
        for how in ("engrave", "cut"):
            part, base = block(120, 40, 5)
            before = part.volume
            s = part.sketch(on=base.end_cap)
            s.text(word, at=(-20, -10), height=20, font="Arial")
            part.engrave(s, base.end_cap, 2) if how == "engrave" else part.cut(s, 2, reverse=True)
            got.append(before - part.volume)
        assert got[0] > 50
        same(*got, 0.01 * got[0])


def case_sweeps_turn_corners():
    for points, closed, length in (([(0, 0), (0, 60), (60, 60)], False, 120), ([(0, 0), (0, 40), (60, 40), (60, -40), (0, -40)], True, 280)):
        part = bl.new_part()
        path, ring = part.sketch(on="Top"), part.sketch(on="Front")
        path.polyline(points, closed=closed)
        ring.circle((0, 0), 5)
        part.sweep(ring, path)
        same(part.volume, 25 * math.pi * length, 0.1)


def case_a_profile_stays_upright_along_a_helix():
    part = bl.new_part()
    ring = part.sketch()
    ring.circle((0, 0), 10)
    helix = part.helix(ring, pitch=8, turns=5)
    s = part.sketch(on="Top")
    s.rectangle_center((13, 0), 3, 3)
    part.sweep(s, helix)
    same(part.volume, 9 * 2 * math.pi * 13 * 5, 5)


def case_solids_that_run_through_themselves_are_refused():
    def sweep(path_of, on, at):
        part = bl.new_part()
        path, r = path_of(part)
        s = part.sketch(on=on)
        s.circle(at, r)
        refused(part.sweep, s, path)

    def arc(part):
        s = part.sketch(on="Top")
        s.arc((-4, 0), (0, 0), (-4, 4))
        return s, 10

    def coil(part):
        s = part.sketch()
        s.circle((0, 0), 10)
        return part.helix(s, pitch=2, turns=3), 2

    sweep(arc, "Front", (0, 0))
    sweep(coil, "Top", (10, 0))
    part = bl.new_part()
    rings = []
    for z, r in ((0, 20), (60, 10), (30, 15)):
        s = part.sketch(on=part.plane("Front", z) if z else "Front")
        s.circle((0, 0), r)
        rings.append(s)
    refused(part.loft, rings, ruled=True)


def case_paths_start_at_the_profile():
    part = bl.new_part()
    path = part.sketch(on="Top")
    path.arc((50, 0), (50, 50), (0, 0))  # ends where the profile is
    s = part.sketch()
    s.rectangle_center((0, 0), 10, 10)
    part.sweep(s, path)
    same(part.volume, 100 * math.pi * 25, 1e-3)


def case_pipes_know_how_far_apart_their_turns_are():
    for radius, wide, sizes in ((20, 3, dict(pitch=1, turns=3, taper=80)), (100, 6, dict(pitch=1, turns=0.25))):
        part = bl.new_part()
        s = part.sketch()
        s.circle((0, 0), radius)
        part.pipe(part.helix(s, **sizes), wide)
        all_ok(part)


def case_bounds_fit_revolved_curves():
    part = bl.new_part()
    s = part.sketch(on=part.plane("Front", 0, axis="X", angle=30))
    a = s.line((25, -3), (55, -3))
    b = s.line(a.end, (55, 17))
    c = s.spline([b.end, (45, 32), (35, 12), (25, 17)], through=False, degree=3)
    s.line(c.end, a.start)
    s.line((0, 0), (0, 10), construction=True)
    part.revolve(s)
    same(part.bounds[1], (55.0, 43.948, 56.131), 0.01)


def case_a_pipe_is_thinner_than_its_bends():
    part = bl.new_part()
    s = part.sketch()
    s.circle((0, 0), 10)
    helix = part.helix(s, pitch=1, turns=1)
    assert "bends too tightly" in refused(part.pipe, helix, 24)
    for wide in (12, 22):
        part = bl.new_part()
        s = part.sketch()
        s.arc((0, 0), (10, 0), (0, 10))
        if wide > 20:
            assert "bends too tightly" in refused(part.pipe, s, wide)
        else:
            part.pipe(s, wide)
            all_ok(part)
