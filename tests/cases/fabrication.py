def bar(path, section="SHS 40x40x3", on="Front", **kw):
    part = bl.new_part()
    sketch = part.sketch(on)
    for line in path:
        sketch.line(*line)
    part.structural_member(sketch, section, **kw)
    return part


def shared(part, i, j):
    """The volume two bodies have in common."""
    try:
        both = part.combine(part.bodies[i], part.bodies[j], op="common", keep_tools=True)
    except bl.Error:
        return 0
    volume = part.bodies[i].volume
    both.delete()
    return volume


def case_a_bent_bar_is_as_long_as_its_middle():
    for at, radius in (((20, 0), 320), ((0, 0), 300), ((-20, 0), 280)):
        part = bl.new_part()
        arc = part.sketch("Front")
        arc.arc((0, 0), (300, 0), (0, 300))
        part.structural_member(arc, "SHS 40x40x3", at=at)
        same(part.bodies[0].length, radius * math.pi / 2, 1e-6)


def case_copies_are_on_the_cut_list():
    part = bar([((0, 0), (600, 0))])
    part.linear_pattern([part.bodies[0]], "Z", 200, 3)
    part.move(part.bodies[0], by=(0, 300, 0), copy=True)
    part.mirror("Top", bodies=[part.bodies[-1]])
    assert [(r["length"], r["count"]) for r in part.cut_list()] == [(600, len(part.bodies))], part.cut_list()
    assert len(part.bodies) == 5
    part.end_cap(part.bodies[2], 3)
    assert "copy" in refused(part.trim_extend, part.bodies[2], part.bodies[0])


def case_the_cut_list_follows_a_cut_and_a_scale():
    part = bar([((0, 0), (600, 0))])
    notch = part.sketch("Front")
    notch.circle((300, 0), 5)
    part.cut(notch, mid_plane=True, depth=200)
    same(part.cut_list()[0]["length"], 600)
    end = part.sketch("Front")
    end.polyline([(380, -50), (480, 50), (900, 50), (900, -50)], closed=True)
    part.cut(end, mid_plane=True, depth=200)
    row = part.cut_list()[0]
    same((row["length"], row["angle1"], row["angle2"]), (450, 0, 45), 1e-4)
    part.scale([part.bodies[0]], 2)
    same(part.cut_list()[0]["length"], 900, 1e-4)
    part.scale([part.bodies[0]], (1, 2, 1))
    assert not part.cut_list() and part.features[-1].state == "warning"


def case_corners_meet_whichever_way_the_lines_run():
    for section in ("L 25x25x3", "L 50x30x4"):
        volumes = []
        for second in (((0, 0), (0, 400)), ((0, 400), (0, 0))):
            part = bar([((600, 0), (0, 0)), second], section)
            volumes.append(part.volume)
            assert shared(part, 0, 1) < 1e-3
            assert part.minimum_distance(part.bodies[0], part.bodies[1])["distance"] < 1e-6
        same(volumes[0], volumes[1], 1e-3)


def case_three_members_share_a_corner():
    for joint in ("mitre", "first", "second"):
        part = bl.new_part()
        rails, leg = part.sketch("Top"), part.sketch("Front")
        rails.line((0, 0), (600, 0))
        rails.line((0, 0), (0, 400))
        leg.line((0, 0), (0, -500))
        part.structural_member([rails, leg], "SHS 40x40x3", corner=joint)
        for i, j in ((0, 1), (0, 2), (1, 2)):
            assert shared(part, i, j) < 1e-3, (joint, i, j)
            assert part.minimum_distance(part.bodies[i], part.bodies[j])["distance"] < 1e-6
    # Where two run on in one line the third stops at their side.
    part = bar([((-300, 0), (0, 0)), ((0, 0), (300, 0)), ((0, 0), (0, 200))])
    assert sorted(round(b.length, 6) for b in part.bodies) == [180, 300, 300]


def case_ends_at_any_angle_are_square():
    for degrees in range(0, 360, 15):
        a = math.radians(degrees)
        part = bar([((0, 0), (500 * math.cos(a), 500 * math.sin(a)))])
        part.end_cap(part.bodies[0], 3)
        same(part.cut_list()[0]["angle1"], 0, 1e-9)


def case_gussets_sit_on_the_members():
    part = bar([((600, 0), (0, 0)), ((0, 0), (0, 400))], "I 100x55")
    part.gusset(part.bodies[0], part.bodies[1], 80, 3)
    for i in (0, 1):
        assert part.minimum_distance(part.bodies[2], part.bodies[i])["distance"] < 1e-6
        assert shared(part, 2, i) < 1e-3
    apart = bar([((500, 0), (900, 0)), ((0, 500), (0, 900))])
    refused(apart.gusset, apart.bodies[0], apart.bodies[1], 80, 5)
    corner = bar([((400, 0), (0, 0)), ((0, 0), (0, 400))])
    refused(corner.gusset, corner.bodies[0], corner.bodies[1], 2000, 5)
    refused(corner.gusset, corner.bodies[0], corner.bodies[1], 80, 5, position=500)


def case_a_groove_is_where_the_hook_is():
    for scale in (1, 2):
        part = bl.new_part()
        part.box(60, 40, 5)
        part.box(60, 40, 20, on=part.plane("Front", 5.5), merge=False)
        top = max(part.bodies[0].faces(normal="+Z"), key=lambda f: f.center[2])
        hook = part.snap_hook(top, (0, 0))
        part.move(part.bodies, by=(20, 0, 0))
        if scale > 1:
            part.scale(part.bodies, scale, about=(0, 0, 0))
        groove = part.snap_hook_groove(hook, part.bodies[1], 0.2)
        for face in groove.faces():
            same(part.minimum_distance(face, part.bodies[0])["distance"], 0.2, 0.05)
        all_ok(part)


def case_ribs_reach_a_leaning_wall():
    for lean in (0, 5):
        part = bl.new_part()
        part.box(40, 40, 12)
        if lean:
            part.draft([f for f in part.faces() if abs(f.normal[2]) < 0.5], part.faces(normal="-Z")[0], lean, reverse=True)
        part.shell(part.faces(normal="+Z")[0], 2)
        boss = part.mounting_boss(part.face_at((0, 0, 2)), [(0, 0)], ribs=4, to_walls=True, rib_height=8, fillet=0)
        free = [f for f in boss.faces(type="plane") if f.normal[0] > 0.9 and f.center[0] > 5]
        assert not free, [(f.center, f.area) for f in free]


def case_a_slanted_web_fills_the_gap():
    part = bl.new_part()
    part.box(24, 30, 2)
    for x, h in ((-11, 10), (11, 6)):
        part.box(2, 30, h, on=part.plane("Front", 2), at=(x, 0))
    before = part.volume
    line = part.sketch(on=part.plane("Front", 8))
    line.line((-10, -8), (10, 8))
    part.web(line, 3, normal=True, reverse=True)
    same(part.volume - before, 3 * math.hypot(20, 16) * 6, 0.1)


def case_a_lip_fits_its_round():
    part = bl.new_part()
    part.cylinder(20, 5)
    top = part.faces(normal="+Z")[0]
    refused(part.lip_groove, top, top.edges(), width=12, height=2, outside=True)
    part.lip_groove(top, top.edges(), width=3, height=2, outside=True)
    same(part.volume, math.pi * (500 + 2 * (100 - 49)), 1e-3)


def pocketed(*pockets):
    part, _ = block(100, 80, 12)
    for side, (x0, y0), (x1, y1), depth in pockets:
        outline = part.sketch(on=max(part.faces(normal=side), key=lambda f: abs(f.center[2] - 6)))
        outline.rectangle((x0, y0), (x1, y1))
        part.cut(outline, depth, reverse=True)
    return part


def case_dogbones_only_where_the_tool_can_go():
    relief = lambda d: 4 * (d / 2) ** 2 * (math.pi / 2 - 1)
    part = pocketed(("+Z", (-40, -20), (-10, 20), 5), ("-Z", (10, -20), (40, 20), 4))
    before = part.volume
    part.dogbones(part.faces(normal="+Z")[0], 6)
    same(before - part.volume, relief(6) * 5, 1e-3)
    part = pocketed(("+Z", (-40, -20), (-10, 20), 5), ("+Z", (10, -2), (40, 2), 5))
    before = part.volume
    made = part.dogbones(part.faces(normal="+Z")[0], 6)
    assert made.state == "warning"
    same(before - part.volume, relief(6) * 5, 1e-3)
    part = pocketed(("+Z", (-5, -5), (5, 5), 5))
    refused(part.dogbones, part.faces(normal="+Z")[0], 60)


def case_fingers_run_along_the_edge():
    for wide in (8, 30):
        part = bl.new_part()
        part.box(wide, 80, 9, at=(wide / 2, 40), merge=False)
        part.box(wide, 9, 80, at=(wide / 2, 4.5), merge=False)
        part.joint(part.bodies[0], part.bodies[1], fingers=3)
        cuts = {round(f.center[0], 3) for b in part.bodies for f in b.faces(type="plane", normal="+X") if 0.1 < f.center[0] < wide - 0.1}
        same(sorted(cuts), [wide / 3, 2 * wide / 3], 1e-3)
