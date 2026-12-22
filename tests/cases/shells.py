Q = 1 - math.pi / 4


def rounded(a, b, r):
    return a * b - 4 * Q * r * r


def case_walls_thicker_than_a_round():
    for wall in (4, 5, 6):
        part, _ = block()
        part.fillet(part.edges(parallel_to="Z"), 5)
        part.shell(part.faces(normal="+Z")[0], wall)
        same(part.volume, rounded(60, 40, 5) * 20 - rounded(60 - 2 * wall, 40 - 2 * wall, max(0, 5 - wall)) * (20 - wall), 1e-3)
    for rim, wall in ((1, 1.5), (2, 3), (2, 6)):
        part, _ = block()
        part.fillet(part.edges(parallel_to="Z"), 5)
        part.fillet(part.faces(normal="+Z")[0], rim)
        before = part.volume
        part.shell(part.faces(normal="-Z")[0], wall)
        same(part.volume, before - rounded(60 - 2 * wall, 40 - 2 * wall, max(0, 5 - wall)) * (20 - wall), 1e-3)


def case_openings_side_by_side_leave_no_post():
    part, _ = block()
    shared = lambda e: abs(e.middle[0] - 30) < 1e-6 and abs(e.middle[2] - 20) < 1e-6
    part.fillet([e for e in part.edges() if not shared(e)], 5)
    part.shell([part.faces(normal="+Z")[0], part.faces(normal="+X")[0]], 2)
    assert not [e for e in part.edges(parallel_to="Y") if shared(e) and e.length > 10]


def case_a_shell_keeps_a_wall():
    part, _ = block()
    refused(part.shell, part.faces(), 2)


def case_volumes_do_not_depend_on_the_cut():
    for end in (4, 12):
        part, _ = block()
        part.fillet(part.edges(parallel_to="Z"), 5)
        part.fillet(part.faces(normal="+Z")[0], end)
        part.shell(part.faces(normal="-Z")[0], 1.5)
        whole = part.volume
        part.box(60, 100, 60, at=(-30, 0), cut=True)
        part.box(100, 40, 60, at=(0, -20), cut=True)
        same(4 * part.volume / whole, 1, 1e-4)
