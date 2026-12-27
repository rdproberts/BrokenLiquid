def flat(part, x0=-20, x1=20):
    outline = part.sketch()
    outline.rectangle((x0, -10), (x1, 10))
    part.planar_surface(outline)


def case_knitting_refuses_what_overlaps():
    part = bl.new_part()
    flat(part)
    flat(part)
    refused(part.knit_surface, part.bodies, solid=True)
    part = bl.new_part()
    flat(part)
    part.patch_surface(part.bodies[0].edges(), points=[(10, 0, 5), (-10, 0, -5)])
    refused(part.knit_surface, part.bodies, solid=True)
    part = bl.new_part()
    flat(part, -20, 2)
    flat(part, 0, 10)
    refused(part.knit_surface, part.bodies)
    part = bl.new_part()
    flat(part, -20, 0)
    flat(part, 0, 10)
    part.knit_surface(part.bodies)
    same(part.bodies[0].area, 600)


def case_an_arc_extends_at_most_to_a_full_turn():
    for more, fits in ((200, True), (250, False), (330, False)):
        part = bl.new_part()
        arc = part.sketch()
        arc.arc((0, 0), (50, 0), (0, 50))
        part.extruded_surface(arc, 30)
        end = [e for e in part.edges(type="line") if abs(e.start[0]) < 1e-6][0]
        if fits:
            part.extend_surface(end, more)
            same(part.bodies[0].area, 30 * (25 * math.pi + more), 1e-3)
        else:
            refused(part.extend_surface, end, more)


def case_bridges_tangent_to_both_sides():
    part = bl.new_part()
    for x0, x1, z in ((-30, -10, 0), (10, 30, 10)):
        line = part.sketch(on="Top")
        line.line((x0, -z), (x1, -z))
        part.extruded_surface(line, 40)
    rails = [[e for e in b.edges() if abs(abs(e.middle[0]) - 10) < 1e-6][0] for b in part.bodies]
    part.boundary_surface(rails, tangent=part.faces())
    low, high = part.bodies[-1].bounds
    same((low[0], high[0], low[2], high[2]), (-10, 10, 0, 10), 1e-3)


def case_a_patch_on_a_steep_wall_is_a_cap():
    for lean in (30, 10, 0):
        a = math.radians(lean)
        part = bl.new_part()
        wall = part.sketch(on="Top")
        wall.line((20 + 30 * math.sin(a), 0), (20, 30 * math.cos(a)))
        part.revolved_surface(wall, "Z")
        bottom = part.bodies[0].bounds[0][2]
        top = bottom if bottom < -1 else 30 * math.cos(a)
        rim = [e for e in part.edges(type="circle") if abs(e.center[2] - top) < 1e-6]
        part.patch_surface(rim, tangent=part.faces())
        low, high = part.bodies[-1].bounds
        same(high[2] - low[2], 20 * math.tan(math.pi / 4 - a / 2), 0.5)


def case_offsets_stop_at_the_centre_of_a_round():
    for by, fits in ((15, True), (25, False)):
        part = bl.new_part()
        arc = part.sketch()
        arc.arc((0, 0), (20, 0), (0, 20))
        part.extruded_surface(arc, 30)
        inwards = [r for r in (False, True) if fits_inside(part, by, r)]
        assert len(inwards) == (2 if fits else 1), (by, inwards)


def fits_inside(part, by, reverse):
    try:
        part.thicken_surface(part.bodies[0], by, reverse=reverse).delete()
        return True
    except bl.Error:
        return False


def case_trims_along_seams():
    part = bl.new_part()
    ring = part.sketch(on="Top")
    ring.circle((0, 0), 20)
    part.extruded_surface(ring, 60)
    part.trim_surface(part.bodies[0], "Front", [1])
    same(part.bodies[0].area, 20 * math.pi * 60, 1e-3)
    part = bl.new_part()
    flat(part, -20, 0)
    flat(part, 0, 30)
    part.knit_surface(part.bodies)
    part.trim_surface(part.bodies[0], "Right", [1])
    same(part.bodies[0].area, 400)


def case_a_sketch_far_from_the_sheet_trims_it():
    part = bl.new_part()
    arc = part.sketch(on="Top")
    arc.arc((0, 0), (50, 0), (-50, 0))
    part.extruded_surface(arc, 60, depth2=60)
    cutter = part.sketch()
    cutter.polyline([(1.6, 10.1), (-9.6, -3.7), (8.0, -6.4)], closed=True)
    part.trim_surface(part.bodies[0], cutter, [1])
    same(part.bodies[0].area, 136.92, 0.01)


def case_untrimming_goes_back_one_trim_at_a_time():
    part = bl.new_part()
    outline = part.sketch()
    outline.rectangle((-50, -30), (50, 30))
    part.planar_surface(outline)
    part.trim_surface(part.bodies[0], "Right", [1])
    part.trim_surface(part.bodies[0], "Top", [1])
    for area in (3000, 6000):
        part.untrim_surface(part.bodies[0].faces()[0])
        same(part.bodies[0].area, area)


def case_thick_walls_round_a_crease():
    part = bl.new_part()
    profiles = []
    points = [(50, 0), (46, -20), (0, -50), (-46, -20), (-50, 0)]
    for x in (0, 200):
        profile = part.sketch(on=part.plane("Right", x) if x else "Right")
        profile.spline(points)
        profiles.append(profile)
    part.lofted_surface(profiles)
    end = part.sketch(on="Right")
    end.spline(points)
    end.line((50, 0), (-50, 0))
    part.planar_surface(end)
    part.knit_surface(part.bodies)
    for reverse in (False, True):
        made = part.thicken_surface(part.bodies[0], 4, reverse=reverse)
        assert 120000 < part.volume < 165000, part.volume
        made.delete()


def case_ellipses_are_exact():
    part = bl.new_part()
    outline = part.sketch(on="Top")
    outline.ellipse((0, 0), (200, 0), 120)
    part.extruded_surface(outline, 34)
    top = [e for e in part.edges() if e.start[1] > 33.9 and e.end[1] > 33.9]
    part.ruled_surface(top, 20, face=part.faces()[0])
    part.knit_surface(part.bodies)
    part.thicken_surface(part.bodies[0], 4)
    solid = bl.new_part()
    outline = solid.sketch()
    outline.ellipse((5, 3), (25, 3), 12)
    solid.extrude(outline, 10)
    same(solid.volume, math.pi * 20 * 12 * 10, 1e-6)
    half = bl.new_part()
    outline = half.sketch()
    outline.ellipse((0, 0), (20, 0), 12, start=(0, -12), end=(0, 12))
    outline.line((0, 12), (0, -12))
    half.extrude(outline, 10)
    same(half.volume, math.pi * 20 * 12 * 5, 1e-6)


def case_a_whole_tube_is_thickened():
    part = bl.new_part()
    part.cylinder(90, 72)
    part.offset_surface(part.faces(radius=45)[0], 2)
    part.thicken_surface(part.bodies[-1], 1.2, both=True)
    part = bl.open(saved(part, "tube.blpart"))
    part.rebuild()
    all_ok(part)
    same(part.bodies[-1].volume, 2 * math.pi * 47 * 72 * 1.2, 0.01)


def case_a_straight_funnel_is_thickened():
    for width, both, reverse in ((1.5, True, False), (1.5, False, True), (3, False, False)):
        part = bl.new_part()
        low, high = part.sketch(), part.sketch(on=part.plane("Front", 65))
        low.rectangle_center((0, 0), 44, 34)
        high.rectangle_center((0, 0), 110, 84)
        part.lofted_surface([low, high], ruled=True)
        area = part.bodies[0].area
        part.thicken_surface(part.bodies[0], width, both=both, reverse=reverse)
        all_ok(part)
        same(part.volume / (area * width), 1, 0.06)


def case_an_offset_wall_keeps_its_circles():
    part = bl.new_part()
    part.cylinder(90, 72)
    part.offset_surface(part.faces(radius=45)[0], 2)
    rims = part.bodies[-1].edges(radius=47)
    assert len(rims) == 2, part.bodies[-1].edges()
    same(sorted(e.center[2] for e in rims), [0, 72])
    part.extend_surface([max(rims, key=lambda e: e.center[2])], 8)
    same(part.bodies[-1].area, 2 * math.pi * 47 * 80, 0.01)


def rails(part, y, z=30):
    one, two = part.sketch(on=part.plane("Front", -z)), part.sketch(on=part.plane("Front", z))
    one.line((-40, -y), (40, y))
    two.line((-40, y), (40, -y))
    return [one, two]


def case_which_ends_of_two_rails_are_joined_is_kept():
    def side(part):  # of the edges between the rails, from which to which side
        edge = next(e for e in part.edges() if abs(e.start[2] - e.end[2]) > 30)
        return round(abs(edge.start[0] - edge.end[0]))

    for ends, sides in (("nearest", (0, 80)), ("same", (0, 0)), ("opposite", (80, 80))):
        for y, want in zip((39, 41), sides):
            part = bl.new_part()
            part.boundary_surface(rails(part, y), ends=ends)
            assert side(part) == want, (ends, y, side(part))
            again = bl.open(saved(part, f"rails{ends}{y}.blpart"))
            again.rebuild()
            assert side(again) == want
    part = bl.new_part()
    assert "a small change" in told(lambda: part.boundary_surface(rails(part, 40.001)))
    assert "nearest" in refused(part.boundary_surface, rails(part, 20), ends="far")


def case_sheets_just_as_far_apart_as_allowed_are_knit():
    def sheets(gap):
        part = bl.new_part()
        for x0, x1 in ((-25, 0), (gap, 50)):
            outline = part.sketch()
            outline.rectangle((x0, -20), (x1, 20))
            part.planar_surface(outline)
        return part

    for tolerance in (0.0001, 0.001, 0.01, 0.1):
        part = sheets(tolerance)
        part.knit_surface(part.bodies, tolerance=tolerance)
        assert len(part.bodies) == 1
    part = sheets(0.03)
    why = refused(part.knit_surface, part.bodies, tolerance=0.01)
    assert "0.03 mm apart" in why and "0.01 mm" in why, why
