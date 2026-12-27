def pair(name="cube.blpart", **kw):
    part, _ = block(10, 10, 10)
    path = saved(part, name)
    a = bl.new_assembly()
    return a, a.insert(path), a.insert(path, at=(30, 0, 0), **kw)


def case_placements_are_finite():
    a, first, second = pair()
    refused(setattr, second, "position", (NAN, 0, 0))
    refused(second.rotate, (0, 0, 1), NAN)
    refused(second.drag, (30, 0, 0), (INF, 0, 0))
    refused(a.insert, FOLDER + "cube.blpart", at=(NAN, 0, 0))
    refused(a.mate, "angle", first.faces(normal="+X")[0], second.faces(normal="+X")[0], NAN)
    refused(a.insert_standard, "ISO 4762", "M5", 10, at=(NAN, 0, 0))
    same(second.position, (30, 0, 0))
    bl.open(saved(a, "finite.blasm"))


def case_what_is_refused_cannot_be_redone():
    a, first, second = pair()
    top, bottom = first.faces(normal="+Z")[0], second.faces(normal="-Z")[0]
    a.mate("coincident", top, bottom)
    refused(a.mate, "distance", top, bottom, 12)
    view = a.exploded_view([(second, "Right", 10)])
    refused(view.add_step, second, second, 5)
    refused(a.exploded_view, [(second, second, 5)], name="Bad")
    a.redo()
    assert [m.state for m in a.mates] == ["ok"] and len(view.steps) == 1
    assert [v.name for v in a.exploded_views] == [view.name]


def case_a_component_says_what_is_wrong_in_its_part():
    part = bl.new_part()
    part.box(10, 10, 10)
    part.equations = {"wall": "2", "Box1.Width": "wall * 5"}
    path = FOLDER + "sick.blpart"
    part.save(path, text=True)
    a = bl.new_assembly()
    assert not a.insert(path).message
    with open(path, encoding="utf-8") as f:
        text = f.read()
    assert "wall * 5" in text
    with open(path, "w", encoding="utf-8") as f:
        f.write(text.replace("wall * 5", "wal * 5"))
    assert "wal" in bl.open(path).errors[0]
    b = bl.new_assembly()
    message = b.insert(path).message
    assert "wal" in message, message


def case_exploded_views_have_their_own_names():
    a, _, second = pair()
    a.exploded_view([(second, "Right", 10)], name="A")
    refused(a.exploded_view, [(second, "Top", 20)], name="A")
    other = a.exploded_view([(second, "Top", 20)], name="B")
    refused(setattr, other, "name", "A")
    refused(setattr, other, "name", "")


def case_exploded_views_move_parts_inside_sub_assemblies():
    inner, _, moved = pair()
    inner.save(FOLDER + "two cubes.blasm")
    a = bl.new_assembly()
    sub = a.insert(FOLDER + "two cubes.blasm", at=(100, 0, 0), fixed=True)
    sub.rotate("Z", 90, about=(100, 0, 0))  # its X is the assembly's Y
    loose = a.insert(FOLDER + "cube.blpart", at=(0, 0, 50))
    first, second = sub.components
    same(second.position, (100, 30, 0))
    view = a.exploded_view([(second, "Top", 40)])
    view.add_step([loose, second], "Front", 7)
    same(second.shown_at, (100, 70, 7)), same(first.shown_at, (100, 0, 0)), same(second.position, (100, 30, 0))
    assert len(a.explode_lines) == 3
    assert [len(c) for c, _ in view.steps] == [1, 2] and second in view.steps[1][0]
    again = bl.open(saved(a, "pulled.blasm"))
    same(again.components[0].components[1].shown_at, (100, 70, 7))
    other = a.exploded_view([(loose, "Top", 5)], name="Other")
    view.collapse()
    assert other.shown
    same(second.shown_at, second.position)
    other.collapse()
    assert not other.shown


def case_component_patterns_have_a_most_copies():
    a, first, second = pair()
    refused(a.linear_pattern, second, first.edges(parallel_to="X")[0], 5000, 70)
    refused(a.circular_pattern, second, first.edges(parallel_to="Z")[0], 5000)
    assert len(a.components) == 2


def case_standard_sizes_are_read_as_written():
    a = bl.new_assembly()
    a.save(FOLDER + "bolts.blasm")
    for length in (0, -5):
        refused(a.insert_standard, "ISO 4762", "M5", length)
    a.insert_standard("ISO 4762", "m6", 20)
    a.insert_standard("ISO 4762", "M6", 20, at=(30, 0, 0))
    row, = a.bom()
    assert "M6" in row["part_number"] and row["quantity"] == 2, row
    try:
        bolt = a.insert_standard("ASME B18.3", "1/4-20", "2-1/4", at=(60, 0, 0))
    except bl.Error:
        return
    shank = -bl.open(bolt.path).bounds[0][2]
    assert min(abs(shank - 57.15), abs(shank - 57.15 - 6.35)) < 0.1, shank


def case_a_file_used_in_place_of_a_missing_one_is_told():
    part, _ = block(20, 20, 20)
    one, two = FOLDER + "lost", FOLDER + "lost2"
    os.makedirs(one, exist_ok=True)
    os.makedirs(two, exist_ok=True)
    part.save(one + "/piece.blpart")
    a = bl.new_assembly()
    a.insert(one + "/piece.blpart")
    a.save(one + "/whole.blasm")
    a.close()
    part.close()
    shutil.copy(one + "/piece.blpart", one + "/copy.blpart")
    os.remove(one + "/piece.blpart")
    a = bl.open(one + "/whole.blasm")
    assert "copy.blpart" in a.components[0].message and a.components[0].path.endswith("copy.blpart")
    a.rebuild()
    assert "copy.blpart" in a.components[0].message


def case_parts_open_with_changes_are_told_when_saving():
    part, _ = block(20, 20, 20, name="Box1")
    path = saved(part, "open.blpart")
    a = bl.new_assembly()
    a.insert(path)
    assert not told(a.save, FOLDER + "holds.blasm")
    part.set_value("Box1.Width", 30)
    assert "open.blpart" in told(a.save)
    part.save()
    assert not told(a.save)


def case_a_clash_with_a_dome_weighs_what_it_covers():
    cap = bl.new_part()
    cap.cylinder(69.8, 8)
    cap.dome(cap.faces(normal="+Z")[0], 16)
    saved(cap, "cap.blpart")
    slab, _ = block(100, 100, 25)
    saved(slab, "slab.blpart")
    a = bl.new_assembly()
    a.insert(cap)
    a.insert(slab, at=(0, 0, 8))
    hit, = a.interferences(details=True)
    for volume in (hit["volume"], sum(c["volume"] for c in hit["clashes"])):
        same(volume, 2 * math.pi * 34.9**2 * 16 / 3, 0.05)


def case_a_placement_is_a_whole_matrix():
    part, _ = block(10, 10, 5)
    saved(part, "peg.blpart")
    a = bl.new_assembly()
    turned = [(0, -1, 0, 30), (1, 0, 0, 20), (0, 0, 1, 0)]
    for matrix in (turned, turned + [(0, 0, 0, 1)]):
        c, = a.insert_many(part, [matrix])
        same(c.position, (30, 20, 0))
    across = [(1, 0, 0, 0), (0, 1, 0, 0), (0, 0, 1, 0), (50, 20, 0, 1)]
    assert "row" in refused(a.insert_many, part, [across])
    refused(a.insert_many, part, [turned + [(0, 0, 0, 2)]])
    assert len(a.components) == 2


def case_a_changed_standard_part_is_told():
    a = bl.new_assembly()
    saved(a, "bench.blasm")
    c = a.insert_standard("ISO 4762", "M6", 20)
    assert not c.message
    part = bl.open(c.path)
    part.scale(part.bodies[0], (1, 1, .5))
    part.save()
    part.close()
    a = bl.new_assembly()
    saved(a, "repeat.blasm")
    assert "ISO 4762" in told(a.insert_standard, "ISO 4762", "M6", 20)
    assert a.components[0].message


def case_a_file_found_where_the_assembly_was_saved_is_told():
    for name in ("current", "release"):
        os.makedirs(FOLDER + name)
    part, _ = block(100, 60, 6)
    saved(part, "current/plate.blpart")
    a = bl.new_assembly()
    a.insert(part)
    saved(a, "current/job.blasm")
    d = bl.new_drawing()
    d.auto(part)
    saved(d, "current/plate.bldraw")
    for name in ("job.blasm", "plate.bldraw"):
        shutil.copy2(FOLDER + "current/" + name, FOLDER + "release")
    a = bl.open(FOLDER + "release/job.blasm")
    assert "plate.blpart" in a.components[0].message, a.components[0].message
    d = bl.open(FOLDER + "release/plate.bldraw")
    assert any("plate.blpart" in v.message for v in d.views), [v.message for v in d.views]
    shutil.copy2(FOLDER + "current/plate.blpart", FOLDER + "release")
    a.close()
    a = bl.open(FOLDER + "release/job.blasm")
    assert not a.components[0].message and "release" in a.components[0].path
