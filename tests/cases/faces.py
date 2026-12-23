PI = math.pi


def near(part, at, **filters):
    return min(part.faces(**filters), key=lambda f: math.dist(f.center, at))


def between(part, low, high):
    return [f for f in part.faces() if low < f.center[2] < high]


def changed(part, edit):
    before = part.volume
    edit()
    all_ok(part)
    return part.volume - before


def bossed(rib=True):
    part, base = block(80, 40, 10)
    part.cylinder(20, 8, on=base.end_cap)
    if rib:
        part.box(20, 4, 5, on=part.face_at((30, 15, 10)), at=(16, 0))
    return part


def case_a_boss_with_a_rib_follows():
    part = bossed()
    same(changed(part, lambda: part.move_faces(part.faces(radius=10) + [part.face_at((-6, 0, 18))], (-4, 0, 0))),
         part.volume - bossed().volume, 1e-3)
    assert part.volume > bossed().volume  # the rib grew with it
    part = bossed()
    assert changed(part, lambda: part.offset_faces(part.faces(radius=10), 3)) > 0


def case_a_bored_boss_moves_with_its_bore():
    part, base = block(160, 100, 10)
    part.cylinder(44, 8, on=base.end_cap, at=(40, 0))
    part.cylinder(32, 18, at=(40, 0), cut=True)
    faces = [part.face_at((62, 0, 14)), part.face_at((58, 0, 18)), part.face_at((56, 0, 5))]
    same(changed(part, lambda: part.move_faces(faces, (4, 0, 0))), 0, 1e-3)
    same(part.faces(radius=16)[0].center[0], 44, 1e-6)


def case_an_edit_leaves_the_other_bosses_alone():
    part, base = block(160, 100, 10)
    part.fillet(base.edges(parallel_to="Z"), 10)
    for x in (-70, 70):
        for y in (-40, 40):
            part.cylinder(16, 4, on=part.face_at((0, 0, 10)), at=(x, y))
    end = [part.face_at((80, 0, 5)), part.face_at((77.07, 47.07, 5)), part.face_at((77.07, -47.07, 5))]
    same(changed(part, lambda: part.move_faces(end, (3, 0, 0))), 3000, 1e-3)

    part, base = block(100, 40, 10)
    part.cylinder(16, 10, on=base.end_cap, at=(-30, 0))
    part.cylinder(16, 8, on=part.face_at((0, 0, 10)), at=(30, 0))
    a = math.radians(2)
    dz = (-30 * math.sin(a) + 20 * math.cos(a) - 20) / math.cos(a)
    same(changed(part, lambda: part.move_faces(part.face_at((-30, 0, 20)), (0, 0, dz), axis="Y", angle=2)), 0, 1e-3)
    same(near(part, (30, 0, 18)).area, PI * 64, 1e-6)


def case_blind_bores_and_pockets():
    part, _ = block(60, 40, 14)
    part.cylinder(16, 10, cut=True)
    same(changed(part, lambda: part.offset_faces(part.faces(radius=8), -1)), -PI * 17 * 10, 1e-3)
    same(changed(part, lambda: part.offset_faces(part.faces(radius=9), 1)), PI * 17 * 10, 1e-3)

    def pocket(r=0):
        part, base = block(100, 60, 20)
        cut = part.box(40, 20, 8, on=base.end_cap, cut=True, reverse=True)
        if r:
            part.fillet(cut.edges(type="line", parallel_to="Z"), r)
        return part

    part = pocket()
    same(changed(part, lambda: part.push_pull(near(part, (0, 0, 12)), -3)), -2400, 1e-3)
    same(changed(part, lambda: part.push_pull(near(part, (20, 0, 16)), -5)), -5 * 20 * 11, 1e-3)
    refused(part.push_pull, near(part, (0, 0, 9)), -13)
    part = pocket(4)
    inside = [f for f in between(part, 11, 19.9) if abs(f.center[0]) < 45 and abs(f.center[1]) < 25]
    same(changed(part, lambda: part.move_faces(inside, (7, 0, 0))), 0, 1e-3)


def case_faces_that_run_into_each_other():
    def sides(part):
        return between(part, 4.99, 5.01)

    def outline(by):
        return rounded(100 + 2 * by, 60 + 2 * by, 10 + by)

    for by in (2, -3):
        part, base = block(100, 60, 10)
        part.fillet(base.edges(parallel_to="Z"), 10)
        same(changed(part, lambda: part.offset_faces(sides(part), by)), 10 * (outline(by) - outline(0)), 1e-3)
    part, base = block(100, 60, 10)
    part.fillet(base.edges(parallel_to="Z"), 10)
    half = 50 * (PI / 2 - math.asin(0.5) - 0.5 * math.sqrt(0.75))  # of a round, past x = 45
    side = near(part, (50, 0, 5))
    same(changed(part, lambda: part.push_pull(side, -5, tangent=False)), -10 * (300 - 2 * (50 - half)), 1e-3)
    part.undo()
    for by in (-5, 7):  # with the rounds beside it
        same(changed(part, lambda: part.push_pull(side, by)), 10 * 60 * by, 1e-3)
        part.undo()
    part.push_pull(side, -5, tangent=False)
    refused(lambda: part.push_pull(near(part, (45, 0, 5)), 20, tangent=False))
    part, base = block(100, 60, 10)
    part.fillet(base.end_cap, 2)
    same(changed(part, lambda: part.move_faces(between(part, 9, 11), (0, 0, 3))), 18000, 1e-3)


def rounded(a, b, r):
    return a * b - (4 - PI) * r * r


def case_offsets_go_out_of_the_body():
    for turned in (False, True):
        part = bl.new_part()
        sketch = part.sketch(on="Right")
        outline = [(0, 0), (0, 20), (30, 10), (30, 0)]
        sketch.polyline(outline[::-1] if turned else outline, closed=True)
        sketch.line((0, 0), (10, 0), construction=True)
        part.revolve(sketch)
        by = math.hypot(1, 1 / 3)
        same(changed(part, lambda: part.offset_faces(part.faces(type="cone"), 1)),
             PI * 10 * ((20 + by) ** 2 + (20 + by) * (10 + by) + (10 + by) ** 2 - 700), 1e-3)


def case_a_rib_is_deleted_whole_or_not_at_all():
    part, base = block(120, 60, 10)
    for x in (-30, 40):
        part.cylinder(44, 8, on=part.face_at((0, 25, 10)), at=(x, 0))
    part.box(30, 4, 5, on=part.face_at((0, 25, 10)), at=(5, 0))
    before = part.volume
    refused(part.delete_faces, part.face_at((5, 0, 15)))
    same(part.volume, before, 1e-6)


def case_a_face_is_replaced_by_either_side_of_a_sheet():
    volumes = []
    for reverse in (False, True):
        part, base = block(40, 40, 10)
        sketch = part.sketch(on=part.plane("Top", 40 if reverse else -40))
        y = 80 - math.sqrt(1e4 - 2500)
        sketch.arc((0, 80), (-50, y), (50, y))
        part.extruded_surface(sketch, 80, reverse=reverse)
        part.replace_face(base.end_cap, part.bodies[-1])
        volumes.append(part.volume)
    want = 40 * (-80 * 40 + 20 * math.sqrt(1e4 - 400) + 1e4 * math.asin(0.2))
    same(volumes, [want, want], 1e-2)


def case_round_faces_from_iges_are_round():
    part, base = block(80, 60, 10)
    part.cylinder(20, 8, on=base.end_cap, at=(-20, 0))
    part.cylinder(16, 10, at=(20, 0), cut=True)
    part.chamfer([e for e in part.edges(radius=10) if e.center[2] > 17], 2)
    part.fillet([e for e in part.edges(radius=8) if e.center[0] > 0 and e.center[2] > 9], 1)
    part.export(FOLDER + "round.iges")
    read = bl.new_part()
    read.insert(FOLDER + "round.iges")
    count = lambda p: sorted(f.type for f in p.faces())
    assert count(read) == count(part), count(read)
    same(read.volume, part.volume, 1e-2)
    same(changed(read, lambda: read.push_pull(read.face_at((-20, 0, 18)), 4)), 
         changed(part, lambda: part.push_pull(part.face_at((-20, 0, 18)), 4)), 1e-2)
    refused(read.offset_faces, read.faces(radius=8), 12)


def case_cones_joined_end_to_end_stay_whole():
    """Two pieces of one cone become one face; its rim used to end up millimetres off its edge."""
    part = bl.new_part()
    part.cylinder(100, 20)
    sketch = part.sketch(on="Right")
    # sketch x is -Z
    sketch.polyline([(-20, 0), (-20, 62), (-36, 62), (-42, 50), (-50, 34), (-50, 0)], closed=True)
    sketch.line((0, 0), (-10, 0), construction=True)
    part.revolve(sketch)
    cones = part.faces(type="cone")
    assert len(cones) == 1, cones
    slope = PI * (62 ** 2 + 62 * 34 + 34 ** 2) * 14 / 3
    same(part.volume, PI * (2500 * 20 + 62 ** 2 * 16) + slope, 1e-3)
    part.box(200, 200, 100, on=part.plane("Front", 40), cut=True)
    same(part.volume, PI * (2500 * 20 + 62 ** 2 * 16 + (62 ** 2 + 62 * 54 + 54 ** 2) * 4 / 3), 1e-3)
