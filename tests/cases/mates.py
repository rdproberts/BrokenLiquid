def bored_block():
    """A 100 x 60 x 50 block on z = 0 with a 20 mm bore through it at the origin."""
    if not os.path.exists(FOLDER + "bored.blpart"):
        part, _ = block(100, 60, 50)
        part.cylinder(20, 50, cut=True)
        saved(part, "bored.blpart")
    return FOLDER + "bored.blpart"


def two_blocks(at=(0, 0, 90)):
    a = bl.new_assembly()
    return a, a.insert(bored_block(), fixed=True), a.insert(bored_block(), at=at)


def bore(c):
    return c.faces(type="cylinder")[0]


def face(c, normal):
    """The face of the block that looks `normal` in its part."""
    return c.face_at({"+Z": (30, 0, 50), "-Z": (30, 0, 0), "+X": (50, 0, 25), "+Y": (0, 30, 25)}[normal])


def way(c, d):
    return tuple(sum(c.matrix[r][i] * d[i] for i in range(3)) for r in range(3))


def between(a, b, axis=(1, 0, 0)):
    dot = sum(p * q for p, q in zip(way(a, axis), way(b, axis)))
    return math.degrees(math.acos(max(-1, min(1, dot))))


def turned(c):
    x = way(c, (1, 0, 0))
    return math.degrees(math.atan2(x[1], x[0]))


def around(a, b):
    """The angle from one to the other, whole turns left out."""
    return abs((a - b + 180) % 360 - 180)


def case_mates_move_no_more_than_they_have_to():
    part, _ = block(500, 600, 400)
    path = saved(part, "big.blpart")

    def held(start):
        a = bl.new_assembly()
        a.insert(path, at=(0, -1000, 0))
        k = a.insert(path, at=start)
        return k, a.mate("distance", k.faces(normal="-Y")[0], a.plane("Top"), 430)

    k, _ = held((810, 1000, 1500))
    x, y, z = k.position
    same((x, z), (810, 1500), 1e-4)
    k, mate = held((810, 730, 1500))
    was = k.position[1]
    mate.value = 1000
    same(abs(k.position[1] - was), 570, 1e-4)
    same((k.position[0], k.position[2]), (810, 1500), 1e-4)
    k, _ = held((810, 730, 0))
    k.position = (810, 5000, 0)
    same((k.position[0], k.position[2]), (810, 0), 1e-4)


def case_mates_that_need_a_half_turn_are_made():
    mates = [
        lambda a, b, k: a.mate("perpendicular", face(b, "+Z"), face(k, "+Z")),
        lambda a, b, k: a.mate("tangent", face(b, "+Z"), bore(k)),
        lambda a, b, k: a.mate("distance", face(b, "+Z"), bore(k), 20),
        lambda a, b, k: a.mate("coincident", face(b, "+Z"), face(k, "+Z"), aligned=False),
        lambda a, b, k: a.mate("concentric", bore(b), bore(k), aligned=False),
        lambda a, b, k: a.mate("parallel", face(b, "+Z"), face(k, "+Z"), aligned=False),
        lambda a, b, k: a.mate("angle", face(b, "+X"), face(k, "+X"), limits=(10, 90)),
    ]
    for i, mate in enumerate(mates):
        a, b, k = two_blocks()
        assert mate(a, b, k).state == "ok", i


def case_an_angle_mate_gives_the_angle_and_side_asked_for():
    for start, value in ((0, 120), (0, 180), (170, 30)):
        for flip in (False, True):
            a, b, k = two_blocks()
            if start:
                k.rotate((0, 1, 0), start)
            mate = a.mate("angle", face(b, "+Z"), face(k, "+Z"), value, flip=flip)
            assert mate.flip == flip and mate.state == "ok", (start, value, flip)
            same(between(b, k, (0, 0, 1)), 180 - value if flip else value, 1e-3)


def case_angle_limits_past_a_half_turn_hold_or_are_refused():
    for limits, start, to in (((0, 360), 45, 90), ((90, 270), 120, 150), ((0, 180), 45, 120)):
        a, b, k = two_blocks()
        a.mate("concentric", bore(b), bore(k))
        k.rotate((0, 0, 1), start)
        try:
            a.mate("angle", face(b, "+X"), face(k, "+X"), limits=limits)
        except bl.Error:
            continue
        k.rotate((0, 0, 1), to - start)
        same(between(b, k), to, 0.01)


def case_a_long_chain_keeps_every_limit():
    a = bl.new_assembly()
    stack = [a.insert(bored_block(), fixed=True)]
    for i in range(10):
        k = a.insert(bored_block(), at=(0, 0, 60 * (i + 1)))
        a.mate("concentric", bore(stack[-1]), bore(k))
        a.mate("distance", face(stack[-1], "+Z"), face(k, "-Z"), limits=(5, 30))
        stack.append(k)
    stack[-1].drag((0, 0, 600), (0, 0, 1600))
    z = [k.position[2] for k in stack]
    gaps = [q - p - 50 for p, q in zip(z, z[1:])]
    assert min(gaps) > 4.999 and max(gaps) < 30.001, gaps
    a.rebuild()
    same([k.position[2] for k in stack], z, 1e-3)


def case_what_is_free_is_the_same_in_every_pose():
    a, b, k = two_blocks()
    a.mate("concentric", bore(b), bore(k))
    a.mate("coincident", face(b, "+Z"), face(k, "-Z"))
    third = a.insert(bored_block(), at=(0, 0, 200))
    a.mate("parallel", face(k, "+X"), face(third, "+Z"))
    angle = a.mate("angle", face(b, "+X"), face(k, "+X"), 90)
    for pose in (120, 90, 91, 60, 90):
        angle.suppressed = False
        angle.value = pose
        angle.suppressed = True
        assert k.freedom == 1, (pose, k.freedom)


def wheels(ratio):
    disc = bl.new_part()
    disc.cylinder(40, 5)
    disc.cylinder(10, 5, cut=True)
    path = saved(disc, "wheel.blpart")
    base, _ = block(200, 60, 5, at=(50, 0), reverse=True)
    for x in (0, 100):
        base.cylinder(10, 5, at=(x, 0))
    a = bl.new_assembly()
    post = a.insert(saved(base, "posts.blpart"), fixed=True)
    out = []
    for x in (0, 100):
        w = a.insert(path, at=(x, 0, 0))
        pin = [f for f in post.faces(type="cylinder") if abs(f.center[0] - x) < 1][0]
        a.mate("concentric", pin, bore(w))
        a.mate("coincident", post.plane("Front"), w.plane("Front"))
        out.append(w)
    return a, out, a.mate("gear", bore(out[0]), bore(out[1]), ratio)


def case_gears_turn_by_their_ratio():
    for ratio, small in (((200, 10), -200), ((10, 200), -0.5), ((1, 1), -10)):
        a, (first, second), mate = wheels(ratio)
        first.rotate((0, 0, 1), 10)
        assert mate.state == "ok"
        assert around(turned(first), 10) < 0.01, turned(first)
        assert around(turned(second), small) < 0.01, (ratio, turned(second))


def case_a_chain_of_balls_reaches_what_it_can():
    link, _ = block(100, 20, 20, at=(50, 0))
    link.sphere(24, at=(0, 0))
    link.sphere(26, at=(100, 0))
    path = saved(link, "link.blpart")

    def arm():
        a = bl.new_assembly()
        links = [a.insert(path, fixed=True)]
        x, y, heading = 100, 0, 0
        for i in range(3):
            heading += 50 if i % 2 == 0 else -50
            k = a.insert(path, at=(x, y, 0))
            k.rotate((0, 0, 1), heading)
            a.mate("concentric", links[-1].faces(type="sphere", diameter=26)[0], k.faces(type="sphere", diameter=24)[0])
            links.append(k)
            x += 100 * math.cos(math.radians(heading))
            y += 100 * math.sin(math.radians(heading))
        return links[-1]

    def tip(k):
        return tuple(p + 100 * d for p, d in zip(k.position, way(k, (1, 0, 0))))

    k = arm()
    before = turned(k)
    k.rotate((0, 0, 1), 20, about=tip(k))
    same(turned(k) - before, 20, 0.01)
    k = arm()
    end = tip(k)
    to = (end[0] - 30, end[1] + 20, 25)
    k.drag(end, to)
    same(tip(k), to, 0.01)


def case_loops_of_assemblies_are_refused():
    part, _ = block()
    a = bl.new_assembly()
    a.insert(saved(part, "leaf.blpart"))
    first = saved(a, "first.blasm")
    b = bl.new_assembly()
    b.insert(first)
    second = saved(b, "second.blasm")
    refused(a.insert, second)
    refused(a.insert, first)
    assert len(a.components) == 1


def case_mates_of_older_files_stay_the_way_they_were():
    """Flat ends of revolved bodies used to be taken with their normal into the material; files kept that."""
    import json, zipfile
    saved(block(60, 60, 10)[0], "plate.blpart")
    pin = bl.new_part()
    s = pin.sketch()
    s.rectangle((0, 0), (8, 30))
    pin.revolve(s, s.line((0, -5), (0, 40), construction=True))
    saved(pin, "pin.blpart")
    kept = []
    for end in (0, 1):
        a = bl.new_assembly()
        plate, pin = a.insert(FOLDER + "plate.blpart"), a.insert(FOLDER + "pin.blpart", at=(0, 0, 50), fixed=False)
        mate = a.mate("coincident", plate.faces(normal="+Z")[0], pin.faces(type="plane")[end])
        a.save(FOLDER + "new.blasm")
        stood = pin.matrix
        with zipfile.ZipFile(FOLDER + "new.blasm") as file:
            entries = {name: file.read(name) for name in file.namelist()}
        model = json.loads(entries["model.json"])
        for m in model["mates"]:
            m["alignment"] = {"aligned": "antiAligned", "antiAligned": "aligned"}[m["alignment"]]
            for ref in m["refs"]:
                assert ref["face"].pop("outward")
            m["refs"][1]["face"]["normal"] = [-n for n in m["refs"][1]["face"]["normal"]]
        entries["model.json"] = json.dumps(model).encode()
        with zipfile.ZipFile(FOLDER + f"old{end}.blasm", "w") as file:
            for name, data in entries.items():
                file.writestr(name, data)
        old = bl.open(FOLDER + f"old{end}.blasm")
        pin = old.components[1]
        kept.append(old.mates[0].state == "ok" and max(abs(x - y) for r, q in zip(stood, pin.matrix) for x, y in zip(r, q)) < 1e-6)
    assert any(kept), kept
