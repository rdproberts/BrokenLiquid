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


def case_exploded_views_have_their_own_names():
    a, _, second = pair()
    a.exploded_view([(second, "Right", 10)], name="A")
    refused(a.exploded_view, [(second, "Top", 20)], name="A")
    other = a.exploded_view([(second, "Top", 20)], name="B")
    refused(setattr, other, "name", "A")
    refused(setattr, other, "name", "")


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
