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
