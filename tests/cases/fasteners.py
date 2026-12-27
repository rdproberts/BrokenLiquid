def with_holes(build, size=(60, 60, 20), name="plate.blpart"):
    """An assembly with a plate, 0 to `size[2]` in Z, and what `build(plate, its top)` makes in it."""
    part, _ = block(*size)
    build(part, part.faces(normal="+Z")[0])
    path = saved(part, name)
    a = bl.new_assembly()
    a.save(FOLDER + "a.blasm")
    return a, a.insert(path)


def bores(c):
    return c.faces(type="cylinder")


def clear(a):
    found = [(x.name, y.name, round(v, 2)) for x, y, v in a.interferences()]
    assert not found, found


def case_screws_are_no_longer_than_the_hole_is_deep():
    def build(p, top):
        p.hole(face=top, positions=[(-15, 0)], diameter=6.6, depth=8)
        p.hole(face=top, positions=[(15, 0)], kind="tapped", size="M6", depth=8)
    a, plate = with_holes(build)
    for hole in bores(plate):
        a.insert_standard("socket head", hole=hole)
    clear(a)


def case_length_is_worked_out_for_the_size_asked_for():
    a, plate = with_holes(lambda p, top: p.cylinder(6.6, 5, cut=True), (60, 60, 5))
    assert "M12x25" in a.insert_standard("socket head", "M12", hole=bores(plate)[0]).name


def case_screws_go_in_at_the_open_end():
    part, _ = block(60, 60, 20)
    part.hole(face=part.faces(normal="-Z")[0], positions=[(0, 0)], kind="tapped", size="M6", depth=15)
    a = bl.new_assembly()
    a.save(FOLDER + "under.blasm")
    plate = a.insert(saved(part, "under.blpart"))
    screw = a.insert_standard("socket head", hole=bores(plate)[0])
    assert screw.matrix[2][2] < 0
    clear(a)


def case_a_countersunk_head_is_flush():
    a, plate = with_holes(lambda p, top: p.hole(face=top, positions=[(0, 0)], kind="countersink", size="M6"), (60, 60, 10))
    screw = a.insert_standard("ISO 10642", hole=bores(plate)[0])
    same(screw.position[2], 10, 0.2)
    clear(a)


def case_the_hole_picked_is_the_one_used():
    def build(p, top):
        p.box(50, 80, 30, on=p.plane("Front", 10), at=(5, 0), cut=True)
        for z, diameter in ((50, 9), (10, 6.6)):
            face = [f for f in p.faces(normal="+Z") if abs(f.center[2] - z) < 1e-6][0]
            p.hole(face=face, positions=[(0, 0)], diameter=diameter, depth=10)
    a, plate = with_holes(build, (60, 60, 50))
    upper = max(bores(plate), key=lambda f: f.center[2])
    screw = a.insert_standard("socket head", hole=upper)
    assert "M8" in screw.name and screw.position[2] >= 50, (screw.name, screw.position)


def case_bearings_fit_their_seat():
    def build(p, top):
        p.cylinder(40, 20, cut=True)
        p.cylinder(47, 14, on=top, cut=True, reverse=True)
    a, plate = with_holes(build)
    seat = max(bores(plate), key=lambda f: f.radius)
    bearing = a.insert_standard("ISO 15", "6204", hole=seat)
    z = bearing.position[2]
    same(sorted((z, z + 14 * bearing.matrix[2][2])), (6, 20), 0.01)
    clear(a)


def case_a_modelled_thread_is_a_tapped_hole():
    def build(p, top):
        p.cylinder(5, 20, cut=True)
        p.thread(p.faces(type="cylinder")[0], "M6x1")
    a, plate = with_holes(build)
    hole = bores(plate)[0]
    found = a.insert_standard("socket head", hole=hole)
    assert "M6" in found.name, found.name
    found.delete()
    a.insert_standard("socket head", "M6", 12, hole=hole)
    clear(a)


def case_a_nut_on_its_bolt_is_a_fit():
    a, plate = with_holes(lambda p, top: p.cylinder(6.6, 10, cut=True), (60, 60, 10))
    hole = bores(plate)[0]
    a.insert_standard("socket head", length=20, hole=hole, near=(0, 0, 100))
    a.insert_standard("nut", hole=hole, near=(0, 0, -100))
    clear(a)


def case_a_pin_in_a_tapped_hole_is_no_thread():
    a, plate = with_holes(lambda p, top: p.hole(face=top, positions=[(0, 0)], kind="tapped", size="M6"))
    a.insert_standard("ISO 8734", "6", 16, hole=bores(plate)[0])
    assert len(a.interferences()) == 1


def case_a_thread_in_a_plain_bore_of_its_core_size_is_a_clash():
    pitch = 1.75
    core = 12 - 2 * (5 * math.sqrt(3) / 16) * pitch
    bolt = bl.new_part()
    bolt.cylinder(12, 20)
    bolt.thread(bolt.faces(type="cylinder")[0], "M12x1.75")
    bolt = saved(bolt, "bolt.blpart")
    for bore in (core, core - 0.001):
        ring = bl.new_part()
        ring.cylinder(20, 7)
        ring.hole(face=ring.faces(normal="+Z")[0], positions=[(0, 0)], diameter=bore)
        a = bl.new_assembly()
        a.insert(bolt)
        a.insert(saved(ring, "ring.blpart"), at=(0, 0, 3.5))
        (_, _, volume), = a.interferences(threaded=True)
        same(volume, 98.7, 3)


def case_parts_of_one_sub_assembly_are_compared():
    part, _ = block(10, 10, 10)
    path = saved(part, "cube.blpart")
    inner = bl.new_assembly()
    inner.insert(path)
    inner.insert(path, at=(5, 0, 0))
    a = bl.new_assembly()
    a.insert(saved(inner, "inner.blasm"))
    (_, _, volume), = a.interferences()
    same(volume, 500, 1e-3)


def case_a_screw_is_as_long_as_the_stack():
    def plate(name, z, d=None, tapped=False):
        part = bl.new_part()
        part.box(40, 40, z)
        top = part.faces(normal="+Z")[0]
        if tapped:
            part.hole(face=top, positions=[(0, 0)], kind="tapped", size=d)
        elif d:
            part.hole(face=top, positions=[(0, 0)], diameter=d)
        return saved(part, name)

    def stack(*files):
        asm = bl.new_assembly()
        asm.save(FOLDER + "stack.blasm")
        z, placed = 0, []
        for path, height in files:
            c = asm.insert(path, at=(0, 0, z), fixed=True)
            placed.append(c)
            z += height
        top = placed[-1]
        hole = [f for f in top.faces(type="cylinder")][0]
        return asm, hole, z

    base, middle, cover = plate("base.blpart", 10, 6.6), plate("middle.blpart", 8, 6.6), plate("cover.blpart", 5, 6.6)
    asm, hole, z = stack((base, 10), (middle, 8), (cover, 5))
    screw = asm.insert_standard("ISO 4762", hole=hole, near=(0, 0, 100))
    assert "M6x30" in screw.name, screw.name  # 23 and room for a nut
    # Solid below: never longer than the way that is open.
    blind = plate("blind.blpart", 20)
    asm, hole, z = stack((blind, 20), (cover, 5))
    screw = asm.insert_standard("ISO 4762", hole=hole, near=(0, 0, 100))
    assert "M6x5" in screw.name, screw.name
    # Tapped below: the thread's screw, one and a half diameters into it.
    tapped = plate("tapped.blpart", 20, "M6", tapped=True)
    asm, hole, z = stack((tapped, 20), (middle, 8), (cover, 5))
    screw = asm.insert_standard("ISO 4762", hole=hole, near=(0, 0, 100))
    assert "M6x25" in screw.name, screw.name  # 13 + 9
    # Alone, as before.
    asm, hole, z = stack((cover, 5))
    assert "M6x12" in asm.insert_standard("ISO 4762", hole=hole, near=(0, 0, 100)).name
    # Longer than any there is: said, not kept quiet.
    import warnings
    thick = plate("thick.blpart", 90, 6.6)
    asm, hole, z = stack((thick, 90), (cover, 5))
    with warnings.catch_warnings(record=True) as told:
        warnings.simplefilter("always")
        asm.insert_standard("ISO 4762", hole=hole, near=(0, 0, 100))
    assert any("does not reach" in str(w.message) for w in told), [str(w.message) for w in told]


def case_inch_lengths_are_inches_however_written():
    a = bl.new_assembly()
    a.save(FOLDER + "inch.blasm")
    for text, inches in (("1-1/2", 1.5), ("1.5", 1.5), ("1.25", 1.25), ("4", 4)):
        screw = a.insert_standard("ASME B18.3", "1/4-20", text)
        same((-bl.open(screw.path).bounds[0][2] - 6.35) / 25.4, inches, 0.02)


def case_a_countersunk_screw_goes_in_at_the_countersink():
    part, base = block(40, 40, 10)
    part.hole(face=base.start_cap, positions=[(0, 0)], kind="countersink", size="M6")
    a = bl.new_assembly()
    a.save(FOLDER + "under.blasm")
    plate = a.insert(saved(part, "under.blpart"))
    screw = a.insert_standard("ISO 10642", hole=bores(plate)[0])
    same(screw.position[2], 0, 0.2)
    clear(a)
    same(a.insert_standard("ISO 4032", hole=bores(plate)[0]).position[2], 10)  # a nut: still the upper end


def case_a_screw_goes_in_from_outside_the_stack():
    def plate(name, z, d, **kw):
        part = bl.new_part()
        part.box(40, 40, z)
        part.hole(face=part.faces(normal="+Z")[0], positions=[(0, 0)], **(kw or {"diameter": d}))
        return saved(part, name)

    clear_hole, tapped = plate("outer.blpart", 8, 6.6), plate("inner.blpart", 20, None, kind="tapped", size="M6")
    lid = plate("lid.blpart", 12, None, kind="counterbore", size="M6")
    for files, top, seat in (((clear_hole, clear_hole, clear_hole), 24, 24), ((tapped, clear_hole, clear_hole), 36, 36),
                             ((clear_hole, lid), 20, None)):
        a = bl.new_assembly()
        a.save(FOLDER + "outside.blasm")
        z, placed = 0, []
        for file in files:
            placed.append(a.insert(file, at=(0, 0, z), fixed=True))
            z += 20 if file == tapped else 12 if file == lid else 8
        for one in placed[:-1]:  # whichever is given
            screw = a.insert_standard("ISO 4762", hole=bores(one)[0])
            same(screw.position[2], 20 if seat is None else seat + 6, 0.7)  # the top of its head
            length = float(screw.name.split("x")[1].split("<")[0].split()[0])
            assert length > top - 20 or files[0] == tapped, screw.name
            screw.delete()


def case_a_changed_standard_part_is_a_choice():
    a = bl.new_assembly()
    a.save(FOLDER + "changed.blasm")
    first = a.insert_standard("ISO 4762", "M6", 20)
    path = first.path
    part = bl.open(path)
    right = part.volume
    part.box(30, 30, 30, at=(40, 0))
    part.save()
    part.close()
    changed = os.path.getmtime(path)
    assert "was changed" in told(lambda: a.insert_standard("ISO 4762", "M6", 20))
    fresh = a.insert_standard("ISO 4762", "M6", 20, if_changed="new")
    again = a.insert_standard("ISO 4762", "M6", 20, if_changed="new")
    assert fresh.path == again.path != path and not fresh.message, (fresh.path, path)
    same(bl.open(fresh.path).volume, right, 1e-3)
    assert os.path.getmtime(path) == changed
    made = a.insert_standard("ISO 4762", "M6", 20, if_changed="replace")
    assert made.path == path
    same(bl.open(path).volume, right, 1e-3)
    assert not told(lambda: a.insert_standard("ISO 4762", "M6", 20))
    assert "replace" in refused(a.insert_standard, "ISO 4762", "M6", 20, if_changed="keep")
