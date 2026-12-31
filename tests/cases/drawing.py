def sheet():
    part, _ = block()
    saved(part, "block.blpart")
    d = bl.new_drawing()
    return d, d.view(part, "Front", at=(100, 100))


def case_harness_view():
    part = bl.new_part()
    wire = "UL 1007 24 AWG"
    run = part.route((0, 0, 0), (650, 0, 0), wire, smooth=False)
    d = bl.new_drawing()
    refused(d.harness_view, part)
    path = saved(part, "view-harness.blpart")
    refused(d.harness_view, part, direction=60)
    refused(d.harness_view, part, trunk=8)
    assert not d.views
    v = d.harness_view(part, style="compact", single=True, at=(210, 170))
    edge = run.route_segments[0]["id"].strip("{}")
    assert edge in v.harness_lines
    size = v.dimension(edge, type="aligned", at=(210, 120))
    same(size.value, 650)
    part.route((0, 0, 0), (760, 0, 0), wire, smooth=False, replace=run)
    part.save(path)
    d.rebuild()
    assert size.state == "ok", size.message
    same(size.value, 760)
    other = d.harness_view(part, style="true", direction=90, scale=.2, reverse=True)
    assert edge in other.harness_lines
    d.undo()
    assert len(d.views) == 1
    d.redo()
    assert len(d.views) == 2
    import os
    for ext in ("svg", "dxf", "pdf"):
        file = FOLDER + "harness." + ext
        d.export(file)
        assert os.path.getsize(file) > 200
    file = saved(d, "harness.bldraw")
    d.close()
    again = bl.open(file)
    assert again.dimensions[0].state == "ok"
    same(again.dimensions[0].value, 760)
    assert edge in again.views[0].harness_lines


def case_what_is_placed_is_on_the_sheet():
    d, view = sheet()
    refused(d.note, "n", (NAN, 50))
    refused(d.note, "n", (50, 50), height=INF)
    refused(setattr, view, "position", (INF, 50))
    for scale in (INF, NAN, 1e300, 1e-300, 0, -1):
        refused(setattr, d, "scale", scale)
    bl.open(saved(d, "sheet.bldraw"))


def case_sheets_have_their_own_names():
    d, _ = sheet()
    d.add_sheet("Details")
    refused(d.add_sheet, "Details")
    assert d.sheets.count("Details") == 1


def texts(d, name="out.svg"):
    """What the exported sheet says, and the file."""
    import re, warnings
    with warnings.catch_warnings(record=True) as said:
        warnings.simplefilter("always")
        d.export(FOLDER + name)
    with open(FOLDER + name, encoding="utf-8") as f:
        svg = f.read()
    return re.findall(r">([^<>]+)</text>", svg), svg, [str(w.message) for w in said]


def case_callouts_are_in_the_units_of_the_sheet():
    part, base = block(100, 60, 10)
    part.hole(face=base.end_cap, diameter=6.35, positions=[(-20, 0), (20, 0)])
    part.hole(face=base.end_cap, kind="tapped", size="M8", positions=[(0, 0)])
    saved(part, "units.blpart")
    inch = " ".join(texts(bl.auto_drawing(part, standard="ANSI"))[0])
    metric = " ".join(texts(bl.auto_drawing(part, standard="ISO"))[0])
    assert "Ø.250" in inch and "6.35" not in inch, inch
    assert "Ø6.35" in metric and "M8" in metric and "M8" in inch, metric


def case_a_thread_is_called_out_once():
    part = bl.new_part()
    part.cylinder(16, 60, on="Right")
    part.thread(part.face_at((30, 8, 0)), "M16x2", length=30, flip=True)
    saved(part, "stud.blpart")
    said = texts(bl.auto_drawing(part))[0]
    assert "M16x2 × 30 LONG" in said, said
    assert not [t for t in said if "×" in t and "Ø" in t], said


def case_the_flanks_of_teeth_are_no_chamfers():
    part = bl.new_part()
    s = part.sketch("Front")
    points = []
    for i in range(20):
        for r, f in ((28, 0.0), (32, 0.3), (32, 0.55), (28, 0.85)):
            a = 2 * math.pi * (i + f) / 20
            points.append((r * math.cos(a), r * math.sin(a)))
    s.polyline(points, closed=True)
    part.extrude(s, 10)
    saved(part, "teeth.blpart")
    said = texts(bl.auto_drawing(part))[0]
    assert not [t for t in said if "°" in t], said
    # A real one still is.
    part, base = block(40, 30, 10)
    part.chamfer(base.edges(parallel_to="Z")[0], 3)
    saved(part, "corner.blpart")
    said = texts(bl.auto_drawing(part))[0]
    assert [t for t in said if "× 45°" in t], said


def case_what_lost_its_geometry_is_marked():
    part, base = block(60, 40, 10)
    part.hole(face=base.end_cap, size="M6", positions=[(10, 0)], name="Bolt")
    path = saved(part, "lost.blpart")
    d = bl.auto_drawing(part)
    before, svg, said = texts(d)
    assert not said and "#d03030" not in svg, said
    part.feature("Bolt").suppressed = True
    part.save(path)
    d.rebuild()
    after, svg, said = texts(d)
    assert [w for w in said if "lost what they were attached to" in w], said
    assert "#d03030" in svg
    assert [t for t in after if "6.6" in t], after


def case_callouts_outlive_the_model():
    import os
    part, base = block(60, 40, 20)
    part.hole(face=base.end_cap, kind="tapped", size="M8", depth=15, positions=[(15, 0)])
    path = saved(part, "gone.blpart")
    d = bl.auto_drawing(part)
    before = [t for t in texts(d)[0] if "Ø" in t or "M8" in t]
    file = saved(d, "gone.bldraw")
    d.close()
    part.close()
    os.remove(path)
    d = bl.open(file)
    after, _, said = texts(d)
    assert [t for t in after if "Ø" in t or "M8" in t] == before, (before, after)
    assert said, "nothing said about the model that is not there"


# Slow, as it takes a view that is given up after its time limit and works on beside the next one.
def slow_case_views_side_by_side_do_not_disturb_each_other():
    part = bl.new_part()
    part.cylinder(16, 40, on="Right")
    part.thread(part.face_at((20, 8, 0)), "M16x2", length=10)
    saved(part, "views.blpart")
    counts = set()
    slowest = 0
    for _ in range(2):
        d = bl.new_drawing()
        for i, way in enumerate(("Front", "Top", "Right", "Back", "Bottom", "Isometric")):
            started = time.monotonic()
            d.view(part, way, at=(60 + 60 * (i % 3), 80 + 90 * (i // 3)))
            slowest = max(slowest, time.monotonic() - started)
        svg = texts(d)[1]
        counts.add(svg.count("<path"))
        d.close()
    assert min(counts) > 6, counts
    # Past five seconds a view is drawn from the mesh, with other lines: on a slow or busy computer they can differ.
    assert len(counts) == 1 or slowest > 4, (counts, slowest)


def entities(path):
    """The entities of a DXF file, each {code: value}."""
    lines = [line.strip() for line in open(path, encoding="utf-8", errors="replace").read().split("\n")]
    pairs = list(zip(lines[0::2], lines[1::2]))
    out = []
    for code, value in pairs[pairs.index(("2", "ENTITIES")) + 1:]:
        if code == "0":
            out.append({"type": value})
            if value == "ENDSEC":
                break
        elif out:
            out[-1][code] = value
    return [e for e in out if e.get("8") not in ("Visible", "Format", "Border")]


def balloon_numbers(path):
    """The numbers in the circles of a sheet with where each circle is, from its DXF file."""
    all = entities(path)
    rings = [(float(e["10"]), float(e["20"]), float(e["40"])) for e in all if e["type"] == "CIRCLE"]
    out = {}
    for e in all:
        if e["type"] in ("TEXT", "MTEXT") and e.get("1", "").isdigit():
            at = float(e.get("11", e["10"])), float(e.get("21", e["20"]))
            for ring in rings:
                if math.dist(at, ring[:2]) < ring[2]:
                    out[int(e["1"])] = ring
    return out


def case_balloons_follow_the_list_of_the_drawing():
    def cube(name, size):
        part, _ = block(size, size, size)
        return saved(part, name + ".blpart")
    sub = bl.new_assembly()
    sub.insert(cube("alpha", 30))
    sub.insert(cube("beta", 10), at=(40, 0, 0), fixed=True)
    top = bl.new_assembly()
    top.insert(saved(sub, "pair.blasm"))
    top.insert(cube("gamma", 20), at=(0, 80, 0), fixed=True)
    path = saved(top, "both.blasm")
    rows = {r["number"] for r in top.bom(parts_only=True)}
    assert len(rows) == 3
    # A list of parts only: a balloon for every part, on its own sheet and on the next one.
    drawing = bl.new_drawing(sheet="A3")
    view = drawing.view(path, "Front", at=(150, 150), scale=1)
    drawing.bom(view, parts_only=True)
    drawing.balloons(view)
    drawing.add_sheet("Two")
    drawing.balloons(drawing.view(path, "Front", at=(150, 150), scale=1))
    for sheet in drawing.export(FOLDER + "numbers.dxf"):
        assert set(balloon_numbers(sheet)) == rows, sheet


def case_a_balloon_points_at_what_can_be_seen():
    disc = bl.new_part()
    disc.cylinder(60, 5, on="Front")
    lid = bl.new_part()
    s = lid.sketch(on="Front")
    s.rectangle((-50, -50), (50, 0))
    lid.extrude(s, 5)
    top = bl.new_assembly()
    top.insert(saved(disc, "disc.blpart"))
    top.insert(saved(lid, "lid.blpart"), at=(0, 0, 20), fixed=True)  # covers the disc's lower half
    drawing = bl.new_drawing(sheet="A3")
    view = drawing.view(saved(top, "covered.blasm"), "Front", at=(200, 120), scale=1, hidden_lines=False)
    drawing.balloons(view)
    sheet = drawing.export(FOLDER + "covered.dxf")[0]
    number = next(r["number"] for r in top.bom() if r["part_number"] == "disc")
    x, y, r = balloon_numbers(sheet)[number]
    tips = []
    for e in entities(sheet):
        if e["type"] == "LINE":
            ends = [(float(e["10"]), float(e["20"])), (float(e["11"]), float(e["21"]))]
            for near_end, far_end in (ends, ends[::-1]):
                if abs(math.dist(near_end, (x, y)) - r) < 0.05:
                    tips.append(far_end)
    # The view is centred on where it was put: the lid's top edge is 10 mm above the middle of what it shows (-50 to 30).
    assert tips and all(tip[1] >= 120 + 10 - 0.5 for tip in tips), tips


def plate_with_holes():
    """A plate with holes at (10, 10), (50, 10) and (90, 30); its drawing with a view of it."""
    part = bl.new_part()
    base = part.box(100, 40, 8, at=(50, 20))
    part.hole(face=base.end_cap, diameter=6, positions=[(10, 10), (50, 10)])
    part.hole(face=base.end_cap, kind="tapped", size="M8", positions=[(90, 30)])
    saved(part, "holes.blpart")
    d = bl.new_drawing()
    return part, d, d.view(part, "Front", at=(100, 100))


def case_a_hole_table_says_where_the_holes_are():
    part, d, view = plate_with_holes()
    d.hole_table(view)
    (table,) = [a for a in d.annotations if a.kind == "hole table"]
    rows = table.rows
    assert len(rows) == 4, rows
    by_tag = {r[0]: r[1:] for r in rows[1:]}
    places = sorted((float(r[1]), float(r[2])) for r in rows[1:])
    assert places == [(10, 10), (50, 10), (90, 30)], rows
    assert len({t[0] for t in by_tag}) == 2 and any("M8" in r[-1] for r in rows[1:]), rows
    said = texts(d, "holes.svg")[0]
    assert all(tag in said for tag in by_tag), said
    # it follows the part, and comes back from the file
    path = saved(d, "holes.bldraw")
    part.hole(face=part.face_at((30, 30, 8)), diameter=5, positions=[(30, 30)])
    part.save()
    d.rebuild()
    assert len(table.rows) == 5, table.rows
    d.save()
    d.close()
    again = bl.open(path)
    assert [len(a.rows) for a in again.annotations if a.kind == "hole table"] == [5]
    side = again.view(FOLDER + "holes.blpart", "Top", at=(100, 200))
    refused(again.hole_table, side)


def case_views_are_made_from_views():
    part, d, view = plate_with_holes()
    assert (view.kind, view.parent, view.label) == ("model", None, "")
    place = view.place_of((10, 10, 8))
    same(place, (10, 10))
    cut = view.section((0, 10), (100, 10))
    assert (cut.kind, cut.parent, cut.label) == ("section", view, "A")
    x0, y0, x1, y1 = cut.box
    same((x1 - x0) / cut.scale, 100, 1e-3), same((y1 - y0) / cut.scale, 8, 1e-3)
    assert y0 > view.box[3] or y1 < view.box[1]
    look = view.detail((90, 30), 8, at=(250, 60))
    assert (look.kind, look.label) == ("detail", "B")
    same(look.scale, 2 * view.scale)
    side = view.projected("right")
    x0, y0, x1, y1 = side.box
    same((x1 - x0) / side.scale, 8, 1e-3), same((y1 - y0) / side.scale, 40, 1e-3)
    assert x0 > view.box[2] and side.kind == "projected"
    refused(view.section, (5, 5), (5, 5))
    refused(view.projected, "behind")
    refused(view.detail, (0, 0), 0)
    refused(look.detail, (0, 0), 1)
    assert len(d.views) == 4


def case_dimensions_by_hand():
    part, d, view = plate_with_holes()
    along = view.dimension((0, 0, 8), (100, 0, 8), at=(100, 60))
    assert (along.kind, along.type, along.state, along.view) == ("dimension", "horizontal", "ok", view)
    same(along.value, 100)
    assert along.text == "100", along.text
    hole = part.edge_at((13, 10, 8))
    size = view.dimension(hole, tolerance=(0.1, 0), prefix="2x ")
    assert size.type == "diameter" and size.text.startswith("2x Ø6"), size.text
    same(size.value, 6)
    between = view.dimension((10, 10, 8), (50, 10, 8))
    same(between.value, 40)
    up = view.dimension(part.edge_at((0, 20, 8)), at=(20, 100))
    same(up.value, 40)
    assert up.type == "vertical", up.type
    assert len(d.dimensions) == 4 and len(view.dimensions) == 4
    refused(view.dimension, (1, 2, 3))
    refused(view.dimension, hole, type="long")
    refused(view.dimension, part.edge_at((0, 0, 4)))  # seen end on
    up.delete()
    assert len(d.dimensions) == 3
    refused(lambda: up.value)
    # what it measured goes: that is told
    for feature in [f for f in part.features if "Hole" in f.name]:
        feature.delete()
    part.save()
    d.rebuild()
    assert [m.state for m in d.dimensions].count("lost") == 2, [(m.text, m.state, m.message) for m in d.dimensions]
    assert all(m.message for m in d.dimensions if m.state == "lost")


def case_shafts_and_screws_are_not_cut_lengthwise():
    asm = bl.new_assembly()
    housing = bl.new_part()
    base = housing.box(60, 40, 40)
    housing.hole(face=base.end_cap, diameter=20, positions=[(0, 0)])
    saved(housing, "housing.blpart")
    shaft = bl.new_part()
    shaft.cylinder(20, 120, at=(0, 0))
    saved(shaft, "shaft.blpart")
    asm.insert(housing)
    asm.insert(shaft)
    saved(asm, "shafts.blasm")
    d = bl.new_drawing()
    view = d.view(asm, "Front", at=(100, 150))
    whole = view.section((0, -50), (0, 50))
    all_cut = view.section((0, -50), (0, 50), at=(250, 150), cut_all=True)
    same(whole.cut_area, 2 * 10 * 40, 1e-3)
    same(all_cut.cut_area, 2 * 10 * 40 + 20 * 120, 1e-3)
    across = all_cut.section((10, -50), (10, 50), at=(250, 60))
    same(across.cut_area, 60 * 40, 1e-3)  # square to the shaft: it is cut


def case_a_pin_through_a_plate_is_one_pin():
    part, _ = block(60, 30, 6)
    part.cylinder(5, 18)
    part.cylinder(5, 12, reverse=True)
    said = [t for t in texts(bl.auto_drawing(saved(part, "pin.blpart")))[0] if "\u00d8" in t]
    assert len(said) == 1 and "2" not in said[0].split("\u00d8")[0], said


def case_views_of_nothing_are_told():
    part, _ = block(60, 40, 10)
    sheet = bl.new_drawing()
    front = sheet.view(saved(part, "viewed.blpart"), "Front", at=(100, 100))
    for line in (((40, -30), (40, 30)), ((-40, -30), (-40, 30)), ((-90, 40), (90, 40)), ((-90, -40), (90, -40))):
        assert "cutting line" in told(front.section, *line), line
    assert not told(front.section, (0, -30), (0, 30))
    for centre in ((100, 100), (0, 0)):
        assert "nothing in the circle" in told(front.detail, centre, 5)
    assert not told(front.detail, (30, 20), 5)


def case_filling_a_sheet_keeps_what_is_on_it():
    part, _ = block(125, 70, 7)
    part.cylinder(22, 7, cut=True)
    saved(part, "filled.blpart")
    for note, at in (("INSPECT FIRST", (590, 525)), ("AT THE SIDE", (300, 300))):
        d = bl.new_drawing(sheet="A1")
        d.note(note, at, height=5)
        assert not d.off_paper
        assert not told(d.auto, part)
        assert not d.off_paper and d.views, d.off_paper


def case_what_is_off_the_paper_is_told():
    d = bl.new_drawing(sheet="A4")
    d.note("FAR OUT", (590, 525), height=5)
    assert any("FAR OUT" in name for name in d.off_paper), d.off_paper
    assert "FAR OUT" in told(d.export, FOLDER + "far.svg")
