def case_a_negative_diameter_is_refused():
    part = bl.new_part()
    s = part.sketch()
    circle = s.circle((0, 0), radius=5)
    size = s.dimension(circle, 10)
    refused(setattr, size, "value", -10)
    same(circle.radius, 5)
    bl.open(saved(part, "circle.blpart"))


def case_an_angle_keeps_its_side():
    s = bl.new_part().sketch()
    base = s.line((0, 0), (20, 0))
    s.fix(base)
    arm = s.line(base.start, (10, 10))
    s.dimension(arm, 10)
    angle = s.dimension(base, arm)
    for value in (179.999, 45, 0.001, 90):
        angle.value = value
        assert arm.end.xy[1] >= 0, (value, arm.end.xy)
    same(arm.end.xy, (0, 10))


def case_shapes_join_the_points_they_are_given():
    part = bl.new_part()
    for make, where in (
        (lambda s, p: s.rectangle(p, (30, 30)), lambda r: r.bottom.start),
        (lambda s, p: s.slot(p, (25, 7), 4), lambda r: r[0].center),
        (lambda s, p: s.polygon(p, (9, 7), 5), lambda r: r[-1].center),
        (lambda s, p: s.point(p), lambda r: r),
        (lambda s, p: s.line(p, (30, 30)), lambda r: r.start),
        (lambda s, p: s.circle(p, radius=3), lambda r: r.center),
    ):
        s = part.sketch()
        p = s.point((5, 7))
        made = make(s, p)
        s.dimension(s.origin, p, direction="horizontal").value = 50
        same(where(made).xy[0], 50)


def case_relations_that_leave_nothing_are_refused():
    part = bl.new_part()
    s = part.sketch()
    line = s.line((0, 0), (10, 2))
    s.horizontal(line)
    refused(s.vertical, line)
    same(line.length, 10, 0.5)
    refused(s.coincident, line.start, line.end)
    same(line.length, 10, 0.5)
    for name in ("tangent", "concentric", "parallel", "equal", "collinear"):
        s = part.sketch()
        item = s.circle((3, 3), radius=3) if name in ("tangent", "concentric") else s.line((0, 0), (10, 0))
        refused(getattr(s, name), item, item)


def case_curves_without_length_are_refused():
    s = bl.new_part().sketch()
    refused(s.line, (1, 1), (1, 1))
    refused(s.arc, (0, 0), (5, 0), (5, 0))
    refused(s.ellipse, (0, 0), (10, 0), 3, start=(1, 0), end=(1, 0))
    refused(s.spline, [(1, 1), (1, 1)])
    assert not s.curves


def case_offsets_of_nothing_are_refused():
    s = bl.new_part().sketch()
    r = s.rectangle((0, 0), (40, 20))
    refused(s.offset, r.lines, 0)
    refused(s.offset, r.lines, NAN)
    assert len(s.curves) == 4


def case_found_relations_leave_short_lines():
    s = bl.new_part().sketch()
    lines = s.polyline([(0, 0), (40, 0), (40, 19.9), (39.9, 20), (0, 20)], closed=True)
    s.add_found_relations(0.2)
    assert min(x.length for x in lines) > 0.1


def case_a_rounded_seed_keeps_its_pattern():
    part, s = plate()
    r = s.rectangle((30, -4), (40, 4))
    s.circular_pattern(r.lines, count=4)
    part.extrude(s, 2, cut=True)
    s.fillet(r.bottom.end, 2)
    same((80000 - part.volume) / 2, 4 * (80 - (4 - math.pi)), 1e-3)
    all_ok(part)


def case_pattern_counts_have_one_limit():
    s = bl.new_part().sketch()
    refused(s.linear_pattern, s.circle((0, 0), 1), 3, 200, count2=200)
    row = s.linear_pattern(s.circle((0, -10), 1), 3, 2)
    refused(setattr, row, "count", 10**6)
    row.count = 1000
    refused(setattr, row, "count2", 11)
    assert len(row.copies) == 999


def case_a_refused_relation_changes_nothing():
    s = bl.new_part().sketch()
    line = s.line((0, 0), (30, 5))
    refused(s.horizontal, line, bl.new_part().sketch().line((0, 0), (1, 1)))
    same(line.end.xy, (30, 5))


def case_deleted_things_say_so():
    s = bl.new_part().sketch()
    line = s.line((0, 0), (10, 0))
    size = s.dimension(line, 10)
    line.delete()
    for read in (lambda: line.type, lambda: line.length, lambda: size.name, lambda: size.value, line.delete):
        refused(read)
    s.circle((50, 50), 3)
    refused(lambda: line.type)


def case_offsets_follow_their_source():
    s = bl.new_part().sketch()
    hole = s.circle((0, 0), 10)
    size = s.dimension(hole, 20)
    ring = s.offset([hole], 3)[0]
    size.value = 30
    same(ring.radius, 18)


def case_text_no_font_can_draw_is_refused():
    s = bl.new_part().sketch()
    assert "U+50000" in refused(s.text, "A\U00050000", at=(0, 0), height=5)
    assert "Devanagari" in refused(s.text, "\u0928", at=(0, 0), height=5)
    words = s.text("AB", at=(0, 0), height=5)
    refused(setattr, words, "words", "\U00050000")
    assert words.words == "AB" and len(s.curves) == len(words.curves)


def case_arabic_is_joined_and_solid():
    for words in ("\u0627\u0644\u0633\u0644\u0627\u0645", "\u062d\u0627", "\u062d\u0644"):
        for y in (0, 20, 33):
            part = bl.new_part()
            s = part.sketch()
            s.text(words, at=(1.7, y), height=10)
            part.extrude(s, 1)
            all_ok(part)
            assert part.volume > 5


def case_many_things_are_deleted_in_one_step():
    part = bl.new_part()
    s = part.sketch()
    lines = [s.line((0, i), (10, i)) for i in range(6)]
    hole = s.circle((30, 0), 4)
    row = s.linear_pattern([hole], count=5, spacing=10)
    circles = lambda: [c for c in s.curves if c.type == "circle"]
    assert len(circles()) == 5
    s.delete(lines[1:4], lines[5], circles()[1:3])
    assert len(s.curves) == 2 + 3
    part.undo()  # all of it is one step
    assert len(s.curves) == 6 + 5
    s.delete(row)
    assert len(circles()) == 1
    refused(s.delete)
    refused(s.delete, "Line1")
    refused(part.sketch().delete, lines[0])
    assert len(s.curves) == 7


def case_one_dimension_drives_an_offset():
    part = bl.new_part()
    s = part.sketch()
    r = s.rectangle((0, 0), (40, 30))
    s.fix(r.bottom)
    s.fix(r.right)
    s.offset(r.lines, 3)
    size, = s.dimensions
    size.value = 5
    corners = [e.xy for c in s.curves[4:] for e in (c.start, c.end)]
    xs, ys = zip(*corners)
    same((min(xs), min(ys), max(xs), max(ys)), (-5, -5, 45, 35))


def case_an_import_says_what_it_left_out():
    import tempfile
    import warnings
    with tempfile.TemporaryDirectory() as folder:
        path = os.path.join(folder, "notes.dxf")
        with open(path, "w") as f:
            f.write("\n".join(["0", "SECTION", "2", "ENTITIES", "0", "CIRCLE", "10", "0", "20", "0", "40", "3",
                               "0", "TEXT", "1", "Hello", "0", "MTEXT", "1", "there", "0", "HATCH", "0", "ENDSEC", "0", "EOF", ""]))
        with warnings.catch_warnings(record=True) as said:
            warnings.simplefilter("always")
            bl.new_part().sketch("Front").import_dxf(path)
        assert len(said) == 1 and "1 hatch, 2 text" in str(said[0].message), [str(w.message) for w in said]
        with warnings.catch_warnings(record=True) as said:
            warnings.simplefilter("always")
            bl.open(path)
        assert len(said) == 1 and "2 text" in str(said[0].message), [str(w.message) for w in said]


def case_equations_set_sketch_patterns():
    part = bl.new_part()
    s = part.sketch()
    row = s.linear_pattern([s.circle((0, 0), 4)], count=3, spacing=10)
    ring = s.circular_pattern([s.circle((0, 60), 4)], count=4, center=(0, 40))
    circles = lambda: [c for c in s.curves if c.type == "circle"]
    names = [f"{s.name}.{p.name}" for p in (row, ring)]
    values = part.values
    same(values[names[0] + ".Count"], 3)
    same(values[names[0] + ".Spacing"], 10)
    same(values[names[1] + ".Count"], 4)
    part.set_value(names[0] + ".Count", 5)
    part.set_value(names[0] + ".Spacing", 7)
    assert len(circles()) == 5 + 4
    same(max(c.center.xy[0] for c in circles()), 28)
    part.set_value(names[0] + ".Count", 1)  # as an equation may come to
    assert len(circles()) == 1 + 4
    part.set_value(names[0] + ".Count", 2)
    assert len(circles()) == 2 + 4
    refused(part.set_value, names[1] + ".Count", 0)
    refused(part.set_value, names[1] + ".Count", 1e9)
    refused(s.linear_pattern, [s.line((0, 0), (3, 3))], count=1, spacing=10)
    again = bl.open(saved(part, "pattern-sizes.blpart"))
    assert len([c for c in again.sketches[0].curves if c.type == "circle"]) == 6


def case_outlines_along_each_other_are_joined():
    def volume(*shapes):
        part = bl.new_part()
        s = part.sketch()
        for x0, y0, x1, y1 in shapes:
            s.rectangle((x0, y0), (x1, y1))
        part.extrude(s, 1)
        all_ok(part)
        return part.volume
    same(volume((0, 0, 20, 10), (10, 0, 30, 10)), 300, 1e-6)
    same(volume((0, 0, 20, 10), (10, 0, 30, 5)), 250, 1e-6)  # one side on one line, the others not
    same(volume((0, 0, 20, 10), (0, 0, 20, 10)), 200, 1e-6)
    same(volume((0, 0, 20, 10), (20, 0, 40, 10)), 400, 1e-6)  # side by side
    for times in (2, 3):
        part = bl.new_part()
        s = part.sketch()
        for _ in range(times):
            s.circle((0, 0), 5)
        part.extrude(s, 1)
        same(part.volume, 25 * math.pi, 1e-6)
        assert len(part.bodies) == 1


def case_letters_that_overlap_are_one_shape():
    def word(letters, step, apart):
        part = bl.new_part()
        s = part.sketch()
        for i, letter in enumerate(letters):
            if apart and i:
                s = part.sketch()
            s.text(letter, at=(i * step + apart * i, apart * i), height=10, font="Arial")
            if apart:
                part.extrude(s, 1)
        if not apart:
            part.extrude(s, 1)
        return part.volume
    for letters in ("MM", "ZZ", "PD", "44"):
        same(word(letters, 3, 0), word(letters, 3, 1e-4), 0.05)


def away(p, a, b):
    """How far a point is from a line between two others."""
    t = ((p[0] - a[0]) * (b[0] - a[0]) + (p[1] - a[1]) * (b[1] - a[1])) / math.dist(a, b) ** 2
    t = max(0, min(1, t))
    return math.dist(p, (a[0] + t * (b[0] - a[0]), a[1] + t * (b[1] - a[1])))


def case_an_offset_past_the_middle_is_refused():
    waist = [(0, 0), (20, 0), (20, 8), (30, 8), (30, 0), (50, 0), (50, 20), (30, 20), (30, 12), (20, 12), (20, 20), (0, 20)]
    ladder = [(0, 0), (10, 0), (10, 15), (30, 15), (30, 0), (40, 0), (40, 40), (30, 40), (30, 25), (10, 25), (10, 40), (0, 40)]
    steps = [(0, 0), (45, 0), (45, 14), (38, 14), (38, 11), (25, 11), (25, 28), (17, 28), (17, 34), (0, 34)]
    part = bl.new_part()
    # Refused where nothing is left, or more than one outline.
    for outline, distance in ((waist, -12), (waist, -3), (ladder, -7), (ladder, -12)):
        s = part.sketch()
        lines = list(s.polyline(outline, closed=True))
        refused(s.offset, lines, distance)
        assert len(s.curves) == len(lines)

    # And where some of it goes, what is left is as far from the shape everywhere.
    room = [(0, 0), (40, 0), (40, -12), (60, -12), (60, 30), (40, 30), (40, 18), (24, 18), (24, 24), (0, 24)]
    for outline, distance, count in ((waist, -1.5, 12), (ladder, -4, 12), (steps, 2, 10), (steps, -2, 10), (steps, 15, 8),
                                     (room, -7, 10), (room, 7, 10), (room, 9, 8)):
        s = part.sketch()
        made = s.offset(list(s.polyline(outline, closed=True)), distance)
        assert len(made) == count, (distance, len(made))
        for line in made:
            a, b = line.start.xy, line.end.xy
            for k in range(9):
                p = (a[0] + (b[0] - a[0]) * k / 8, a[1] + (b[1] - a[1]) * k / 8)
                assert min(away(p, x, y) for x, y in zip(outline, outline[1:] + outline[:1])) > abs(distance) - 1e-5


def case_a_text_has_words():
    s = bl.new_part().sketch()
    text = s.text("BL", at=(0, 0))
    for nothing in ("", "  \n"):
        refused(setattr, text, "words", nothing)
    assert text.words == "BL"


def case_an_offset_as_long_as_a_side_stays_closed():
    # A side the offset uses up, or doubles, leaves the outline whole.
    step = [(0, 0), (30, 0), (30, 10), (25, 10), (25, 15), (0, 15)]
    notch = [(0, 0), (40, 0), (40, 20), (25, 20), (25, 15), (15, 15), (15, 20), (0, 20)]
    for outline, distance in ((step, -5), (step, 5), (notch, -5), (notch, 5), (notch, 10)):
        s = bl.new_part().sketch()
        made = s.offset(list(s.polyline(outline, closed=True)), distance)
        ends = [(line.start.xy, line.end.xy) for line in made]
        for i, own in enumerate(ends):
            for p in own:
                assert min(math.dist(p, q) for j, other in enumerate(ends) if j != i for q in other) < 1e-6, (outline, distance)
                assert min(away(p, a, b) for a, b in zip(outline, outline[1:] + outline[:1])) > abs(distance) - 1e-5


def case_an_offset_past_a_corner_radius_is_sharp():
    # What is left of a rounded outline is that of the sharp one, whether the corners turn out or in.
    plate = [(0, 0), (60, 0), (60, 40), (0, 40)]
    ell = [(0, 0), (60, 0), (60, 20), (25, 20), (25, 50), (0, 50)]
    skew = [(3, 1), (57.3, -4.2), (61.7, 38.4), (31.2, 21.9), (-2.4, 41.3)]
    for outline, turned in ((plate, 0), (ell, 0), (ell, 33.7), (skew, 0), (skew, 71.3)):
        a = math.radians(turned)
        at = [(x * math.cos(a) - y * math.sin(a), x * math.sin(a) + y * math.cos(a)) for x, y in outline]
        inner = [i for i, (p, q, r) in enumerate(zip(at[-1:] + at[:-1], at, at[1:] + at[:1]))
                 if (q[0] - p[0]) * (r[1] - q[1]) < (q[1] - p[1]) * (r[0] - q[0])]
        for distance in (-3, -3.01, -4.2, -6.5):
            volumes = []
            for radius in (None, 3):
                part = bl.new_part()
                s = part.sketch()
                source = list(s.polyline(at, closed=True))
                corners = [line.start for line in source]
                for i, corner in enumerate(corners):
                    if radius and i not in inner:
                        source.append(s.fillet(corner, radius))
                made = s.offset(source, distance)
                assert len(made) == len(at), (outline, turned, distance)
                for curve in source:
                    curve.construction = True
                part.extrude(s, 1)
                volumes.append(part.volume)
            same(volumes[1], volumes[0], 1e-5)
            # With the corners that turn in rounded too, those stay round: r + distance.
            if inner:
                part = bl.new_part()
                s = part.sketch()
                source = list(s.polyline(at, closed=True))
                for corner in [line.start for line in source]:
                    source.append(s.fillet(corner, 3))
                made = s.offset(source, distance)
                assert len(made) == len(at) + len(inner), (outline, turned, distance)
                same([c.radius for c in made if "arc" in str(c.type).lower()], [3 - distance] * len(inner), 1e-6)


def case_an_offset_that_touches_itself_is_refused():
    # Two squares that share a corner and no more are not one outline.
    outline = [(16, 8), (32, 8), (32, 16), (24, 16), (24, 32), (8, 32), (8, 16), (0, 16), (0, 0), (16, 0)]
    s = bl.new_part().sketch()
    refused(s.offset, list(s.polyline(outline, closed=True)), -4)


def case_an_offset_keeps_the_main_part_when_a_limb_all_but_closes():
    # The limbs on the left are 10 wide: with 5 they are gone, and just before that they are too narrow to count.
    outline = [(0, -22), (10, -22), (10, -15), (15, -15), (15, -22), (20, -22), (20, 25), (15, 25), (15, 5), (10, 5), (10, 25), (0, 25)]
    for distance in (-4.9995, -4.9999, -5, -5.0005):
        part = bl.new_part()
        s = part.sketch()
        lines = list(s.polyline(outline, closed=True))
        s.offset(lines, distance)
        for line in lines:
            line.construction = True
        part.extrude(s, 1)
        same(part.volume, 100, 0.05)


def case_a_curve_that_was_undone_deletes_no_other():
    part = bl.new_part()
    s = part.sketch()
    old = s.circle((-20, 0), 15)
    part.undo()
    new = s.circle((20, 0), 4)
    refused(s.delete, old)
    assert len(s.curves) == 1 and new.radius == 4
    part.undo()
    part.redo()
    assert len(s.curves) == 1
    s.delete(s.curves[0])
    assert not s.curves


def case_long_loose_outlines_are_offset():
    import time
    part = bl.new_part()
    s = part.sketch()
    outline = s.polyline([((100 + 4 * math.sin(5 * a)) * math.cos(a), (100 + 4 * math.sin(5 * a)) * math.sin(a))
                          for a in (2 * math.pi * i / 400 for i in range(400))], closed=True)
    began = time.time()
    assert len(s.offset(outline, 1)) == 400 and len(s.offset(outline, -1)) == 400
    s.dimension(outline[0])
    assert s.status == "under defined"
    assert time.time() - began < 6, time.time() - began  # took 20 s and more
