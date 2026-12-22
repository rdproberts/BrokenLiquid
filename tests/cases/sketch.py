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
