def made(name, build):
    part = bl.new_part()
    build(part)
    return saved(part, name)


def hinged(name, *shape, **kw):
    """An arm or disc turning on a fixed pin about Z."""
    pin = made("pin.blpart", lambda p: (p.box(30, 30, 5, reverse=True), p.cylinder(10, 5)))
    arm = made(name, lambda p: (p.box(*shape, **kw) if len(shape) == 3 else p.cylinder(*shape), p.cylinder(16, 5),
                                p.cylinder(10.2, 5, cut=True)))
    a = bl.new_assembly()
    fixed, moving = a.insert(pin, fixed=True), a.insert(arm)
    pivot = a.mate("hinge", fixed.faces(type="cylinder")[0], moving.faces(type="cylinder", radius=5.1)[0])
    a.mate("coincident", fixed.plane("Front"), moving.plane("Front"))
    return a, moving, pivot


def post(a, radius, degrees):
    t = math.radians(degrees)
    return a.insert(made("post.blpart", lambda p: p.cylinder(5, 20)), at=(radius * math.cos(t), radius * math.sin(t), 0), fixed=True)


def case_a_fast_motor_turns_by_speed_and_time():
    a, disc, pivot = hinged("disc.blpart", 40, 5)
    study = a.motion_study("spin", seconds=0.5)
    for rpm in (600, 1000, 3000):
        study.motor(pivot, speed=6 * rpm)
        study.run()
        same(study.values(disc, "angle")[-1], 3 * rpm, 1e-3)


def case_frames_end_with_the_last_moment():
    a, disc, pivot = hinged("disc.blpart", 40, 5)
    study = a.motion_study("turn", seconds=1.1, fps=100)
    study.motor(pivot, speed=90)
    assert study.run() == 111 and study.times[-1] > study.times[-2]
    same(study.values(disc, "speed", point=(40, 0, 0))[-1], 40 * math.radians(90), 0.2)


def case_a_long_arm_stops_at_a_thin_post():
    a, arm, pivot = hinged("arm.blpart", 300, 5, 5, at=(150, 0))
    thin = post(a, 295, 91)
    study = a.motion_study("sweep", seconds=1)
    study.motor(pivot, speed=180)
    study.contact([thin, arm])
    study.run()
    same(study.values(arm, "angle")[-1], 91 - math.degrees(math.asin(5 / 295)), 0.1)


def case_a_thin_wall_stops_at_a_thin_wall():
    one = made("ell.blpart", lambda p: (p.box(1, 30, 30), p.box(30, 30, 1, at=(15.5, 0))))
    two = made("ell2.blpart", lambda p: (p.box(1, 30, 30), p.box(30, 30, 1, at=(15.5, 0), on=p.plane("Front", 29))))
    a = bl.new_assembly()
    fixed, moving = a.insert(one, fixed=True), a.insert(two, at=(-51.45, 0, 2))
    a.mate("distance", fixed.plane("Front"), moving.plane("Front"), 2)
    a.mate("coincident", fixed.plane("Top"), moving.plane("Top"))
    slide = a.mate("distance", fixed.plane("Right"), moving.plane("Right"), 51.45)
    study = a.motion_study("slide", seconds=1, fps=20)
    study.motor(slide, start=51.45, speed=-98)
    study.contact([fixed, moving])
    study.run()
    same(study.values(moving, "x")[-1], -1, 0.1)


def case_a_start_past_half_a_turn_is_where_it_says():
    a, arm, pivot = hinged("short.blpart", 40, 6, 5, at=(20, 0))
    stop = post(a, 35, 90)
    arm.rotate((0, 0, 1), 190)
    for start in (-170, 190):
        study = a.motion_study(f"from {start}", seconds=0.5, fps=4)
        study.motor(pivot, start=start, speed=20)
        study.contact([stop, arm])
        study.run()
        q = study.placement(0, arm)[1]
        same(math.degrees(2 * math.atan2(q[2], q[3])) % 360, 190, 0.01)


def case_an_angle_motor_keeps_turning_one_way():
    pin, disc = made("pin.blpart", lambda p: p.cylinder(10, 5)), made("disc.blpart", lambda p: (p.cylinder(40, 5), p.cylinder(10.2, 5, cut=True)))
    a = bl.new_assembly()
    fixed, moving = a.insert(pin, fixed=True), a.insert(disc)
    a.mate("concentric", fixed.faces(type="cylinder")[0], moving.faces(type="cylinder", radius=5.1)[0])
    a.mate("coincident", fixed.plane("Front"), moving.plane("Front"))
    angle = a.mate("angle", fixed.plane("Right"), moving.plane("Right"), 30)
    study = a.motion_study("turn", seconds=4, fps=4)
    study.motor(angle, speed=90, start=30)
    try:
        study.run()
    except bl.Error:
        return
    at = study.values(moving, "angle")
    steps = [q - p for p, q in zip(at, at[1:])]
    assert study.stopped or min(steps) * max(steps) > 0, at


def case_couplings_follow_large_steps():
    rod, nut = made("rod.blpart", lambda p: p.cylinder(10, 60)), made("nut.blpart", lambda p: (p.cylinder(20, 5), p.cylinder(10, 5, cut=True)))
    a = bl.new_assembly()
    fixed, moving = a.insert(rod, fixed=True), a.insert(nut, at=(0, 0, 10))
    faces = fixed.faces(type="cylinder")[0], moving.faces(type="cylinder", radius=5)[0]
    a.mate("concentric", *faces)
    a.mate("screw", *faces, 2)
    lift = a.mate("distance", fixed.plane("Front"), moving.plane("Front"), 10)
    study = a.motion_study("nut", seconds=1, fps=30)
    study.motor(lift, start=10, speed=31)
    study.run()
    z = study.values(moving, "z")
    assert not study.stopped, study.stopped
    same(z[-1] - z[0], 31, 1e-3)


def case_a_motor_goes_with_its_mate():
    cube = made("cube.blpart", lambda p: p.box(10, 10, 10))
    a = bl.new_assembly()
    fixed, moving = a.insert(cube, fixed=True), a.insert(cube, at=(20, 0, 0))
    a.mate("coincident", fixed.plane("Front"), moving.plane("Front"))
    up = a.mate("distance", fixed.plane("Top"), moving.plane("Top"), 0)
    along = a.mate("distance", fixed.plane("Right"), moving.plane("Right"), 20)
    study = a.motion_study("two motors", seconds=1, fps=4)
    study.motor(along, start=20, speed=10)
    study.motor(up, speed=10)
    assert len(study.motors) == 2
    up.delete()
    assert len(study.motors) == 1
    a = bl.open(saved(a, "motors.blasm"))
    assert a.motion_studies[0].run() == 5


def swinging():
    """An assembly file with a base (fixed), an arm turning on it about Z and a slider the arm carries along X."""
    a, arm, pivot = hinged("crank.blpart", 60, 8, 5, at=(30, 0))
    arm.name = "Arm"
    path = FOLDER + "swinging.blasm"
    a.save(path)
    return path


def case_a_flexible_sub_assembly_moves_inside():
    path = swinging()
    top = bl.new_assembly()
    sub = top.insert(path, fixed=True)
    assert not sub.flexible and sub.freedom == 0
    tip = (60, 0, 2.5)
    sub.flexible = True
    sub.drag(tip, (0, 60, 2.5))
    end = max(sub.faces(type="plane"), key=lambda f: math.hypot(*f.center[:2])).center
    same(math.degrees(math.atan2(end[1], end[0])), 90, 0.5)
    assert sub.position == (0, 0, 0)
    # kept in the file, by undo, and gone when it is rigid again
    top.save(FOLDER + "top.blasm")
    again = bl.open(FOLDER + "top.blasm").components[0]
    far = max(again.faces(type="plane"), key=lambda f: math.hypot(*f.center[:2])).center
    same(far, end, 1e-6)
    top.undo()
    far = max(sub.faces(type="plane"), key=lambda f: math.hypot(*f.center[:2])).center
    same(far, (60, 0, 2.5), 1e-6)
    top.redo()
    sub.flexible = False
    far = max(sub.faces(type="plane"), key=lambda f: math.hypot(*f.center[:2])).center
    same(far, (60, 0, 2.5), 1e-6)


def case_a_motor_drives_a_mechanism_one_level_down():
    path = swinging()
    top = bl.new_assembly()
    sub = top.insert(path, at=(100, 0, 0), fixed=True)
    sub.flexible = True
    wheel = top.insert(made("wheel.blpart", lambda p: p.cylinder(30, 5, at=(0, 0))), at=(100, 0, 20))
    top.mate("concentric", wheel.faces(type="cylinder")[0], sub.faces(type="cylinder", radius=5.1)[0])
    top.mate("distance", wheel.faces(normal="-Z")[0], sub.faces(normal="+Z")[0], 10)
    arm_end = max(sub.faces(type="plane"), key=lambda f: math.hypot(f.center[0] - 100, f.center[1]))
    turn = top.mate("angle", arm_end, top.plane("Right"), 0)
    study = top.motion_study("swing", seconds=1, fps=10)
    study.motor(turn, speed=90)
    study.run()
    assert not study.stopped, study.stopped
    posed = study.assembly_at(-1)
    end = max(posed.components[0].faces(type="plane"), key=lambda f: math.hypot(f.center[0] - 100, f.center[1])).center
    same((abs(end[0] - 100), abs(end[1])), (0, 60), 0.05)


def case_a_flexible_one_in_a_flexible_one_moves_as_one():
    path = swinging()
    middle = bl.new_assembly()
    post = middle.insert(made("post.blpart", lambda p: p.cylinder(5.1 * 2, 30, reverse=True)), fixed=True)
    sub = middle.insert(path)
    sub.flexible = True
    middle.mate("concentric", post.faces(type="cylinder")[0], sub.faces(type="cylinder", radius=5)[0])
    middle.mate("coincident", post.plane("Front"), sub.plane("Front"))
    assert [m.state for m in middle.mates] == ["ok", "ok"]
    middle.save(FOLDER + "middle.blasm")
    top = bl.new_assembly()
    whole = top.insert(FOLDER + "middle.blasm", at=(0, 0, 100), fixed=True)
    whole.flexible = True
    corner = max(whole.faces(type="plane"), key=lambda f: math.hypot(*f.center[:2])).center
    same(corner, (60, 0, 102.5))
    whole.drag(corner, (0, 60, 102.5))
    corner = max(whole.faces(type="plane"), key=lambda f: math.hypot(*f.center[:2])).center
    same(math.degrees(math.atan2(corner[1], corner[0])), 90, 0.5), same(corner[2], 102.5)


def case_parts_of_one_flexible_sub_assembly_can_be_mated():
    path = swinging()
    top = bl.new_assembly()
    sub = top.insert(path, fixed=True)
    end = max(sub.faces(type="plane"), key=lambda f: math.hypot(*f.center[:2]))
    base = min(sub.faces(normal="+Y"), key=lambda f: -f.center[1])
    refused(top.mate, "angle", end, base, 30)  # rigid: one lump
    sub.flexible = True
    end = max(sub.faces(type="plane"), key=lambda f: math.hypot(*f.center[:2]))
    base = [f for f in sub.faces(type="plane") if abs(abs(f.center[1]) - 15) < 1e-6][0]
    m = top.mate("angle", end, base, 30)
    assert m.state == "ok", (m.state, m.message)
    # two of them, each with its own pose, and what the mates cannot do is told on the mate out here
    other = top.insert(path, at=(0, 0, 50), fixed=True)
    other.flexible = True
    other.drag((60, 0, 52.5), (0, 60, 52.5))
    places = [max(c.faces(type="plane"), key=lambda f: math.hypot(*f.center[:2])).center for c in (sub, other)]
    assert abs(places[0][0] - places[1][0]) > 1, places
    single = top.insert(made("lone.blpart", lambda p: p.box(5, 5, 5)))
    refused(setattr, single, "flexible", True)


def case_studies_have_different_names():
    a, disc, pivot = hinged("disc.blpart", 40, 5)
    first, second = a.motion_study("spin"), a.motion_study("turn")
    refused(a.motion_study, "Spin")
    refused(setattr, second, "name", "spin")
    second.name = "Turn"
    assert [s.name for s in a.motion_studies] == ["spin", "Turn"]


def case_a_step_along_a_ball_is_refused_in_its_words():
    ball = made("ball.blpart", lambda p: p.sphere(20))
    a = bl.new_assembly()
    c = a.insert(ball)
    why = refused(a.exploded_view, [(c, c.faces(type="sphere")[0], 30)])
    assert "step" in why and "pattern" not in why, why


def case_a_study_is_out_of_date_when_a_part_has_changed():
    stop, ram = made("stop.blpart", lambda p: p.box(10, 48, 10)), made("ram.blpart", lambda p: p.box(12, 10, 10))
    a = bl.new_assembly()
    post, slide = a.insert(stop, at=(60, 0, 0)), a.insert(ram, at=(10, 0, 0))
    for plane in ("Front", "Top"):
        a.mate("coincident", a.plane(plane), slide.plane(plane))
    way = a.mate("distance", a.plane("Right"), slide.plane("Right"), limits=(0, 45))
    study = a.motion_study("Stroke", seconds=1, fps=10)
    study.motor(way, start=10, speed=20)
    study.run()
    path = saved(a, "rig.blasm")
    a.close()
    a = bl.open(path)
    assert not a.motion_studies[0].out_of_date
    a.close()
    part = bl.open(FOLDER + "stop.blpart")
    part.set_value("Box1.Width", 48)
    part.save()
    part.close()
    a = bl.open(path)
    assert a.motion_studies[0].out_of_date
    a.motion_studies[0].run()
    a.save()
    a.close()
    assert not bl.open(path).motion_studies[0].out_of_date
