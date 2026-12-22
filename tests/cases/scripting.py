def case_numbers_that_are_not_finite_are_refused():
    part, base = block()
    s = part.sketch()
    for bad in (NAN, INF, -INF):
        refused(part.box, bad, 10, 10)
        refused(part.box, 10, 10, 10, at=(bad, 0))
        refused(part.move, part.bodies[0], (bad, 0, 0))
        refused(part.move_faces, base.faces(normal="+X"), (2, 0, 0), angle=bad)
        refused(s.circle, (0, 0), bad)
        refused(s.line, (0, 0), (bad, 1))
        refused(part.set_value, "Base1.Width", bad) if "Base1.Width" in part.values else None
        refused(s.spline, [(0, 0), (5, 5), (10, 0)], start_tangent=(bad, 0))
    flat = bl.new_part()
    s = flat.sketch()
    s.rectangle_center((0, 0), 40, 20)
    flat.base_flange(s, 1, 1)
    refused(flat.flat_pattern, grain=NAN)
    bl.open(saved(part, "finite.blpart"))


def case_files_are_named_by_paths():
    part, _ = block()
    s = part.sketch()
    s.rectangle_center((0, 0), 4, 4)
    os.chdir(FOLDER)
    refused(part.save_profile, s, None)
    refused(part.save, 7)
    assert not os.path.exists("None") and not os.path.exists("7")
