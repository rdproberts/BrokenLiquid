def sheet():
    part, _ = block()
    saved(part, "block.blpart")
    d = bl.new_drawing()
    return d, d.view(part, "Front", at=(100, 100))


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


def case_views_side_by_side_do_not_disturb_each_other():
    part = bl.new_part()
    part.cylinder(16, 40, on="Right")
    part.thread(part.face_at((20, 8, 0)), "M16x2", length=10)
    saved(part, "views.blpart")
    counts = set()
    for _ in range(2):
        d = bl.new_drawing()
        for i, way in enumerate(("Front", "Top", "Right", "Back", "Bottom", "Isometric")):
            d.view(part, way, at=(60 + 60 * (i % 3), 80 + 90 * (i // 3)))
        svg = texts(d)[1]
        counts.add(svg.count("<path"))
        d.close()
    assert len(counts) == 1 and counts.pop() > 6, counts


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
