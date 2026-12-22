RADIUS, GAUGE, K = 1.5, 1.5, 0.43


def sheet(w=100, h=60):
    part = bl.new_part()
    outline = part.sketch()
    outline.rectangle((0, 0), (w, h))
    part.base_flange(outline, GAUGE, RADIUS, k_factor=K)
    return part


def edge(part, x, y, z=GAUGE):
    return part.edge_at((x, y, z))


def allowance(degrees):
    return math.radians(degrees) * (RADIUS + K * GAUGE)


def flat_size(part):
    path = FOLDER + "flat.dxf"
    part.export_flat(path)
    with open(path) as file:
        lines = file.read().split("\n")
    xs, ys, kind, layer = [], [], None, None
    for code, value in zip(lines[0::2], lines[1::2]):
        code, value = code.strip(), value.strip()
        if code == "0":
            kind, layer = value, None
        elif code == "8":
            layer = value
        elif kind == "LINE" and layer == "OUTLINE" and code in ("10", "11"):
            xs.append(float(value))
        elif kind == "LINE" and layer == "OUTLINE" and code in ("20", "21"):
            ys.append(float(value))
    return max(xs) - min(xs), max(ys) - min(ys)


def case_walls_do_not_run_into_each_other():
    part = sheet()
    refused(part.hem, [edge(part, 100, 30), edge(part, 50, 60)], 8)
    part = sheet()
    part.edge_flange(edge(part, 100, 30), 20)
    part.edge_flange(edge(part, 0, 30), 20)
    all_ok(part)


def case_the_flat_pattern_follows_later_features():
    part = sheet()
    part.edge_flange(edge(part, 100, 30), 20)
    part.flat_pattern()
    first = flat_size(part)
    part.edge_flange(edge(part, 0, 30), 30)
    hole = part.sketch()
    hole.circle((50, 30), 10)
    part.cut(hole)
    same(flat_size(part)[0], first[0] + allowance(90) + 30, 1e-3)
    assert len(part.bend_table()) == 2
    all_ok(part)


def case_mitred_walls_lie_flat():
    for count in (2, 4):
        part = sheet()
        profile = part.sketch()
        profile.line((0, 0), (0, 15))
        spots = [(100, 30), (50, 60), (0, 30), (50, 0)][:count]
        part.mitre_flange(profile, [edge(part, *spot) for spot in spots], gap=0.5)
        part.flat_pattern()
        width, height = flat_size(part)
        assert (100 if count == 2 else 115) < width < 140 and height < 100, (width, height)
        all_ok(part)


def case_any_cut_across_a_bend_folds_and_lies_flat():
    middle = 100 + allowance(90) / 2
    for shape in ("circle", "triangle", "ellipse"):
        part = sheet()
        part.edge_flange(edge(part, 100, 30), 20)
        whole = part.volume
        part.unfold()
        cut = part.sketch()
        if shape == "circle":
            cut.circle((middle, 30), 4)
        elif shape == "triangle":
            cut.polyline([(middle - 6, 25), (middle + 6, 25), (middle, 38)], closed=True)
        else:
            cut.ellipse((middle, 30), (middle + 6, 30), 3)
        part.cut(cut)
        part.fold()
        assert part.volume < whole - 40
        hole = part.sketch()
        hole.circle((50, 30), 5)
        part.cut(hole)
        part.flat_pattern()
        same(flat_size(part), (100 + allowance(90) + 20, 60), 1e-3)
        all_ok(part)


def case_only_an_even_wall_becomes_a_sheet():
    for wall in (0, 1):
        part = bl.new_part()
        part.box(160, 120, 40, at=(80, 60))
        part.shell(part.faces(normal="+Z"), 1.5)
        if wall:
            thicker = part.sketch(on="Front")
            thicker.rectangle((1.5, 1.5), (2.5, 118.5))
            part.extrude(thicker, 40)
        corner = lambda e: min(abs(e.start[0]), abs(e.start[0] - 160)) + min(abs(e.start[1]), abs(e.start[1] - 120)) < 1e-6
        rips = [e for e in part.edges(type="line") if abs(e.start[2] - e.end[2]) > 39 and corner(e)]
        floor = max(part.faces(normal="-Z"), key=lambda f: f.area)
        if wall:
            assert "thick" in refused(part.convert_sheet, floor, rips, thickness=1.5, radius=1.5, k_factor=K)
        else:
            part.convert_sheet(floor, rips, thickness=1.5, radius=1.5, k_factor=K)
            assert len(part.sheet_bends()) == 4
